#include "app/editor/viewport/orientation_gizmo.h"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>

namespace Incubator::Editor
{
    namespace
    {
        constexpr float kClampedTopPitch = -glm::radians(89.0f);
        constexpr float kClampedBottomPitch = glm::radians(89.0f);

        float safeScale(float dpiScale) noexcept
        {
            return (std::isfinite(dpiScale) && dpiScale > 0.0f) ? dpiScale : 1.0f;
        }
    }  // namespace

    glm::vec3 orientationAxisDirection(OrientationAxis axis) noexcept
    {
        switch (axis)
        {
            case OrientationAxis::PosX: return {1.0f, 0.0f, 0.0f};
            case OrientationAxis::NegX: return {-1.0f, 0.0f, 0.0f};
            case OrientationAxis::PosY: return {0.0f, 1.0f, 0.0f};
            case OrientationAxis::NegY: return {0.0f, -1.0f, 0.0f};
            case OrientationAxis::PosZ: return {0.0f, 0.0f, 1.0f};
            case OrientationAxis::NegZ: return {0.0f, 0.0f, -1.0f};
        }
        return {1.0f, 0.0f, 0.0f};
    }

    std::string_view orientationAxisLabel(OrientationAxis axis) noexcept
    {
        switch (axis)
        {
            case OrientationAxis::PosX: return "X";
            case OrientationAxis::NegX: return "-X";
            case OrientationAxis::PosY: return "Y";
            case OrientationAxis::NegY: return "-Y";
            case OrientationAxis::PosZ: return "Z";
            case OrientationAxis::NegZ: return "-Z";
        }
        return "X";
    }

    OrbitAngles orbitAnglesForAxis(OrientationAxis axis) noexcept
    {
        // OrbitCamera 定义：rotation = angleAxis(yaw, +Y) * angleAxis(pitch, +X)，相机位于 target + rotation * (0,0,distance)。
        switch (axis)
        {
            case OrientationAxis::PosX: return {glm::half_pi<float>(), 0.0f};
            case OrientationAxis::NegX: return {-glm::half_pi<float>(), 0.0f};
            case OrientationAxis::PosY: return {0.0f, kClampedTopPitch};
            case OrientationAxis::NegY: return {0.0f, kClampedBottomPitch};
            case OrientationAxis::PosZ: return {0.0f, 0.0f};
            case OrientationAxis::NegZ: return {glm::pi<float>(), 0.0f};
        }
        return {0.0f, 0.0f};
    }

    glm::vec2 computeOrientationGizmoCenter(const App::ViewportRegion& region, float radius, float padding,
                                            const std::optional<glm::vec2>& statsOverlaySize) noexcept
    {
        const float minX = static_cast<float>(region.origin.x);
        const float minY = static_cast<float>(region.origin.y);
        const float maxX = minX + static_cast<float>(region.size.x);
        const float maxY = minY + static_cast<float>(region.size.y);

        float cx = maxX - padding - radius;
        float cy = minY + padding + radius;

        if (statsOverlaySize && statsOverlaySize->x > 1.0f && statsOverlaySize->y > 1.0f)
        {
            const float belowY = minY + padding + statsOverlaySize->y + padding + radius;
            if (belowY + radius + padding <= maxY)
            {
                // 视口高度充足时放在性能悬浮卡片正下方右对齐。
                cy = belowY;
            }
            else
            {
                // 视口高度较矮时左移至性能悬浮卡片左侧，避免重叠或裁切。
                cx = maxX - padding - statsOverlaySize->x - padding - radius;
                cy = minY + padding + radius;
            }
        }

        if (maxX - minX >= 2.0f * (radius + padding))
            cx = std::clamp(cx, minX + padding + radius, maxX - padding - radius);
        if (maxY - minY >= 2.0f * (radius + padding))
            cy = std::clamp(cy, minY + padding + radius, maxY - padding - radius);
        return {cx, cy};
    }

    OrientationGizmoLayout buildOrientationGizmoLayout(const glm::quat& cameraRotation, glm::vec2 center,
                                                       float radius, float dpiScale) noexcept
    {
        const float scale = safeScale(dpiScale);
        OrientationGizmoLayout layout;
        layout.center = center;
        layout.radius = radius;

        const float posNodeRadius = 8.5f * scale;
        const float negNodeRadius = 6.0f * scale;
        const float armLength = std::max(8.0f * scale, radius - posNodeRadius - 1.5f * scale);
        const glm::quat invRot = glm::conjugate(glm::normalize(cameraRotation));

        constexpr std::array<OrientationAxis, 6> kAxes{
            OrientationAxis::PosX, OrientationAxis::NegX, OrientationAxis::PosY,
            OrientationAxis::NegY, OrientationAxis::PosZ, OrientationAxis::NegZ,
        };

        for (size_t i = 0; i < kAxes.size(); ++i)
        {
            const OrientationAxis axis = kAxes[i];
            const bool positive = (i % 2u) == 0u;
            const glm::vec3 viewDir = invRot * orientationAxisDirection(axis);
            layout.nodes[i] = OrientationAxisNode{
                axis,
                positive,
                center + glm::vec2(viewDir.x, -viewDir.y) * armLength,
                viewDir.z,
                positive ? posNodeRadius : negNodeRadius,
            };
        }

        // 按视图空间 Z 升序排列：远处（较小 Z）先绘制，近处（较大 Z）覆盖并优先命中。
        std::sort(layout.nodes.begin(), layout.nodes.end(),
                  [](const OrientationAxisNode& a, const OrientationAxisNode& b) {
                      if (a.viewDepth != b.viewDepth)
                          return a.viewDepth < b.viewDepth;
                      return static_cast<int>(a.positive) < static_cast<int>(b.positive);
                  });
        return layout;
    }

    std::optional<OrientationAxis> hitTestOrientationGizmo(const OrientationGizmoLayout& layout,
                                                           glm::vec2 cursorScreenPos,
                                                           float padding) noexcept
    {
        // 从近到远逆序检测。
        for (size_t i = layout.nodes.size(); i > 0; --i)
        {
            const auto& node = layout.nodes[i - 1];
            const float hitRadius = node.radius + std::max(0.0f, padding);
            if (glm::length(cursorScreenPos - node.screenPos) <= hitRadius)
                return node.axis;
        }
        return std::nullopt;
    }

    bool isInsideOrientationGizmo(const OrientationGizmoLayout& layout, glm::vec2 cursorScreenPos,
                                  float padding) noexcept
    {
        return glm::length(cursorScreenPos - layout.center) <= (layout.radius + std::max(0.0f, padding));
    }
}  // namespace Incubator::Editor
