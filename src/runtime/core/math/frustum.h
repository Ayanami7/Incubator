#pragma once

#include <array>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include "runtime/core/math/aabb.h"

namespace Incubator::Math
{
    /// @brief 由零到一深度范围的裁剪矩阵（通常为 projection * view）生成的六平面视锥体。
    /// @note 平面法线均朝向视锥内部；当矩阵包含非有限值或平面退化时，保守地保留所有候选对象。
    class Frustum
    {
    public:
        explicit Frustum(const glm::mat4& viewProjection) noexcept;

        /// @brief 判断包围盒是否可能与视锥体相交。
        /// @param bounds 待检查的包围盒。
        /// @return 可能相交时返回 true；接触平面、边界非有限或视锥不可用时也会保留。
        bool intersects(const Aabb& bounds) const noexcept;

    private:
        std::array<glm::dvec4, 6> planes_{};
        bool usable_ = false;
    };
}  // namespace Incubator::Math
