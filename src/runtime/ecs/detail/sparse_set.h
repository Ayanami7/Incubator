#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "runtime/ecs/entity.h"

namespace Incubator::ECS::Detail
{
    /// @brief 将实体槽位映射到紧密数组。每个槽位最多容纳一代实体。
    class SparseSet
    {
    public:
        static constexpr uint32_t NONE = UINT32_MAX;

        /// @brief 判断槽位是否已被任意代数的实体占用。
        bool occupied(uint32_t index) const noexcept
        {
            return index < sparse_.size() && sparse_[index] != NONE;
        }

        /// @brief 返回完整句柄对应的紧密下标，未命中时返回 NONE。
        uint32_t indexOf(Entity entity) const noexcept
        {
            if (!occupied(entity.index))
                return NONE;
            const auto pos = sparse_[entity.index];
            return dense_[pos] == entity ? pos : NONE;
        }

        /// @brief 追加到已确认空闲的槽位。扩容成功后才写入反向索引。
        void append(Entity entity)
        {
            if (entity.index >= sparse_.size())
                sparse_.resize(static_cast<size_t>(entity.index) + 1, NONE);
            dense_.push_back(entity);
            sparse_[entity.index] = static_cast<uint32_t>(dense_.size() - 1);
        }

        /// @brief 移除有效紧密下标对应的实体，以末项填补空位。
        void eraseAt(uint32_t pos) noexcept
        {
            sparse_[dense_[pos].index] = NONE;
            if (pos != dense_.size() - 1)
            {
                dense_[pos] = dense_.back();
                sparse_[dense_[pos].index] = pos;
            }
            dense_.pop_back();
        }

        /// @brief 清空所有映射，保留数组容量。
        void clear() noexcept
        {
            dense_.clear();
            sparse_.clear();
        }

        /// @brief 借用紧密句柄序列，结构修改后需重新获取。
        std::span<const Entity> entities() const noexcept
        {
            return dense_;
        }

    private:
        std::vector<uint32_t> sparse_;
        std::vector<Entity> dense_;
    };
}  // namespace Incubator::ECS::Detail
