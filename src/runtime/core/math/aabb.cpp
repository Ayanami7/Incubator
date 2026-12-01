#include "runtime/core/math/aabb.h"

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec4.hpp>
#include <limits>

namespace Incubator
{
    namespace Math
    {
        std::optional<double> intersectSegment(const LineSegment& segment, const Aabb& box) noexcept
        {
            double enter = 0.0, exit = 1.0;
            for (int axis = 0; axis < 3; ++axis)
            {
                const double a = segment.start[axis], b = segment.end[axis];
                const double lo = box.min[axis], hi = box.max[axis];
                if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(lo) || !std::isfinite(hi) || lo > hi)
                    return std::nullopt;
                const double direction = b - a;
                if (direction == 0.0)
                {
                    if (a < lo || a > hi)
                        return std::nullopt;
                    continue;
                }
                const double t1 = (lo - a) / direction, t2 = (hi - a) / direction;
                enter = std::max(enter, std::min(t1, t2));
                exit = std::min(exit, std::max(t1, t2));
                if (enter > exit)
                    return std::nullopt;
            }
            return enter;
        }

        std::optional<double> intersectSegmentTriangle(const LineSegment& segment, const glm::vec3& a,
                                                       const glm::vec3& b, const glm::vec3& c) noexcept
        {
            return intersectSegmentTriangle(glm::dvec3(segment.start), glm::dvec3(segment.end), a, b, c);
        }

        std::optional<double> intersectSegmentTriangle(const glm::dvec3& start, const glm::dvec3& end,
                                                       const glm::vec3& a, const glm::vec3& b,
                                                       const glm::vec3& c) noexcept
        {
            const glm::dvec3 edge1 = glm::dvec3(b) - glm::dvec3(a);
            const glm::dvec3 edge2 = glm::dvec3(c) - glm::dvec3(a);
            const glm::dvec3 direction = end - start;
            const glm::dvec3 normal = glm::cross(edge1, edge2);
            const double determinant = -glm::dot(direction, normal);
            if (!std::isfinite(determinant) || determinant == 0.0)
                return std::nullopt;

            const glm::dvec3 offset = start - glm::dvec3(a);
            const glm::dvec3 q = glm::cross(offset, edge1);
            const double u = glm::dot(offset, glm::cross(direction, edge2)) / determinant;
            const double v = glm::dot(direction, q) / determinant;
            // 为三角形闭边界保留双精度重心坐标的舍入余量。
            constexpr double EDGE_TOLERANCE = 8.0 * std::numeric_limits<double>::epsilon();
            if (!(u >= -EDGE_TOLERANCE && v >= -EDGE_TOLERANCE && u + v <= 1.0 + EDGE_TOLERANCE))
                return std::nullopt;

            const double parameter = glm::dot(offset, normal) / determinant;
            if (!(parameter >= 0.0 && parameter <= 1.0))
                return std::nullopt;
            return parameter;
        }

        void Aabb::include(const glm::vec3& point) noexcept
        {
            min = glm::min(min, point);
            max = glm::max(max, point);
        }

        void Aabb::merge(const Aabb& other) noexcept
        {
            include(other.min);
            include(other.max);
        }

        bool Aabb::contains(const glm::vec3& point) const noexcept
        {
            return point.x >= min.x && point.x <= max.x && point.y >= min.y && point.y <= max.y && point.z >= min.z &&
                   point.z <= max.z;
        }

        std::optional<Aabb> Aabb::transformed(const glm::mat4& matrix) const noexcept
        {
            if (matrix[0][3] != 0.0f || matrix[1][3] != 0.0f || matrix[2][3] != 0.0f || matrix[3][3] != 1.0f)
            {
                return std::nullopt;
            }

            std::optional<Aabb> result;
            for (int corner = 0; corner < 8; ++corner)
            {
                const glm::vec3 point((corner & 1) ? max.x : min.x, (corner & 2) ? max.y : min.y,
                                      (corner & 4) ? max.z : min.z);
                const glm::vec3 moved(matrix * glm::vec4(point, 1.0f));
                if (!std::isfinite(moved.x) || !std::isfinite(moved.y) || !std::isfinite(moved.z))
                {
                    return std::nullopt;
                }
                if (result)
                {
                    result->include(moved);
                }
                else
                {
                    result = Aabb{moved, moved};
                }
            }
            return result;
        }
    }  // namespace Math
}  // namespace Incubator
