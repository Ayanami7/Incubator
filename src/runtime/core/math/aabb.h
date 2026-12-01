#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <optional>

namespace Incubator
{
    namespace Math
    {
        /// @brief 同一坐标空间内的线段，起点和终点分别对应参数 0 和 1。
        struct LineSegment
        {
            glm::vec3 start;
            glm::vec3 end;
        };
        /// @brief 由有限且有序的最小、最大端点表示的包围盒。
        /// @note 端点相等时仍有效；空集合应使用 optional<Aabb> 表示。
        struct Aabb
        {
            glm::vec3 min;
            glm::vec3 max;

            void include(const glm::vec3& point) noexcept;
            void merge(const Aabb& other) noexcept;
            bool contains(const glm::vec3& point) const noexcept;

            /// @brief 使用矩阵变换包围盒。
            /// @param matrix 用于变换包围盒的矩阵。
            /// @return 变换后的包围盒；无法计算时返回 std::nullopt。
            /// @note 不执行透视除法。无法取得边界时必须保留原有绘制路径。
            std::optional<Aabb> transformed(const glm::mat4& matrix) const noexcept;
        };

        /// @brief 求线段进入盒子的最小参数；边界及退化盒参与，起点在盒内时返回 0。
        /// @return [0, 1] 的入盒参数，未命中或输入非有限时为空。
        std::optional<double> intersectSegment(const LineSegment& segment, const Aabb& box) noexcept;

        /// @brief 使用双精度求线段与三角形的双面交点，包含线段端点及三角形边界。
        /// @return [0, 1] 的命中参数；平行、退化、输入非有限或未命中时为空。
        std::optional<double> intersectSegmentTriangle(const LineSegment& segment, const glm::vec3& a,
                                                       const glm::vec3& b, const glm::vec3& c) noexcept;
        /// @brief 求交语义相同，保留逆变换得到的双精度线段端点。
        std::optional<double> intersectSegmentTriangle(const glm::dvec3& start, const glm::dvec3& end,
                                                       const glm::vec3& a, const glm::vec3& b,
                                                       const glm::vec3& c) noexcept;
    }  // namespace Math
}  // namespace Incubator
