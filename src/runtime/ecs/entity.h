#pragma once

#include <cstdint>

namespace Incubator::ECS
{
    /// @brief 仅在所属实体池内有效的句柄。不同池可以发放相同的数值。
    struct Entity
    {
        uint32_t index = 0;       ///< 从零开始的槽位索引。
        uint32_t generation = 0;  ///< 槽位代数，零表示无效句柄。

        bool operator==(const Entity&) const = default;
    };
}  // namespace Incubator::ECS
