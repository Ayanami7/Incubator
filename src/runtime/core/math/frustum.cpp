#include "runtime/core/math/frustum.h"

#include <cmath>

namespace Incubator::Math
{
    namespace
    {
        // 平面法线均为单位向量，因此容差使用世界空间单位。
        constexpr double BOUNDARY_TOLERANCE = 0.00001;
    }  // namespace

    Frustum::Frustum(const glm::mat4& viewProjection) noexcept
    {
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                if (!std::isfinite(viewProjection[column][row]))
                    return;

        const glm::dvec4 x(viewProjection[0][0], viewProjection[1][0], viewProjection[2][0], viewProjection[3][0]);
        const glm::dvec4 y(viewProjection[0][1], viewProjection[1][1], viewProjection[2][1], viewProjection[3][1]);
        const glm::dvec4 z(viewProjection[0][2], viewProjection[1][2], viewProjection[2][2], viewProjection[3][2]);
        const glm::dvec4 w(viewProjection[0][3], viewProjection[1][3], viewProjection[2][3], viewProjection[3][3]);
        // Vulkan 零到一深度范围：-w <= x,y <= w；0 <= z <= w，因此近平面为 z 而非 w + z。
        planes_ = {w + x, w - x, w + y, w - y, z, w - z};
        for (auto& plane : planes_)
        {
            const double length = std::hypot(plane.x, plane.y, plane.z);
            if (!std::isfinite(length) || length == 0.0 || !std::isfinite(plane.w))
                return;
            plane /= length;
        }
        usable_ = true;
    }

    bool Frustum::intersects(const Aabb& bounds) const noexcept
    {
        if (!usable_)
            return true;
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(bounds.min[axis]) || !std::isfinite(bounds.max[axis]))
                return true;

        for (const auto& plane : planes_)
        {
            // 沿内法线方向最远的角点具有最大的有符号距离；若该角点仍位于平面外，则整个包围盒不可见。
            const glm::dvec3 positive(plane.x >= 0 ? bounds.max.x : bounds.min.x,
                                      plane.y >= 0 ? bounds.max.y : bounds.min.y,
                                      plane.z >= 0 ? bounds.max.z : bounds.min.z);
            const double distance = plane.x * positive.x + plane.y * positive.y + plane.z * positive.z + plane.w;
            if (distance < -BOUNDARY_TOLERANCE)
                return false;
        }
        return true;
    }
}  // namespace Incubator::Math
