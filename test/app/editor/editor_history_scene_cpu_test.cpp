#include "app/editor/editing/editor_operations.h"

#include <gtest/gtest.h>

#include "runtime/scene/scene.h"

namespace
{
    using Incubator::Editor::EditorOperations;
    using Incubator::Scene::Scene;
    using Color = std::array<float, 4>;

    TEST(EditorHistorySceneTest, CameraOperationsKeepSelectionPrimaryAndProjectionHistory)
    {
        using Incubator::Scene::CameraComponent;
        EditorOperations operations;
        Scene scene;
        Color color{};
        scene.setCamera(Incubator::Scene::Camera({1, 2, 3}));
        const auto first = operations.createCamera(scene, color);
        EXPECT_EQ(operations.selected(), first);
        EXPECT_TRUE(scene.lookup(first)->camera->primary);
        EXPECT_EQ(scene.primaryCamera()->position(), scene.camera().position());
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_EQ(scene.entityCount(), 0u);
        ASSERT_TRUE(operations.redo(scene, color));
        const auto next = operations.createEmpty(scene, color);
        ASSERT_TRUE(operations.setEntityCamera(scene, color, next, CameraComponent{}));
        EXPECT_FALSE(scene.lookup(next)->camera->primary);
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_FALSE(scene.lookup(next)->camera);
        ASSERT_TRUE(operations.redo(scene, color));
        CameraComponent camera{{}, true};
        ASSERT_TRUE(operations.setEntityCamera(scene, color, next, camera));
        EXPECT_FALSE(scene.lookup(first)->camera->primary);
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_TRUE(scene.lookup(first)->camera->primary);
        ASSERT_TRUE(operations.redo(scene, color));
        operations.beginTransaction(scene, color);
        camera.perspective.verticalFov = 0.8f;
        ASSERT_TRUE(operations.setEntityCamera(scene, color, next, camera));
        camera.perspective.farPlane = 250;
        ASSERT_TRUE(operations.setEntityCamera(scene, color, next, camera));
        ASSERT_TRUE(operations.commitTransaction(scene, color));
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_EQ(scene.lookup(next)->camera->perspective, CameraComponent{}.perspective);
        ASSERT_TRUE(operations.redo(scene, color));
        EXPECT_EQ(scene.lookup(next)->camera, camera);
        camera.primary = false;
        ASSERT_TRUE(operations.setEntityCamera(scene, color, next, camera));
        EXPECT_FALSE(scene.primaryCamera());
        const auto third = operations.createCamera(scene, color);
        EXPECT_FALSE(scene.lookup(third)->camera->primary);
        ASSERT_TRUE(operations.setEntityCamera(scene, color, next, std::nullopt));
        EXPECT_FALSE(scene.lookup(next)->camera);
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_EQ(scene.lookup(next)->camera, camera);
        EXPECT_EQ(scene.camera().position(), glm::vec3(1, 2, 3));
    }

    TEST(EditorHistorySceneTest, PrimaryCameraSwitchIsOneUndoableEdit)
    {
        EditorOperations operations;
        Scene scene;
        Color color{};
        const auto first = scene.createEntity();
        const auto second = scene.createEntity();
        ASSERT_TRUE(scene.setCameraComponent(first, {{}, true}));
        ASSERT_TRUE(scene.setCameraComponent(second, {}));
        operations.beginTransaction(scene, color);
        ASSERT_TRUE(scene.setCameraComponent(second, {{}, true}));
        ASSERT_TRUE(operations.commitTransaction(scene, color));
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_TRUE(scene.lookup(first)->camera->primary);
        EXPECT_FALSE(scene.lookup(second)->camera->primary);
        EXPECT_FALSE(operations.canUndo());
        ASSERT_TRUE(operations.redo(scene, color));
        EXPECT_FALSE(scene.lookup(first)->camera->primary);
        EXPECT_TRUE(scene.lookup(second)->camera->primary);
    }

    TEST(EditorHistorySceneTest, EmptySnapshotCannotClearAnotherScene)
    {
        EditorOperations operations;
        Scene empty;
        Scene other;
        const auto id = other.createEntity();
        const Color initial{0, 0, 0, 1};
        Color color = initial;
        Color otherColor{0, 1, 0, 1};
        const auto originalOtherColor = otherColor;
        ASSERT_TRUE(operations.setClearColor(empty, color, {1, 0, 0, 1}));
        const auto revision = operations.currentRevision();
        EXPECT_FALSE(operations.undo(other, otherColor));
        EXPECT_EQ(otherColor, originalOtherColor);
        EXPECT_TRUE(other.lookup(id));
        EXPECT_EQ(operations.currentRevision(), revision);
        ASSERT_TRUE(operations.undo(empty, color));
        EXPECT_EQ(color, initial);
        EXPECT_FALSE(operations.isDirty());
        EXPECT_FALSE(operations.redo(other, otherColor));
        EXPECT_TRUE(other.lookup(id));
        ASSERT_TRUE(operations.redo(empty, color));
        EXPECT_EQ(operations.currentRevision(), revision);
    }

    TEST(EditorHistorySceneTest, ForeignUndoAndRedoPreserveLabelsSelectionAndRetry)
    {
        EditorOperations operations;
        Scene scene;
        Scene other;
        Color color{};
        const auto id = scene.createEntity();
        operations.select(id);
        ASSERT_TRUE(operations.setVisible(scene, color, id, false));
        const std::string label(operations.undoLabel());
        ASSERT_FALSE(label.empty());
        EXPECT_FALSE(operations.undo(other, color));
        EXPECT_EQ(operations.undoLabel(), label);
        EXPECT_FALSE(operations.canRedo());
        EXPECT_EQ(operations.selected(), id);
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_TRUE(scene.lookup(id)->visible);
        EXPECT_FALSE(operations.redo(other, color));
        EXPECT_EQ(operations.redoLabel(), label);
        EXPECT_FALSE(operations.canUndo());
        ASSERT_TRUE(operations.redo(scene, color));
        EXPECT_FALSE(scene.lookup(id)->visible);
    }

    TEST(EditorHistorySceneTest, WrongSceneCannotFinishOrConsumeActiveTransaction)
    {
        EditorOperations operations;
        Scene scene;
        Scene other;
        Color color{};
        const auto id = scene.createEntity();
        operations.beginTransaction(scene, color);
        ASSERT_TRUE(operations.setVisible(scene, color, id, false));
        EXPECT_FALSE(operations.commitTransaction(other, color));
        EXPECT_FALSE(operations.cancelTransaction(other, color));
        EXPECT_FALSE(operations.undo(other, color));
        EXPECT_FALSE(operations.redo(other, color));
        EXPECT_FALSE(operations.jumpToHistory(other, color, 0));
        ASSERT_TRUE(operations.inTransaction());
        EXPECT_FALSE(operations.canUndo());
        ASSERT_TRUE(operations.cancelTransaction(scene, color));
        EXPECT_TRUE(scene.lookup(id)->visible);
        EXPECT_FALSE(operations.inTransaction());
    }

    TEST(EditorHistorySceneTest, JumpChecksEveryStepBeforeChangingEitherStack)
    {
        EditorOperations operations;
        Scene first;
        Scene second;
        Color color{};
        const auto a = first.createEntity();
        const auto b = second.createEntity();
        ASSERT_TRUE(operations.setVisible(first, color, a, false));
        ASSERT_TRUE(operations.setVisible(second, color, b, false));
        const auto revision = operations.currentRevision();
        EXPECT_FALSE(operations.jumpToHistory(second, color, 0));
        EXPECT_EQ(operations.currentRevision(), revision);
        EXPECT_FALSE(operations.canRedo());
        EXPECT_FALSE(second.lookup(b)->visible);
        ASSERT_TRUE(operations.jumpToHistory(second, color, 1));
        ASSERT_TRUE(operations.jumpToHistory(first, color, 0));
        EXPECT_FALSE(operations.jumpToHistory(first, color, 2));
        EXPECT_FALSE(operations.canUndo());
        EXPECT_TRUE(first.lookup(a)->visible);
        ASSERT_TRUE(operations.jumpToHistory(first, color, 1));
        ASSERT_TRUE(operations.jumpToHistory(second, color, 2));
        EXPECT_EQ(operations.currentRevision(), revision);
    }
}  // namespace
