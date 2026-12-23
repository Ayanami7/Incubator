// 编译期确认控制器、操作接口与 Gizmo 头文件独立于 ImGui 与 Vulkan。
#include "app/editor/editing/editor_controller.h"
#include "app/editor/editing/editor_operations.h"
#include "app/editor/viewport/gizmo.h"
#include "app/editor/viewport/viewport_debug_lines.h"
#include "app/editor/viewport/viewport_screenshot.h"
#include "runtime/resource/asset_importer.h"

#ifdef IMGUI_VERSION
#error "editor_controller.h and viewport_input.h must not include imgui.h"
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glm/ext/matrix_transform.hpp>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

#include "app/common/viewport_input.h"
#include "app/editor/viewport/selection_overlay.h"
#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_source.h"
#include "runtime/resource/resource_manager.h"
#include "runtime/scene/scene.h"
#include "runtime/scene/scene_file.h"

namespace
{
    using namespace Incubator;
    namespace fs = std::filesystem;

    TEST(EditorSelectionTest, EditsByIdAndDoesNotRetainScenePointers)
    {
        Editor::EditorSelection selection;
        Scene::Scene scene;
        const auto first = scene.createEntity();
        const auto second = scene.createEntity();
        selection.select(first);
        EXPECT_TRUE(selection.rename(scene, "中文 ## 名称"));
        EXPECT_TRUE(selection.setVisible(scene, false));
        EXPECT_TRUE(selection.setTransform(scene, Scene::Transform({1, 2, 3})));
        EXPECT_EQ(scene.lookup(first)->name, "中文 ## 名称");
        EXPECT_FALSE(scene.lookup(first)->visible);
        EXPECT_EQ(scene.lookup(first)->transform.position(), glm::vec3(1, 2, 3));
        EXPECT_TRUE(scene.lookup(second)->name.empty());
        selection.remove(scene);
        EXPECT_FALSE(selection.selected().valid());
        EXPECT_FALSE(scene.lookup(first));
        EXPECT_TRUE(scene.lookup(second));
        selection.select(second);
        selection.clear(scene);
        EXPECT_FALSE(selection.selected().valid());
        EXPECT_TRUE(scene.entityCount() == 0);
    }

    TEST(EditorSelectionTest, DuplicateNamesAndSelectionFollowEntityIdentity)
    {
        Editor::EditorSelection selection;
        Scene::Scene scene;
        const auto first = scene.createEntity({}, Scene::Transform({1, 2, 3}), false, "测试 ##");
        EXPECT_FALSE(selection.duplicate(scene).valid());
        selection.select(first);
        const auto copy = selection.duplicate(scene);
        ASSERT_TRUE(copy.valid());
        EXPECT_EQ(selection.selected(), copy);
        EXPECT_EQ(scene.lookup(first)->name, "测试 ##");
        EXPECT_EQ(scene.lookup(copy)->name, "测试 ## 副本");
        EXPECT_FALSE(scene.lookup(copy)->visible);
        EXPECT_EQ(scene.lookup(copy)->transform.matrix(), scene.lookup(first)->transform.matrix());
        const auto empty = scene.createEntity();
        selection.select(empty);
        const auto unnamed = selection.duplicate(scene);
        ASSERT_TRUE(unnamed.valid());
        EXPECT_EQ(scene.lookup(unnamed)->name, "未命名 副本");
        ASSERT_TRUE(scene.destroyEntity(unnamed));
        EXPECT_FALSE(selection.duplicate(scene).valid());
        selection.remove(scene);
        EXPECT_FALSE(selection.selected().valid());
        EXPECT_EQ(scene.entityCount(), 3u);
    }

    TEST(EditorSelectionTest, PreservesOrderAndPrimaryAcrossMultipleSelectionChanges)
    {
        Editor::EditorSelection selection;
        Scene::Scene scene;
        const auto first = scene.createEntity();
        const auto second = scene.createEntity();
        const auto third = scene.createEntity();
        const std::array unordered{second, Scene::EntityId{}, first, second};
        selection.selectMany(unordered, second);
        EXPECT_TRUE(std::ranges::equal(selection.selectedEntities(), std::array{second, first}));
        EXPECT_EQ(selection.selected(), second);
        selection.addSelection(first);
        EXPECT_EQ(selection.selected(), second);
        selection.toggleSelection(third);
        EXPECT_EQ(selection.selected(), third);
        selection.toggleSelection(second);
        EXPECT_TRUE(std::ranges::equal(selection.selectedEntities(), std::array{first, third}));
        ASSERT_TRUE(scene.destroyEntity(third));
        selection.pruneMissing(scene);
        EXPECT_EQ(selection.selected(), first);
        selection.addSelection(second);
        selection.toggleSelection(second);
        EXPECT_EQ(selection.selected(), first);
        selection.select(second);
        EXPECT_TRUE(std::ranges::equal(selection.selectedEntities(), std::array{second}));
        selection.clearSelection();
        EXPECT_TRUE(selection.selectedEntities().empty());
        EXPECT_FALSE(selection.selected().valid());
    }

    TEST(EditorOperationsHistoryTest, UndoRedoRestoresOrderedSelectionAndPrimary)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
        const auto first = scene.createEntity();
        const auto second = scene.createEntity();
        const auto third = scene.createEntity();
        const std::array before{second, first};
        const std::array after{third, second};
        operations.selectMany(before, second);
        EXPECT_FALSE(operations.isDirty());
        EXPECT_FALSE(operations.canUndo());
        ASSERT_TRUE(operations.setVisible(scene, clearColor, first, false));
        operations.selectMany(after, third);

        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_TRUE(scene.lookup(first)->visible);
        EXPECT_TRUE(std::ranges::equal(operations.selectedEntities(), before));
        EXPECT_EQ(operations.selected(), second);
        ASSERT_TRUE(operations.redo(scene, clearColor));
        EXPECT_FALSE(scene.lookup(first)->visible);
        EXPECT_TRUE(std::ranges::equal(operations.selectedEntities(), after));
        EXPECT_EQ(operations.selected(), third);
    }

    TEST(EditorOperationsHistoryTest, DuplicateSelectedReconnectsCopiesAndRestoresSelection)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> color{};
        const auto external = scene.createEntity();
        const auto parent = scene.createEntity({}, Scene::Transform({1, 0, 0}), true, "Parent");
        const auto child = scene.createEntity({}, Scene::Transform({0, 2, 0}), false, "Child");
        ASSERT_TRUE(scene.setParent(parent, external));
        ASSERT_TRUE(scene.setParent(child, parent));
        const std::array originals{child, parent};
        operations.selectMany(originals, child);

        const auto childCopy = operations.duplicateSelected(scene, color);
        ASSERT_TRUE(childCopy.valid());
        const auto selected = operations.selectedEntities();
        ASSERT_EQ(selected.size(), 2u);
        EXPECT_EQ(selected.front(), childCopy);
        const auto parentCopy = selected.back();
        EXPECT_EQ(scene.lookup(childCopy)->parent, parentCopy);
        EXPECT_EQ(scene.lookup(parentCopy)->parent, external);
        EXPECT_FALSE(scene.lookup(childCopy)->visible);
        EXPECT_EQ(scene.lookup(childCopy)->name, "Child 副本");
        EXPECT_EQ(scene.lookup(childCopy)->transform.matrix(), scene.lookup(child)->transform.matrix());

        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_FALSE(operations.canUndo());
        EXPECT_EQ(scene.entityCount(), 3u);
        EXPECT_TRUE(std::ranges::equal(operations.selectedEntities(), originals));
        ASSERT_TRUE(operations.redo(scene, color));
        EXPECT_TRUE(std::ranges::equal(operations.selectedEntities(), std::array{childCopy, parentCopy}));
        EXPECT_EQ(operations.selected(), childCopy);
        EXPECT_EQ(scene.lookup(childCopy)->parent, parentCopy);
    }

    TEST(EditorOperationsHistoryTest, RemoveSelectedProtectsRemainingBranchesAndDeletesCompleteSubtrees)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> color{};
        const auto root = scene.createEntity();
        const auto parent = scene.createEntity();
        const auto child = scene.createEntity();
        const auto leaf = scene.createEntity();
        ASSERT_TRUE(scene.setParent(parent, root));
        ASSERT_TRUE(scene.setParent(child, parent));
        ASSERT_TRUE(scene.setParent(leaf, root));
        const std::array partial{root, leaf, parent};
        operations.selectMany(partial, root);
        ASSERT_TRUE(operations.removeSelected(scene, color));
        EXPECT_FALSE(scene.lookup(leaf));
        EXPECT_EQ(scene.lookup(child)->parent, parent);
        EXPECT_EQ(scene.lookup(parent)->parent, root);
        EXPECT_TRUE(operations.messageError());
        EXPECT_NE(operations.message().find("Kept 2"), std::string::npos);
        EXPECT_TRUE(std::ranges::equal(operations.selectedEntities(), std::array{root, parent}));
        EXPECT_FALSE(operations.removeSelected(scene, color));
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_FALSE(operations.canUndo());
        EXPECT_EQ(scene.lookup(leaf)->parent, root);
        EXPECT_TRUE(std::ranges::equal(operations.selectedEntities(), partial));

        const std::array whole{parent, leaf, root, child};
        operations.selectMany(whole, child);
        ASSERT_TRUE(operations.remove(scene, color));
        EXPECT_TRUE(scene.entityCount() == 0);
        EXPECT_TRUE(operations.selectedEntities().empty());
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_FALSE(operations.canUndo());
        EXPECT_EQ(scene.lookup(parent)->parent, root);
        EXPECT_EQ(scene.lookup(child)->parent, parent);
        EXPECT_TRUE(std::ranges::equal(operations.selectedEntities(), whole));
        EXPECT_EQ(operations.selected(), child);
    }

    TEST(EditorOperationsHistoryTest, SelectedVisibilityUsesOneUndoAndSkipsUnchangedValues)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> color{};
        const auto first = scene.createEntity();
        const auto second = scene.createEntity({}, Scene::Transform{}, false);
        const auto other = scene.createEntity();
        operations.selectMany(std::array{first, second}, second);
        EXPECT_TRUE(operations.setSelectedVisible(scene, color, false));
        EXPECT_TRUE(operations.setSelectedVisible(scene, color, false));
        EXPECT_FALSE(scene.lookup(first)->visible);
        EXPECT_FALSE(scene.lookup(second)->visible);
        EXPECT_TRUE(scene.lookup(other)->visible);
        ASSERT_TRUE(operations.undo(scene, color));
        EXPECT_FALSE(operations.canUndo());
        EXPECT_TRUE(scene.lookup(first)->visible);
        EXPECT_FALSE(scene.lookup(second)->visible);
        EXPECT_TRUE(std::ranges::equal(operations.selectedEntities(), std::array{first, second}));
        EXPECT_EQ(operations.selected(), second);
    }

    TEST(EditorOperationsDirtyTest, CompositionTracksPersistentChangesAndIgnoresNoOps)
    {
        static_assert(!std::is_base_of_v<Editor::EditorSelection, Editor::EditorOperations>,
                      "EditorOperations 应组合而非公有继承 EditorSelection");

        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
        EXPECT_FALSE(operations.isDirty());
        EXPECT_FALSE(operations.clear(scene, clearColor));
        EXPECT_FALSE(operations.remove(scene, clearColor));
        EXPECT_FALSE(operations.duplicate(scene, clearColor).valid());
        EXPECT_FALSE(operations.isDirty());

        const auto first = scene.createEntity({}, Scene::Transform({1, 0, 0}), true, "对象A");
        const auto second = scene.createEntity({}, Scene::Transform({2, 0, 0}), true, "对象B");

        // 仅切换选择或写入相同值均不置脏。
        operations.select(first);
        EXPECT_EQ(operations.selected(), first);
        EXPECT_TRUE(operations.rename(scene, clearColor, "对象A"));
        EXPECT_TRUE(operations.setVisible(scene, clearColor, true));
        EXPECT_TRUE(operations.setTransform(scene, clearColor, Scene::Transform({1, 0, 0})));
        EXPECT_TRUE(operations.setLighting(scene, clearColor, scene.lighting()));
        EXPECT_TRUE(operations.setDisplay(scene, clearColor, scene.display()));
        EXPECT_TRUE(operations.setClearColor(scene, clearColor, clearColor));
        EXPECT_FALSE(operations.isDirty());

        // 真实修改（名称、可见性、TRS、灯光、背景色、复制、删除、清空）均正确置脏。
        const auto checkDirty = [&](auto fn) {
            Editor::EditorOperations op; Scene::Scene s;
            std::array<float, 4> bg{0.1f, 0.2f, 0.3f, 1.0f};
            op.select(s.createEntity({}, Scene::Transform({1, 0, 0}), true, "初始"));
            EXPECT_FALSE(op.isDirty());
            fn(op, s, bg);
            EXPECT_TRUE(op.isDirty());
        };
        checkDirty([](auto& op, auto& s, const auto& bg) { EXPECT_TRUE(op.rename(s, bg, "新名称")); });
        checkDirty([](auto& op, auto& s, const auto& bg) { EXPECT_TRUE(op.setVisible(s, bg, false)); });
        checkDirty([](auto& op, auto& s, const auto& bg) { EXPECT_TRUE(op.setTransform(s, bg, Scene::Transform({3, 4, 5}))); });
        checkDirty([](auto& op, auto& s, const auto& bg) { EXPECT_TRUE(op.duplicate(s, bg).valid()); });
        checkDirty([](auto& op, auto& s, const auto& bg) { EXPECT_TRUE(op.remove(s, bg)); });
        checkDirty([](auto& op, auto& s, const auto& bg) { EXPECT_TRUE(op.clear(s, bg)); });
        checkDirty([](auto& op, auto& s, const auto& bg) { auto l = s.lighting(); l.intensity = 2.5f; EXPECT_TRUE(op.setLighting(s, bg, l)); });
        checkDirty([](auto& op, auto& s, const auto& bg) {
            EXPECT_TRUE(op.setDisplay(s, bg, {Render::ToneMappingMode::Off, 2.0f}));
        });
        checkDirty([](auto& op, const auto& s, auto& bg) { EXPECT_TRUE(op.setClearColor(s, bg, {0.5f, 0.5f, 0.5f, 1.0f})); });

        // 删除场景外部已被销毁的实体不置脏。
        EXPECT_TRUE(scene.destroyEntity(second));
        operations.select(second);
        EXPECT_FALSE(operations.remove(scene, clearColor));
        EXPECT_FALSE(operations.isDirty());
    }

    TEST(EditorOperationsHistoryTest, DiscreteOperationsUndoRedoCapacityAndRevisionDirtySync)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};

        const auto idA = scene.createEntity({}, Scene::Transform({1, 0, 0}), true, "原始A");
        const auto idB = scene.createEntity({}, Scene::Transform({2, 0, 0}), false, "原始B");
        EXPECT_FALSE(operations.canUndo() || operations.canRedo() || operations.isDirty());

        // 1. 改名 -> 2. 可见性 -> 3. 变换 -> 4. 复制 -> 5. 灯光 -> 6. 背景色 -> 7. 删除 -> 8. 清空。
        operations.select(idA);
        ASSERT_TRUE(operations.rename(scene, clearColor, "重命名A"));
        ASSERT_TRUE(operations.setVisible(scene, clearColor, false));
        ASSERT_TRUE(operations.setTransform(scene, clearColor, Scene::Transform({9, 8, 7})));
        const auto idCopy = operations.duplicate(scene, clearColor);
        ASSERT_TRUE(idCopy.valid());
        auto lighting = scene.lighting();
        lighting.intensity = 2.0f;
        ASSERT_TRUE(operations.setLighting(scene, clearColor, lighting));
        ASSERT_TRUE(operations.setClearColor(scene, clearColor, {0.4f, 0.5f, 0.6f, 1.0f}));
        // 异常输入不污染历史栈。
        EXPECT_THROW(operations.rename(scene, clearColor, std::string("\xff", 1)), Error::Exception);
        auto badLighting = scene.lighting();
        badLighting.direction = {0, 0, 0};
        EXPECT_THROW(operations.setLighting(scene, clearColor, badLighting), Error::Exception);
        operations.select(idA);
        ASSERT_TRUE(operations.remove(scene, clearColor));
        EXPECT_FALSE(scene.lookup(idA));
        ASSERT_TRUE(operations.clear(scene, clearColor));
        EXPECT_TRUE(scene.entityCount() == 0);
        EXPECT_TRUE(operations.isDirty());

        operations.select(idCopy);
        EXPECT_FALSE(operations.rename(scene, clearColor, "missing"));

        // 逐步撤销全部 8 次离散编辑并检查恢复状态及初始修订脏状态。
        ASSERT_TRUE(operations.undo(scene, clearColor));
        ASSERT_EQ(scene.entityCount(), 2u);
        EXPECT_TRUE(scene.entityAt(0).id == idB && scene.entityAt(1).id == idCopy);

        ASSERT_TRUE(operations.undo(scene, clearColor));
        ASSERT_EQ(scene.entityCount(), 3u);
        EXPECT_TRUE(scene.entityAt(0).id == idA && scene.entityAt(0).name == "重命名A" &&
                    !scene.entityAt(0).visible && scene.entityAt(0).transform.position() == glm::vec3(9, 8, 7) &&
                    operations.selected() == idA);

        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_EQ(clearColor, (std::array<float, 4>{0.12f, 0.16f, 0.22f, 1.0f}));
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_FLOAT_EQ(scene.lighting().intensity, 1.0f);
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_TRUE(!scene.lookup(idCopy) && operations.selected() == idA);

        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(idA)->transform.position(), glm::vec3(1, 0, 0));
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_TRUE(scene.lookup(idA)->visible && operations.isDirty());
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_TRUE(scene.lookup(idA)->name == "原始A" && !operations.isDirty() && !operations.canUndo() && operations.canRedo());

        // 之后新建实体 ID 不与历史 Copy 冲突。
        const auto idNew = scene.createEntity();
        EXPECT_GT(idNew.value(), idCopy.value());
        EXPECT_TRUE(scene.destroyEntity(idNew));

        // 连续重做前 2 步后执行新编辑应截断 redo 栈。
        ASSERT_TRUE(operations.redo(scene, clearColor));
        EXPECT_TRUE(operations.isDirty() && scene.lookup(idA)->name == "重命名A");
        ASSERT_TRUE(operations.redo(scene, clearColor));
        EXPECT_TRUE(!scene.lookup(idA)->visible && operations.canRedo());
        ASSERT_TRUE(operations.setTransform(scene, clearColor, Scene::Transform({5, 5, 5})));
        EXPECT_FALSE(operations.canRedo());

        // 容量上限：65 次编辑仅保留最近 MAX_HISTORY 步，且最旧基线淘汰后保持 dirty。
        Editor::EditorOperations bounded; Scene::Scene boundedScene;
        std::array<float, 4> boundedColor{0, 0, 0, 1};
        const auto target = boundedScene.createEntity({}, Scene::Transform({0, 0, 0}));
        bounded.select(target);
        for (int s = 1; s <= 65; ++s) ASSERT_TRUE(bounded.setTransform(boundedScene, boundedColor, Scene::Transform({float(s), 0, 0})));
        EXPECT_EQ(bounded.historyEntries().front().label, "Oldest available state");
        size_t undos = 0; while (bounded.undo(boundedScene, boundedColor)) ++undos;
        EXPECT_TRUE(undos == Editor::EditorOperations::MAX_HISTORY &&
                    boundedScene.lookup(target)->transform.position().x == 1.0f && bounded.isDirty());

        // 显示设置：离散切换记 1 步，连续事务合并为 1 步，Undo/Redo 正确恢复，Off 保留 EV。
        Editor::EditorOperations displayOps;
        Scene::Scene displayScene;
        std::array<float, 4> displayBg{0.12f, 0.16f, 0.22f, 1.0f};
        EXPECT_TRUE(displayOps.setDisplay(displayScene, displayBg, {Render::ToneMappingMode::Reinhard, 2.5f}));
        EXPECT_TRUE(displayOps.setDisplay(displayScene, displayBg, {Render::ToneMappingMode::Off, 2.5f}));
        EXPECT_TRUE(displayOps.setDisplay(displayScene, displayBg, {Render::ToneMappingMode::Reinhard, 2.5f}));
        displayOps.beginTransaction(displayScene, displayBg);
        EXPECT_TRUE(displayOps.setDisplay(displayScene, displayBg, {Render::ToneMappingMode::Reinhard, 3.0f}));
        EXPECT_TRUE(displayOps.setDisplay(displayScene, displayBg, {Render::ToneMappingMode::Reinhard, 4.0f}));
        EXPECT_TRUE(displayOps.commitTransaction(displayScene, displayBg));
        EXPECT_EQ(displayScene.display(), (Render::DisplaySettings{Render::ToneMappingMode::Reinhard, 4.0f}));
        EXPECT_TRUE(displayOps.undo(displayScene, displayBg));
        EXPECT_EQ(displayScene.display(), (Render::DisplaySettings{Render::ToneMappingMode::Reinhard, 2.5f}));
        EXPECT_TRUE(displayOps.undo(displayScene, displayBg));
        EXPECT_EQ(displayScene.display(), (Render::DisplaySettings{Render::ToneMappingMode::Off, 2.5f}));
        EXPECT_TRUE(displayOps.redo(displayScene, displayBg));
        EXPECT_EQ(displayScene.display(), (Render::DisplaySettings{Render::ToneMappingMode::Reinhard, 2.5f}));
    }

    TEST(EditorOperationsHistoryTest, EnvironmentTransactionCoalescesAndCancels)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
        operations.beginTransaction(scene, clearColor);
        ASSERT_TRUE(operations.setEnvironmentPath(scene, clearColor, "environments/warm.hdr"));
        ASSERT_TRUE(operations.setEnvironmentPath(scene, clearColor, "environments/cool.hdr"));
        EXPECT_TRUE(operations.commitTransaction(scene, clearColor));
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_TRUE(scene.environmentPath().empty());
        EXPECT_FALSE(operations.canUndo());
        ASSERT_TRUE(operations.redo(scene, clearColor));
        EXPECT_EQ(scene.environmentPath(), "environments/cool.hdr");
        operations.beginTransaction(scene, clearColor);
        ASSERT_TRUE(operations.setEnvironmentPath(scene, clearColor, "Environments/COOL.HDR"));
        EXPECT_FALSE(operations.commitTransaction(scene, clearColor));
        operations.beginTransaction(scene, clearColor);
        ASSERT_TRUE(operations.setEnvironmentPath(scene, clearColor, ""));
        ASSERT_TRUE(operations.cancelTransaction(scene, clearColor));
        EXPECT_EQ(scene.environmentPath(), "environments/cool.hdr");
    }

    TEST(EditorOperationsHistoryTest, TransactionsMergeNoOpDiscardAndCancelRollback)
    {
        Editor::EditorOperations operations; Scene::Scene scene;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
        const auto entityId = scene.createEntity({}, Scene::Transform({0, 0, 0}), true, "初始名称");
        operations.select(entityId);
        EXPECT_FALSE(operations.inTransaction() || operations.commitTransaction(scene, clearColor) ||
                     operations.cancelTransaction(scene, clearColor));

        // 事务内多次连续属性编辑折叠为 1 条撤销记录。
        operations.beginTransaction(scene, clearColor);
        EXPECT_TRUE(operations.inTransaction());
        ASSERT_TRUE(operations.rename(scene, clearColor, "阶段名称") && operations.rename(scene, clearColor, "最终名称") &&
                    operations.setVisible(scene, clearColor, false) &&
                    operations.setTransform(scene, clearColor, Scene::Transform({1, 2, 3})) &&
                    operations.setTransform(scene, clearColor, Scene::Transform({4, 5, 6})));
        auto lighting = scene.lighting(); lighting.intensity = 2.5f;
        ASSERT_TRUE(operations.setLighting(scene, clearColor, lighting));
        lighting.ambient = 0.45f;
        ASSERT_TRUE(operations.setLighting(scene, clearColor, lighting) &&
                    operations.setClearColor(scene, clearColor, {0.3f, 0.4f, 0.5f, 1.0f}) &&
                    operations.setClearColor(scene, clearColor, {0.6f, 0.7f, 0.8f, 1.0f}));
        EXPECT_FALSE(operations.canUndo());

        // 重复 beginTransaction 保持最初起点，提交后 1 次撤销还原全部属性。
        operations.beginTransaction(scene, clearColor);
        EXPECT_TRUE(operations.commitTransaction(scene, clearColor) && !operations.inTransaction() && operations.canUndo() && operations.isDirty());
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_TRUE(!operations.canUndo() && !operations.isDirty() && operations.canRedo() &&
                    scene.lookup(entityId)->name == "初始名称" && scene.lookup(entityId)->visible &&
                    scene.lookup(entityId)->transform.position() == glm::vec3(0, 0, 0) &&
                    scene.lighting().intensity == 1.0f && clearColor == (std::array<float, 4>{0.12f, 0.16f, 0.22f, 1.0f}));

        // 修改后又改回原值的无变化事务静默丢弃，不清空 redo 栈。
        operations.beginTransaction(scene, clearColor);
        ASSERT_TRUE(operations.setTransform(scene, clearColor, Scene::Transform({9, 9, 9})) &&
                    operations.setTransform(scene, clearColor, Scene::Transform({0, 0, 0})));
        EXPECT_TRUE(!operations.commitTransaction(scene, clearColor) && !operations.canUndo() && !operations.isDirty() && operations.canRedo());

        // cancelTransaction 回滚快照并保留 redo 栈。
        operations.beginTransaction(scene, clearColor);
        ASSERT_TRUE(operations.rename(scene, clearColor, "被取消的修改") &&
                    operations.setClearColor(scene, clearColor, {0.9f, 0.1f, 0.1f, 1.0f}));
        EXPECT_TRUE(operations.cancelTransaction(scene, clearColor) && !operations.inTransaction() &&
                    !operations.canUndo() && !operations.isDirty() && operations.canRedo());
        EXPECT_TRUE(scene.lookup(entityId)->name == "初始名称" && clearColor == (std::array<float, 4>{0.12f, 0.16f, 0.22f, 1.0f}));

        // 离散操作和 undo 在事务挂起时自动先结算再执行。
        ASSERT_TRUE(operations.redo(scene, clearColor));
        EXPECT_EQ(scene.lookup(entityId)->name, "最终名称");
        operations.beginTransaction(scene, clearColor);
        ASSERT_TRUE(operations.setTransform(scene, clearColor, Scene::Transform({10, 0, 0})));
        const auto copyId = operations.duplicate(scene, clearColor);
        ASSERT_TRUE(copyId.valid());
        EXPECT_FALSE(operations.inTransaction());
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_FALSE(scene.lookup(copyId));
        EXPECT_EQ(scene.lookup(entityId)->transform.position(), glm::vec3(10, 0, 0));
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(entityId)->transform.position(), glm::vec3(4, 5, 6));

        operations.beginTransaction(scene, clearColor);
        auto modifiedLight = scene.lighting();
        modifiedLight.intensity = 3.5f;
        ASSERT_TRUE(operations.setLighting(scene, clearColor, modifiedLight));
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_FALSE(operations.inTransaction());
        EXPECT_FLOAT_EQ(scene.lighting().intensity, 2.5f);
    }

    TEST(EditorOperationsFileTest, SavesLoadsPreservesAssociationOnFailureAndResetsHistory)
    {
        const fs::path sandbox = fs::temp_directory_path() / "incubator_editor_cpu_file_test";
        fs::remove_all(sandbox);
        fs::create_directories(sandbox);
        auto io = FileIO::createPlatformFileIO();

        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
        const auto id = scene.createEntity(nullptr, Scene::Transform({1, 2, 3}), true, "纯CPU实体");
        operations.select(id);
        ASSERT_TRUE(operations.rename(scene, clearColor, "待保存实体"));
        EXPECT_TRUE(operations.isDirty() && operations.canUndo());

        const std::string primary = Utils::Utf8::toUtf8String(sandbox / "primary.json");
        ASSERT_TRUE(operations.save(*io, scene, clearColor, primary));
        EXPECT_TRUE(operations.currentFile() == primary && !operations.isDirty() && !operations.messageError() && operations.canUndo());

        // 保存或加载失败时保持原有文件关联、选中状态与编辑历史。
        ASSERT_TRUE(operations.setTransform(scene, clearColor, Scene::Transform({4, 5, 6})));
        EXPECT_FALSE(operations.save(*io, scene, clearColor, Utils::Utf8::toUtf8String(sandbox / "missing-dir/bad.json")));
        EXPECT_TRUE(operations.messageError() && operations.currentFile() == primary && operations.isDirty() && operations.canUndo());

        EXPECT_FALSE(operations.load(*io, Utils::Utf8::toUtf8String(sandbox / "missing.json")).has_value());
        EXPECT_TRUE(operations.messageError() && operations.currentFile() == primary && operations.selected() == id && operations.canUndo());

        // 无效相机投影不能替换当前文件或清空历史。
        Scene::SceneDescription invalid;
        invalid.entities.emplace_back().camera = Scene::CameraComponent{};
        auto json = Scene::encodeScene(invalid);
        const std::string field = "\"farPlane\": 100";
        const auto at = json.find(field);
        ASSERT_NE(at, std::string::npos);
        json.replace(at, field.size(), "\"farPlane\": 0");
        std::ofstream(sandbox / "invalid.json") << json;
        EXPECT_FALSE(operations.load(*io, Utils::Utf8::toUtf8String(sandbox / "invalid.json")));
        EXPECT_EQ(operations.currentFile(), primary);
        EXPECT_EQ(operations.selected(), id);
        EXPECT_TRUE(operations.isDirty() && operations.canUndo());

        // 加载成功切换文件关联并清空编辑历史、选中与脏标记。
        const std::string secondary = Utils::Utf8::toUtf8String(sandbox / "secondary.json");
        {
            Scene::Scene other;
            const auto camera = other.createEntity(nullptr, Scene::Transform({7, 8, 9}), false, "已加载");
            ASSERT_TRUE(other.setCameraComponent(camera, {{}, true}));
            ASSERT_TRUE(operations.save(*io, other, {0.3f, 0.4f, 0.5f, 1.0f}, secondary));
        }
        ASSERT_TRUE(operations.save(*io, scene, clearColor, primary) && operations.setVisible(scene, clearColor, false));
        const auto loaded = operations.load(*io, secondary);
        ASSERT_TRUE(loaded.has_value());
        EXPECT_TRUE(operations.currentFile() == secondary && !operations.isDirty() && !operations.canUndo() &&
                    !operations.canRedo() && !operations.selected().valid());
        ASSERT_TRUE(loaded->scene->entityCount() == 1u && loaded->scene->entityAt(0).name == "已加载");
        ASSERT_TRUE(loaded->scene->primaryCamera());
        EXPECT_EQ(loaded->scene->primaryCamera()->position(), glm::vec3(7, 8, 9));
        fs::remove_all(sandbox);
    }

    TEST(EditorOperationsTest, ReloadWithoutCachedModelsRespectsActiveTransaction)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        const std::array<float, 4> clearColor{0, 0, 0, 1};
        operations.beginTransaction(scene, clearColor);
        EXPECT_FALSE(operations.reloadModel(scene, "models/model.gltf"));
        EXPECT_TRUE(operations.messageError());
        EXPECT_TRUE(operations.inTransaction());
        EXPECT_FALSE(operations.commitTransaction(scene, clearColor));

        const auto result = operations.reloadModel(scene, "models/model.gltf");
        ASSERT_TRUE(result);
        EXPECT_EQ(result->reloadedVariants, 0u);
        EXPECT_EQ(result->updatedEntities, 0u);
        EXPECT_EQ(result->updatedHistorySnapshots, 0u);
        EXPECT_FALSE(operations.messageError());
        EXPECT_FALSE(operations.isDirty());
        EXPECT_FALSE(operations.canUndo());
    }

    TEST(EditorOperationsCpuTest, ShadowsIblFxaaTrackHistoryTransactionsDirtyStateAndValidation)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
        EXPECT_FALSE(operations.isDirty());

        // 连续滑块事务将多步阴影参数调整合并为单条撤销记录。
        operations.beginTransaction(scene, clearColor);
        for (const float bias : {0.004f, 0.005f, 0.0065f})
        {
            auto s = scene.shadows();
            s.depthBias = bias;
            EXPECT_TRUE(operations.setShadows(scene, clearColor, s));
        }
        EXPECT_TRUE(operations.commitTransaction(scene, clearColor));
        EXPECT_TRUE(operations.isDirty());
        EXPECT_TRUE(operations.canUndo());
        EXPECT_FLOAT_EQ(scene.shadows().depthBias, 0.0065f);

        // 非法阴影设置必须被拒绝且不破坏已有参数、事务与历史栈。
        auto invalid = scene.shadows();
        invalid.resolution = 1000u;
        EXPECT_THROW(operations.setShadows(scene, clearColor, invalid), Error::Exception);
        EXPECT_FLOAT_EQ(scene.shadows().depthBias, 0.0065f);

        // 依次变更阴影关闭、IBL 开启与 FXAA 开启并验证 Undo/Redo 精确还原。
        auto disabled = scene.shadows();
        disabled.enabled = false;
        disabled.spotShadowResolution = 256u;
        EXPECT_TRUE(operations.setShadows(scene, clearColor, disabled));
        EXPECT_TRUE(operations.setIblEnabled(scene, clearColor, true));
        EXPECT_TRUE(operations.setFxaaEnabled(scene, clearColor, true));
        EXPECT_FALSE(scene.shadows().enabled);
        EXPECT_EQ(scene.shadows().spotShadowResolution, 256u);
        EXPECT_TRUE(scene.iblEnabled());
        EXPECT_TRUE(scene.fxaaEnabled());

        EXPECT_TRUE(operations.undo(scene, clearColor));
        EXPECT_FALSE(scene.fxaaEnabled());
        EXPECT_TRUE(operations.undo(scene, clearColor));
        EXPECT_FALSE(scene.iblEnabled());
        EXPECT_TRUE(operations.undo(scene, clearColor));
        EXPECT_TRUE(scene.shadows().enabled);
        EXPECT_FLOAT_EQ(scene.shadows().depthBias, 0.0065f);
        EXPECT_TRUE(operations.undo(scene, clearColor));
        EXPECT_EQ(scene.shadows(), Scene::defaultSceneShadows());
        EXPECT_FALSE(operations.isDirty());
        EXPECT_FALSE(operations.canUndo());

        for (int i = 0; i < 4; ++i)
            EXPECT_TRUE(operations.redo(scene, clearColor));
        EXPECT_FALSE(scene.shadows().enabled);
        EXPECT_TRUE(scene.iblEnabled());
        EXPECT_TRUE(scene.fxaaEnabled());

        // newDocument 按场景默认值复位阴影、IBL 与 FXAA，并保持干净状态。
        operations.newDocument(scene, clearColor);
        EXPECT_EQ(scene.shadows(), Scene::defaultSceneShadows());
        EXPECT_FALSE(scene.iblEnabled());
        EXPECT_FALSE(scene.fxaaEnabled());
        EXPECT_FALSE(operations.isDirty());
    }

    TEST(EditorOperationsHistoryTest, HistoryLabelsJumpToHistoryAndDirtyRevisionSync)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        const auto id = scene.createEntity(nullptr, Scene::Transform({0.0f, 0.0f, 0.0f}), true, "Item");
        operations.select(id);

        EXPECT_TRUE(operations.undoLabel().empty());
        EXPECT_TRUE(operations.redoLabel().empty());

        ASSERT_TRUE(operations.rename(scene, clearColor, "Step1"));
        EXPECT_EQ(operations.undoLabel(), "Rename object");

        operations.beginTransaction(scene, clearColor, "Move light");
        auto lighting = scene.lighting();
        lighting.intensity = 2.5f;
        ASSERT_TRUE(operations.setLighting(scene, clearColor, lighting));
        ASSERT_TRUE(operations.commitTransaction(scene, clearColor));
        EXPECT_EQ(operations.undoLabel(), "Move light");

        ASSERT_TRUE(operations.setTransform(scene, clearColor, Scene::Transform({3.0f, 0.0f, 0.0f})));
        EXPECT_EQ(operations.undoLabel(), "Transform object");

        const auto entries = operations.historyEntries();
        ASSERT_EQ(entries.size(), 4u);
        EXPECT_EQ(entries[0].label, "Initial state");
        EXPECT_TRUE(entries[0].isSaved);
        EXPECT_FALSE(entries[0].isCurrent);
        EXPECT_EQ(entries[1].label, "Rename object");
        EXPECT_EQ(entries[2].label, "Move light");
        EXPECT_EQ(entries[3].label, "Transform object");
        EXPECT_TRUE(entries[3].isCurrent);

        EXPECT_FALSE(operations.jumpToHistory(scene, clearColor, 99u));
        ASSERT_TRUE(operations.jumpToHistory(scene, clearColor, 0u));
        EXPECT_FALSE(operations.isDirty());
        EXPECT_EQ(scene.lookup(id)->name, "Item");
        EXPECT_FLOAT_EQ(scene.lighting().intensity, 1.0f);
        EXPECT_EQ(operations.redoLabel(), "Rename object");

        ASSERT_TRUE(operations.jumpToHistory(scene, clearColor, 2u));
        EXPECT_TRUE(operations.isDirty());
        EXPECT_EQ(scene.lookup(id)->name, "Step1");
        EXPECT_FLOAT_EQ(scene.lighting().intensity, 2.5f);
        EXPECT_EQ(scene.lookup(id)->transform.position(), glm::vec3(0.0f, 0.0f, 0.0f));
        EXPECT_EQ(operations.undoLabel(), "Move light");
        EXPECT_EQ(operations.redoLabel(), "Transform object");

        ASSERT_TRUE(operations.jumpToHistory(scene, clearColor, 3u));
        EXPECT_EQ(scene.lookup(id)->transform.position(), glm::vec3(3.0f, 0.0f, 0.0f));
    }

    TEST(EditorOperationsHistoryTest, ResetSelectedTransformFoldsIntoSingleUndoAndIgnoresNoOps)
    {
        Editor::EditorOperations operations;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        const auto a = scene.createEntity(
            nullptr,
            Scene::Transform({2.0f, 3.0f, 4.0f}, glm::angleAxis(0.5f, glm::vec3(0.0f, 1.0f, 0.0f)),
                             {2.0f, 2.0f, 2.0f}),
            true, "A");
        const auto b = scene.createEntity(
            nullptr,
            Scene::Transform({-1.0f, 5.0f, 0.0f}, glm::angleAxis(-0.3f, glm::vec3(1.0f, 0.0f, 0.0f)),
                             {0.5f, 1.5f, 1.0f}),
            true, "B");
        const std::array sel{a, b};
        operations.selectMany(sel, a);

        ASSERT_TRUE(operations.resetSelectedTransform(scene, clearColor, true, false, false));
        EXPECT_EQ(scene.lookup(a)->transform.position(), glm::vec3(0.0f));
        EXPECT_EQ(scene.lookup(b)->transform.position(), glm::vec3(0.0f));
        EXPECT_EQ(operations.undoLabel(), "Reset position");
        EXPECT_FALSE(operations.resetSelectedTransform(scene, clearColor, true, false, false));

        ASSERT_TRUE(operations.resetSelectedTransform(scene, clearColor, false, true, false));
        EXPECT_NEAR(std::abs(glm::dot(scene.lookup(a)->transform.rotation(), glm::quat(1.0f, 0.0f, 0.0f, 0.0f))), 1.0f,
                    1e-5f);
        EXPECT_EQ(operations.undoLabel(), "Reset rotation");

        ASSERT_TRUE(operations.resetSelectedTransform(scene, clearColor, false, false, true));
        EXPECT_EQ(scene.lookup(a)->transform.scale(), glm::vec3(1.0f));
        EXPECT_EQ(scene.lookup(b)->transform.scale(), glm::vec3(1.0f));
        EXPECT_EQ(operations.undoLabel(), "Reset scale");

        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(a)->transform.scale(), glm::vec3(2.0f));
        ASSERT_TRUE(operations.undo(scene, clearColor));
        ASSERT_TRUE(operations.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(a)->transform.position(), glm::vec3(2.0f, 3.0f, 4.0f));
        EXPECT_FALSE(operations.isDirty());
    }

    TEST(EditorOperationsHistoryTest, ComponentLightEditingTransactionsUndoRedoAndDirtyState)
    {
        Editor::EditorOperations ops;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};

        const auto empty = ops.createEmpty(scene, clearColor, "Rig");
        ASSERT_TRUE(empty.valid());
        ASSERT_TRUE(ops.isDirty());
        EXPECT_TRUE(ops.undo(scene, clearColor));
        EXPECT_FALSE(ops.isDirty());
        EXPECT_TRUE(ops.redo(scene, clearColor));
        EXPECT_TRUE(ops.isDirty());

        Scene::LightComponent spot;
        spot.type = Render::LocalLightType::Spot;
        spot.intensity = 4.0f;
        ASSERT_TRUE(ops.setEntityLight(scene, clearColor, empty, spot));
        EXPECT_TRUE(ops.isDirty());
        EXPECT_EQ(scene.lookup(empty)->light, spot);
        EXPECT_EQ(ops.undoLabel(), "Add light component");

        // 等值操作不入栈；未初始化 cache_ 时路径加载失败不改变场景或历史。
        const size_t stepsBefore = ops.historyEntries().size();
        EXPECT_TRUE(ops.setEntityLight(scene, clearColor, empty, spot));
        EXPECT_EQ(ops.historyEntries().size(), stepsBefore);
        EXPECT_FALSE(ops.setEntityModelFromPath(scene, clearColor, empty, "models/missing.gltf"));
        EXPECT_EQ(ops.historyEntries().size(), stepsBefore);

        // 非法参数拒绝且不改变原状态。
        auto invalid = spot;
        invalid.range = -1.0f;
        EXPECT_FALSE(ops.setEntityLight(scene, clearColor, empty, invalid));
        EXPECT_EQ(scene.lookup(empty)->light->range, spot.range);

        // 连续编辑合并为一项；取消事务可恢复原值。
        ops.beginTransaction(scene, clearColor, "Tune light");
        spot.intensity = 6.0f;
        ASSERT_TRUE(ops.setEntityLight(scene, clearColor, empty, spot));
        spot.intensity = 8.0f;
        ASSERT_TRUE(ops.setEntityLight(scene, clearColor, empty, spot));
        EXPECT_TRUE(ops.commitTransaction(scene, clearColor));
        EXPECT_EQ(ops.historyEntries().size(), stepsBefore + 1u);
        EXPECT_FLOAT_EQ(scene.lookup(empty)->light->intensity, 8.0f);

        ops.beginTransaction(scene, clearColor, "Cancel light");
        spot.intensity = 15.0f;
        ASSERT_TRUE(ops.setEntityLight(scene, clearColor, empty, spot));
        EXPECT_TRUE(ops.cancelTransaction(scene, clearColor));
        EXPECT_FLOAT_EQ(scene.lookup(empty)->light->intensity, 8.0f);
        EXPECT_EQ(ops.historyEntries().size(), stepsBefore + 1u);

        // 移除灯光 -> 撤销 -> 重做，保持实体身份与脏状态一致。
        ASSERT_TRUE(ops.removeEntityLight(scene, clearColor, empty));
        EXPECT_FALSE(scene.lookup(empty)->light);
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_FLOAT_EQ(scene.lookup(empty)->light->intensity, 8.0f);
        ASSERT_TRUE(ops.redo(scene, clearColor));
        EXPECT_FALSE(scene.lookup(empty)->light);
        ASSERT_TRUE(ops.undo(scene, clearColor));
        ASSERT_TRUE(ops.undo(scene, clearColor));
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_FALSE(scene.lookup(empty)->light);
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_FALSE(ops.isDirty());

        // 满 16 盏时 createLight 在创建空实体前拒绝且不改状态。
        while (scene.lightCount() < Render::MAX_LOCAL_LIGHTS)
            ASSERT_TRUE(ops.createLight(scene, clearColor, Render::LocalLightType::Point).valid());
        const size_t fullEntityCount = scene.entityCount();
        const auto primaryBefore = ops.selected();
        const bool dirtyBefore = ops.isDirty();
        const size_t fullSteps = ops.historyEntries().size();
        EXPECT_FALSE(ops.createLight(scene, clearColor, Render::LocalLightType::Spot).valid());
        EXPECT_EQ(scene.entityCount(), fullEntityCount);
        EXPECT_EQ(ops.selected(), primaryBefore);
        EXPECT_EQ(ops.isDirty(), dirtyBefore);
        EXPECT_EQ(ops.historyEntries().size(), fullSteps);
    }

    TEST(EditorOperationsHistoryTest, DuplicateSelectedRejectsStaleSelectionWithoutPartialCopies)
    {
        Editor::EditorOperations ops;
        Scene::Scene scene;
        std::array<float, 4> color{};
        const auto first = scene.createEntity();
        const auto stale = scene.createEntity();
        const std::array selected{first, stale};
        ops.selectMany(selected, first);
        ASSERT_TRUE(scene.destroyEntity(stale));

        EXPECT_FALSE(ops.duplicateSelected(scene, color).valid());
        EXPECT_EQ(scene.entityCount(), 1u);
        EXPECT_EQ(ops.selected(), first);
        EXPECT_TRUE(std::ranges::equal(ops.selectedEntities(), selected));
        EXPECT_FALSE(ops.isDirty());
        EXPECT_FALSE(ops.canUndo());
    }

    TEST(EditorOperationsHistoryTest, DuplicateSelectedPreflightsLightCapacityAndPreservesParentHierarchy)
    {
        Editor::EditorOperations ops;
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};

        const auto parent = scene.createEntity({}, Scene::Transform({1, 0, 0}), true, "Parent");
        const auto lampA = scene.createEntity({}, Scene::Transform({0, 2, 0}), false, "LampA");
        const auto lampB = scene.createEntity({}, Scene::Transform({0, 3, 0}), true, "LampB");
        const auto plain = scene.createEntity({}, Scene::Transform({2, 0, 0}), true, "Plain");
        ASSERT_TRUE(scene.setParent(lampA, parent));

        Scene::LightComponent disabledLight;
        disabledLight.enabled = false;
        ASSERT_TRUE(scene.setLight(lampA, disabledLight));
        ASSERT_TRUE(scene.setLight(lampB, Scene::LightComponent{}));
        while (scene.lightCount() < Render::MAX_LOCAL_LIGHTS - 1u)
        {
            const auto filler = scene.createEntity();
            ASSERT_TRUE(scene.setLight(filler, Scene::LightComponent{}));
        }
        ASSERT_EQ(scene.lightCount(), Render::MAX_LOCAL_LIGHTS - 1u);

        // 已有 15 盏：复制普通对象 + 2 盏灯整批拒绝，所有状态保持不变。
        ops.selectMany(std::array{plain, lampA, lampB}, lampA);
        const size_t entitiesBefore = scene.entityCount();
        const size_t stepsBefore = ops.historyEntries().size();
        EXPECT_FALSE(ops.duplicateSelected(scene, clearColor).valid());
        EXPECT_EQ(scene.entityCount(), entitiesBefore);
        EXPECT_EQ(scene.lightCount(), Render::MAX_LOCAL_LIGHTS - 1u);
        EXPECT_EQ(ops.selected(), lampA);
        EXPECT_EQ(ops.selectedEntities().size(), 3u);
        EXPECT_FALSE(ops.isDirty());
        EXPECT_EQ(ops.historyEntries().size(), stepsBefore);

        // 复制 1 盏灯 + 父子同时入选 + 普通对象成功，仅产生一个历史项并重映射父级。
        ops.selectMany(std::array{parent, lampA, plain}, lampA);
        const auto primaryCopy = ops.duplicateSelected(scene, clearColor);
        ASSERT_TRUE(primaryCopy.valid());
        EXPECT_EQ(scene.lightCount(), Render::MAX_LOCAL_LIGHTS);
        EXPECT_EQ(scene.entityCount(), entitiesBefore + 3u);
        EXPECT_EQ(ops.historyEntries().size(), stepsBefore + 1u);
        const auto copiedParent = ops.selectedEntities()[0];
        const auto copiedLamp = ops.selectedEntities()[1];
        EXPECT_EQ(copiedLamp, primaryCopy);
        EXPECT_EQ(scene.lookup(copiedLamp)->parent, copiedParent);
        EXPECT_EQ(scene.lookup(copiedLamp)->light, disabledLight);

        // 已有 16 盏时仍允许复制无灯实体。
        ops.select(plain);
        const auto plainCopy = ops.duplicateSelected(scene, clearColor);
        ASSERT_TRUE(plainCopy.valid());
        EXPECT_EQ(scene.lightCount(), Render::MAX_LOCAL_LIGHTS);

        // 撤销两次恢复到初始 15 盏状态。
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_EQ(scene.entityCount(), entitiesBefore + 3u);
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_EQ(scene.entityCount(), entitiesBefore);
        EXPECT_EQ(scene.lightCount(), Render::MAX_LOCAL_LIGHTS - 1u);
        ASSERT_TRUE(ops.redo(scene, clearColor));
        EXPECT_EQ(scene.lookup(copiedLamp)->parent, copiedParent);
        EXPECT_EQ(scene.lightCount(), Render::MAX_LOCAL_LIGHTS);
    }

    TEST(EditorOperationsHistoryTest, ScriptComponentAttachReplaceRemoveUndoRedoAndDirtyState)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
        Editor::EditorOperations ops;

        const auto entity = scene.createEntity(nullptr, Scene::Transform{}, true, "Actor");
        ASSERT_TRUE(entity.valid());
        EXPECT_FALSE(ops.isDirty());

        // 非法路径拒绝，不改变场景与脏状态。
        EXPECT_FALSE(ops.setEntityScript(scene, clearColor, entity, "../escape.lua"));
        EXPECT_FALSE(scene.lookup(entity)->script.has_value());
        EXPECT_FALSE(ops.isDirty());

        // 添加规范化路径。
        ASSERT_TRUE(ops.setEntityScript(scene, clearColor, entity, "Scripts\\Player.LUA"));
        ASSERT_TRUE(scene.lookup(entity)->script.has_value());
        EXPECT_EQ(scene.lookup(entity)->script->path, "scripts/player.lua");
        EXPECT_TRUE(ops.isDirty());

        // 重复设置同一路径不新增历史步骤。
        const size_t stepsAfterAttach = ops.historyEntries().size();
        EXPECT_TRUE(ops.setEntityScript(scene, clearColor, entity, "scripts/player.lua"));
        EXPECT_EQ(ops.historyEntries().size(), stepsAfterAttach);

        // 替换路径与移除组件。
        ASSERT_TRUE(ops.setEntityScript(scene, clearColor, entity, "scripts/spin.lua"));
        EXPECT_EQ(scene.lookup(entity)->script->path, "scripts/spin.lua");
        ASSERT_TRUE(ops.setEntityScript(scene, clearColor, entity, std::nullopt));
        EXPECT_FALSE(scene.lookup(entity)->script.has_value());

        // 逐步撤销与重做。
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(entity)->script->path, "scripts/spin.lua");
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(entity)->script->path, "scripts/player.lua");
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_FALSE(scene.lookup(entity)->script.has_value());
        EXPECT_FALSE(ops.isDirty());
        ASSERT_TRUE(ops.redo(scene, clearColor));
        EXPECT_EQ(scene.lookup(entity)->script->path, "scripts/player.lua");
        EXPECT_TRUE(ops.isDirty());

        // 复制保留脚本引用，修改副本不影响源实体。
        ops.select(entity);
        const auto copy = ops.duplicateSelected(scene, clearColor);
        ASSERT_TRUE(copy.valid());
        EXPECT_EQ(scene.lookup(copy)->script->path, "scripts/player.lua");
        ASSERT_TRUE(ops.setEntityScript(scene, clearColor, copy, "scripts/other.lua"));
        EXPECT_EQ(scene.lookup(entity)->script->path, "scripts/player.lua");
        EXPECT_EQ(scene.lookup(copy)->script->path, "scripts/other.lua");
    }
}  // namespace
