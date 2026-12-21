#pragma once

#include <functional>
#include <glm/vec3.hpp>
#include <optional>
#include <span>
#include <vector>

#include "runtime/core/math/aabb.h"
#include "runtime/scene/entity.h"
#include "runtime/scene/transform.h"

namespace Incubator::Scene
{
    class Scene;
}

namespace Incubator::Editor
{
    /// @brief 对齐与分布操作作用的坐标轴。
    enum class AlignAxis
    {
        X,
        Y,
        Z
    };

    /// @brief 对齐操作匹配的世界包围盒参考点。
    enum class AlignMode
    {
        Min,
        Center,
        Max
    };

    /// @brief 对齐基准锚点来源。
    enum class AlignReference
    {
        Primary,          ///< 以主选中实体为准（若其不在有效顶层集合内则退回选区整体边界）。
        SelectionBounds   ///< 以全部有效顶层选中实体的联合世界包围盒为准。
    };

    /// @brief 纯 CPU 对齐求解产出的单实体局部变换更新项。
    struct TransformUpdate
    {
        Scene::EntityId id;
        Scene::Transform transform;
    };

    /// @brief 过滤选中集合中已被选中祖先覆盖的子节点，仅保留顶层有效实体。
    std::vector<Scene::EntityId> filterTopLevelSelectedEntities(const Scene::Scene& scene,
                                                                std::span<const Scene::EntityId> selected);

    /// @brief 可选的实体局部包围盒提供器；为空时读取 `entity.model->bounds()`。
    using LocalBoundsResolver = std::function<std::optional<Math::Aabb>(const Scene::EntityView&)>;

    /// @brief 计算选中顶层实体沿 Y 轴一键贴合参考地面（默认 `y = 0`）的局部变换更新。
    /// @note 仅返回世界位移超过容差的实体；无有效变更时返回空列表。
    std::vector<TransformUpdate> computeSnapToGround(const Scene::Scene& scene,
                                                     std::span<const Scene::EntityId> selected,
                                                     float groundY = 0.0f,
                                                     const LocalBoundsResolver& boundsResolver = {});

    /// @brief 计算多选顶层实体（至少 2 个）沿指定世界轴执行 Min/Center/Max 对齐的局部变换更新。
    std::vector<TransformUpdate> computeAlignEntities(const Scene::Scene& scene,
                                                      std::span<const Scene::EntityId> selected,
                                                      Scene::EntityId primary,
                                                      AlignAxis axis,
                                                      AlignMode mode,
                                                      AlignReference reference = AlignReference::Primary,
                                                      const LocalBoundsResolver& boundsResolver = {});

    /// @brief 计算多选顶层实体（至少 3 个）沿指定世界轴按包围盒中心均匀分布的局部变换更新。
    std::vector<TransformUpdate> computeDistributeEntities(const Scene::Scene& scene,
                                                           std::span<const Scene::EntityId> selected,
                                                           AlignAxis axis,
                                                           const LocalBoundsResolver& boundsResolver = {});
}  // namespace Incubator::Editor
