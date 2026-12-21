#include "app/editor/editing/editor_alignment.h"
#include "app/editor/editing/editor_operations.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <unordered_map>
#include <vector>

#include "runtime/scene/scene.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Editor;

    TEST(EditorAlignmentCpuTest, SnapToGroundHandlesRotationScaleAndMultiSelection)
    {
        Scene::Scene scene;
        std::unordered_map<uint64_t, Math::Aabb> boxes;

        // 1. 无旋转单位立方体：local min.y = -0.5，放在 y = 3.0 -> 应落到 y = 0.5。
        const auto a = scene.createEntity(nullptr, Scene::Transform({0.0f, 3.0f, 0.0f}), true, "A");
        boxes[a.value()] = Math::Aabb({-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f});

        // 2. 绕 Z 旋转 45 度且非均匀缩放的立方体：世界半高 = 0.5 * sqrt(2) * (scaleY?) -> 直接用 AABB 变换核对。
        const glm::quat rot45 = glm::angleAxis(glm::radians(45.0f), glm::vec3(0.0f, 0.0f, 1.0f));
        const auto b = scene.createEntity(nullptr, Scene::Transform({2.0f, 5.0f, 0.0f}, rot45, {2.0f, 1.0f, 1.0f}),
                                          true, "B");
        boxes[b.value()] = Math::Aabb({-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f});

        // 3. 已贴地实体：应被跳过，不出现在更新列表中。
        const auto c = scene.createEntity(nullptr, Scene::Transform({-2.0f, 0.5f, 0.0f}), true, "C");
        boxes[c.value()] = Math::Aabb({-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f});

        const LocalBoundsResolver resolver = [&](const Scene::EntityView& entity) -> std::optional<Math::Aabb> {
            const auto it = boxes.find(entity.id.value());
            return it == boxes.end() ? std::nullopt : std::optional<Math::Aabb>(it->second);
        };

        const std::vector<Scene::EntityId> selected{a, b, c};
        const auto updates = computeSnapToGround(scene, selected, 0.0f, resolver);
        ASSERT_EQ(updates.size(), 2u);

        for (const auto& u : updates)
            scene.setTransform(u.id, u.transform);

        for (const auto id : selected)
        {
            const auto worldMat = scene.worldMatrix(id);
            ASSERT_TRUE(worldMat.has_value());
            const auto worldAabb = boxes.at(id.value()).transformed(*worldMat);
            ASSERT_TRUE(worldAabb.has_value());
            EXPECT_NEAR(worldAabb->min.y, 0.0f, 1e-4f);
        }

        // 全部贴地后再计算应为空（零脏标记保护）。
        EXPECT_TRUE(computeSnapToGround(scene, selected, 0.0f, resolver).empty());
    }

    TEST(EditorAlignmentCpuTest, ParentHierarchyInvertsParentRotationAndScaleAndSkipsCoveredChildren)
    {
        Scene::Scene scene;
        std::unordered_map<uint64_t, Math::Aabb> boxes;

        // 父级绕 X 旋转 90 度并整体缩放 2 倍，位于 (0, 4, 0)。
        const glm::quat parentRot = glm::angleAxis(glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
        const auto parent =
            scene.createEntity(nullptr, Scene::Transform({0.0f, 4.0f, 0.0f}, parentRot, {2.0f, 2.0f, 2.0f}), true,
                               "Parent");
        const auto child = scene.createEntity(nullptr, Scene::Transform({0.0f, 1.0f, 0.0f}), true, "Child");
        ASSERT_TRUE(scene.setParent(child, parent));
        boxes[child.value()] = Math::Aabb({-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f});

        const LocalBoundsResolver resolver = [&](const Scene::EntityView& entity) -> std::optional<Math::Aabb> {
            const auto it = boxes.find(entity.id.value());
            return it == boxes.end() ? std::nullopt : std::optional<Math::Aabb>(it->second);
        };

        // 同时选中父与子时，仅返回顶层父节点，避免双重位移。
        const auto topLevel = filterTopLevelSelectedEntities(scene, std::array{parent, child});
        ASSERT_EQ(topLevel.size(), 1u);
        EXPECT_EQ(topLevel.front(), parent);

        // 仅选中子节点时，通过父世界逆矩阵准确回写局部坐标使世界 min.y == 0。
        const auto updates = computeSnapToGround(scene, std::array{child}, 0.0f, resolver);
        ASSERT_EQ(updates.size(), 1u);
        scene.setTransform(updates[0].id, updates[0].transform);
        const auto childWorld = scene.worldMatrix(child);
        ASSERT_TRUE(childWorld.has_value());
        const auto worldAabb = boxes.at(child.value()).transformed(*childWorld);
        ASSERT_TRUE(worldAabb.has_value());
        EXPECT_NEAR(worldAabb->min.y, 0.0f, 1e-4f);
        // 旋转与缩放应原样保留。
        EXPECT_EQ(scene.lookup(child)->transform.scale(), glm::vec3(1.0f));
    }

    TEST(EditorAlignmentCpuTest, AlignMinCenterMaxAndDistributeAlongAxes)
    {
        Scene::Scene scene;
        std::unordered_map<uint64_t, Math::Aabb> boxes;
        const Math::Aabb unit({-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f});

        const auto e1 = scene.createEntity(nullptr, Scene::Transform({0.0f, 1.0f, -2.0f}), true, "E1");
        const auto e2 = scene.createEntity(nullptr, Scene::Transform({1.0f, 3.0f, 0.0f}, {1, 0, 0, 0}, {2, 2, 2}),
                                           true, "E2");
        const auto e3 = scene.createEntity(nullptr, Scene::Transform({6.0f, 2.0f, 4.0f}), true, "E3");
        boxes[e1.value()] = unit;
        boxes[e2.value()] = unit;
        boxes[e3.value()] = unit;

        const LocalBoundsResolver resolver = [&](const Scene::EntityView& entity) -> std::optional<Math::Aabb> {
            const auto it = boxes.find(entity.id.value());
            return it == boxes.end() ? std::nullopt : std::optional<Math::Aabb>(it->second);
        };
        const std::vector<Scene::EntityId> all{e1, e2, e3};

        // 1. 以 e1 为主选中，沿 X 轴 Min 对齐：e1 min.x = -0.5，故 e2/e3 的 min.x 都应变为 -0.5。
        const auto alignXMin =
            computeAlignEntities(scene, all, e1, AlignAxis::X, AlignMode::Min, AlignReference::Primary, resolver);
        ASSERT_EQ(alignXMin.size(), 2u);
        for (const auto& u : alignXMin)
        {
            const auto ent = scene.lookup(u.id);
            const float halfX = 0.5f * ent->transform.scale().x;
            EXPECT_NEAR(u.transform.position().x - halfX, -0.5f, 1e-4f);
        }

        // 2. 按选区整体边界沿 Y 轴 Max 对齐：e2 的 max.y = 4.0，e1/e3 应升至 max.y = 4.0。
        const auto alignYMax = computeAlignEntities(scene, all, e1, AlignAxis::Y, AlignMode::Max,
                                                    AlignReference::SelectionBounds, resolver);
        ASSERT_EQ(alignYMax.size(), 2u);
        for (const auto& u : alignYMax)
            EXPECT_NEAR(u.transform.position().y + 0.5f, 4.0f, 1e-4f);

        // 3. 沿 Z 轴 Center 对齐到 e1 (z = -2.0)。
        const auto alignZCenter =
            computeAlignEntities(scene, all, e1, AlignAxis::Z, AlignMode::Center, AlignReference::Primary, resolver);
        ASSERT_EQ(alignZCenter.size(), 2u);
        for (const auto& u : alignZCenter)
            EXPECT_NEAR(u.transform.position().z, -2.0f, 1e-4f);

        // 4. 沿 X 轴均匀分布：首尾 e1(0.0) 与 e3(6.0) 不动，中间 e2 中心应移到 3.0。
        const auto distX = computeDistributeEntities(scene, all, AlignAxis::X, resolver);
        ASSERT_EQ(distX.size(), 1u);
        EXPECT_EQ(distX[0].id, e2);
        EXPECT_NEAR(distX[0].transform.position().x, 3.0f, 1e-4f);

        // 5. 数量不足时返回空。
        EXPECT_TRUE(computeAlignEntities(scene, std::array{e1}, e1, AlignAxis::X, AlignMode::Center).empty());
        EXPECT_TRUE(computeDistributeEntities(scene, std::array{e1, e2}, AlignAxis::X).empty());
    }

    TEST(EditorAlignmentCpuTest, ApplyTransformsFoldsIntoSingleUndoAndIgnoresNoOps)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        const auto a = scene.createEntity(nullptr, Scene::Transform({0.0f, 2.0f, 0.0f}), true, "A");
        const auto b = scene.createEntity(nullptr, Scene::Transform({1.0f, 4.0f, 0.0f}), true, "B");

        EditorOperations ops;
        // 无实际变动时不入栈、不置脏。
        EXPECT_FALSE(ops.applyTransforms(scene, clearColor, {}, "noop"));
        EXPECT_FALSE(ops.canUndo());
        EXPECT_FALSE(ops.isDirty());

        const auto updates = computeSnapToGround(scene, std::array{a, b});
        ASSERT_EQ(updates.size(), 2u);
        ASSERT_TRUE(ops.applyTransforms(scene, clearColor, updates, "Snapped 2 objects to ground"));
        EXPECT_TRUE(ops.canUndo());
        EXPECT_TRUE(ops.isDirty());
        EXPECT_NEAR(scene.lookup(a)->transform.position().y, 0.0f, 1e-5f);
        EXPECT_NEAR(scene.lookup(b)->transform.position().y, 0.0f, 1e-5f);

        // 单步 Undo 一次性恢复全部对象位置与干净状态。
        ASSERT_TRUE(ops.undo(scene, clearColor));
        EXPECT_FALSE(ops.canUndo());
        EXPECT_FALSE(ops.isDirty());
        EXPECT_NEAR(scene.lookup(a)->transform.position().y, 2.0f, 1e-5f);
        EXPECT_NEAR(scene.lookup(b)->transform.position().y, 4.0f, 1e-5f);

        // 单步 Redo 恢复贴地结果。
        ASSERT_TRUE(ops.redo(scene, clearColor));
        EXPECT_NEAR(scene.lookup(a)->transform.position().y, 0.0f, 1e-5f);
        EXPECT_NEAR(scene.lookup(b)->transform.position().y, 0.0f, 1e-5f);
    }
}  // namespace
