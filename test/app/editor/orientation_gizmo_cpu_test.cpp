#include "app/editor/viewport/orientation_gizmo.h"

#include <gtest/gtest.h>

#include <cmath>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

namespace
{
    using namespace Incubator::Editor;

    TEST(OrientationGizmoCpuTest, ProjectionDepthSortingAndHitPriority)
    {
        // 默认单位四元数相机看向 -Z，因此 +Z 朝向相机（viewDepth = +1），-Z 背向相机（viewDepth = -1）。
        const auto layout = buildOrientationGizmoLayout(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), {500.0f, 100.0f}, 36.0f,
                                                        1.0f);
        EXPECT_EQ(layout.nodes.front().axis, OrientationAxis::NegZ);
        EXPECT_EQ(layout.nodes.back().axis, OrientationAxis::PosZ);

        // 严格按 viewDepth 升序排列。
        for (size_t i = 1; i < layout.nodes.size(); ++i)
            EXPECT_LE(layout.nodes[i - 1].viewDepth, layout.nodes[i].viewDepth);

        // +Z 与 -Z 均投影在圆心附近，命中测试应从近到远优先命中 +Z。
        const auto hit = hitTestOrientationGizmo(layout, layout.center);
        ASSERT_TRUE(hit.has_value());
        EXPECT_EQ(*hit, OrientationAxis::PosZ);

        // +X 轴球应在圆心右侧，+Y 轴球应在圆心上方（屏幕 Y 向下）。
        for (const auto& node : layout.nodes)
        {
            if (node.axis == OrientationAxis::PosX)
                EXPECT_GT(node.screenPos.x, layout.center.x + 15.0f);
            if (node.axis == OrientationAxis::PosY)
                EXPECT_LT(node.screenPos.y, layout.center.y - 15.0f);
        }

        // 圆域外不应命中。
        EXPECT_FALSE(hitTestOrientationGizmo(layout, layout.center + glm::vec2(80.0f, 80.0f)).has_value());
        EXPECT_FALSE(isInsideOrientationGizmo(layout, layout.center + glm::vec2(80.0f, 80.0f)));
        EXPECT_TRUE(isInsideOrientationGizmo(layout, layout.center));
    }

    TEST(OrientationGizmoCpuTest, OrbitAnglesMatchExpectedCameraDirectionsWithoutGimbalLock)
    {
        constexpr std::array<OrientationAxis, 6> kAxes{
            OrientationAxis::PosX, OrientationAxis::NegX, OrientationAxis::PosY,
            OrientationAxis::NegY, OrientationAxis::PosZ, OrientationAxis::NegZ,
        };
        for (const auto axis : kAxes)
        {
            const auto angles = orbitAnglesForAxis(axis);
            EXPECT_TRUE(std::isfinite(angles.yaw));
            EXPECT_TRUE(std::isfinite(angles.pitch));
            EXPECT_LT(std::abs(angles.pitch), glm::half_pi<float>());

            // 根据 OrbitCamera 定义计算相机所在方向向量：rotation * (0, 0, 1)。
            const glm::quat rot =
                glm::angleAxis(angles.yaw, glm::vec3(0, 1, 0)) * glm::angleAxis(angles.pitch, glm::vec3(1, 0, 0));
            const glm::vec3 camDir = rot * glm::vec3(0.0f, 0.0f, 1.0f);
            const glm::vec3 expected = orientationAxisDirection(axis);
            EXPECT_GT(glm::dot(camDir, expected), 0.999f);
        }
    }

    TEST(OrientationGizmoCpuTest, StatsOverlayAvoidancePlacesCompassBelowOrLeft)
    {
        const Incubator::App::ViewportRegion tallRegion{{0.0, 0.0}, {1280.0, 720.0}, true, true};
        const glm::vec2 overlaySize(240.0f, 220.0f);

        // 视口足够高时避让到性能悬浮卡片下方。
        const glm::vec2 below = computeOrientationGizmoCenter(tallRegion, 36.0f, 12.0f, overlaySize);
        EXPECT_GT(below.y - 36.0f, 12.0f + overlaySize.y);
        EXPECT_NEAR(below.x, 1280.0f - 12.0f - 36.0f, 1e-3f);

        // 视口很矮时自动左移至性能悬浮卡片左侧。
        const Incubator::App::ViewportRegion shortRegion{{0.0, 0.0}, {1280.0, 260.0}, true, true};
        const glm::vec2 left = computeOrientationGizmoCenter(shortRegion, 36.0f, 12.0f, overlaySize);
        EXPECT_LT(left.x + 36.0f, 1280.0f - 12.0f - overlaySize.x);
    }
}  // namespace
