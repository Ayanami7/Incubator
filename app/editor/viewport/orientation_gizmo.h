#pragma once

#include <array>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <optional>
#include <string_view>

#include "app/common/viewport_input.h"

namespace Incubator::Editor
{
    /// @brief 视口 3D 方向轴罗盘的 6 个世界主轴方向。
    enum class OrientationAxis
    {
        PosX,
        NegX,
        PosY,
        NegY,
        PosZ,
        NegZ
    };

    /// @brief 单个方向轴球在屏幕空间的投影结果（用于绘制与命中测试）。
    struct OrientationAxisNode
    {
        OrientationAxis axis = OrientationAxis::PosX;
        bool positive = true;
        glm::vec2 screenPos{0.0f};
        float viewDepth = 0.0f;  ///< 视图空间 Z 值；越大离相机越近。
        float radius = 7.0f;
    };

    /// @brief 完整 3D 方向轴罗盘的屏幕布局与深度排序结果（从远到近）。
    struct OrientationGizmoLayout
    {
        glm::vec2 center{0.0f};
        float radius = 36.0f;
        std::array<OrientationAxisNode, 6> nodes{};
    };

    /// @brief 正交轴视角对应的轨道相机偏航/俯仰角（弧度）。
    struct OrbitAngles
    {
        float yaw = 0.0f;
        float pitch = 0.0f;
    };

    /// @brief 返回轴枚举对应的单位世界方向向量。
    glm::vec3 orientationAxisDirection(OrientationAxis axis) noexcept;

    /// @brief 返回轴枚举对应的短标签（正轴 `X/Y/Z`，负轴 `-X/-Y/-Z`）。
    std::string_view orientationAxisLabel(OrientationAxis axis) noexcept;

    /// @brief 返回点击指定方向轴时对应的目标轨道角（俯仰钳制在 `±89°` 防万向锁）。
    OrbitAngles orbitAnglesForAxis(OrientationAxis axis) noexcept;

    /// @brief 计算方向轴罗盘在视口右上角的中心坐标；若性能悬浮卡片开启则自动避让。
    glm::vec2 computeOrientationGizmoCenter(const App::ViewportRegion& region, float radius, float padding,
                                            const std::optional<glm::vec2>& statsOverlaySize = std::nullopt) noexcept;

    /// @brief 根据相机旋转与罗盘屏幕圆心投影全部 6 个方向轴并按视图空间深度从远到近排序。
    OrientationGizmoLayout buildOrientationGizmoLayout(const glm::quat& cameraRotation, glm::vec2 center,
                                                       float radius = 36.0f, float dpiScale = 1.0f) noexcept;

    /// @brief 命中测试：按从近到远顺序返回命中的方向轴球。
    std::optional<OrientationAxis> hitTestOrientationGizmo(const OrientationGizmoLayout& layout,
                                                           glm::vec2 cursorScreenPos,
                                                           float padding = 2.0f) noexcept;

    /// @brief 判断光标是否位于方向轴罗盘圆域内（用于优先拦截左键输入）。
    bool isInsideOrientationGizmo(const OrientationGizmoLayout& layout, glm::vec2 cursorScreenPos,
                                  float padding = 6.0f) noexcept;
}  // namespace Incubator::Editor
