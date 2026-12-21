#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "runtime/ecs/entity.h"

namespace Incubator::ECS::Detail
{
    /// @brief 管理实体槽位。空闲槽位在数组内串成链表，回收时无需分配内存。
    class EntityPool
    {
    public:
        /// @brief 优先复用空闲槽位，否则追加代数为 1 的新槽位。
        /// @throws std::length_error 可用索引耗尽。
        Entity create()
        {
            uint32_t index = freeHead_;
            if (index == NONE)
            {
                if (slots_.size() == NONE)
                    throw std::length_error("ECS entity index space exhausted");
                index = static_cast<uint32_t>(slots_.size());
                slots_.emplace_back();
            }
            else
            {
                freeHead_ = slots_[index].nextFree;
            }

            auto& slot = slots_[index];
            slot.alive = true;
            ++size_;
            return {index, slot.generation};
        }

        /// @brief 销毁存活实体。无效或过期句柄返回 false，不影响当前占用者。
        bool destroy(Entity entity) noexcept
        {
            if (!valid(entity))
                return false;
            release(entity.index);
            return true;
        }

        /// @brief 检查槽位是否存活且代数匹配。调用方负责区分句柄所属的池。
        bool valid(Entity entity) const noexcept
        {
            if (entity.index >= slots_.size())
                return false;
            const auto& slot = slots_[entity.index];
            return slot.alive && slot.generation == entity.generation;
        }

        /// @brief 返回当前存活的实体数。
        size_t size() const noexcept
        {
            return size_;
        }

        /// @brief 回收所有存活槽位，保留代数及已有空闲链，防止旧句柄重新生效。
        void clear() noexcept
        {
            for (uint32_t index = 0; index < slots_.size(); ++index)
            {
                if (slots_[index].alive)
                    release(index);
            }
        }

    private:
        static constexpr uint32_t NONE = UINT32_MAX;

        struct Slot
        {
            uint32_t generation = 1;
            uint32_t nextFree = NONE;
            bool alive = false;
        };

        void release(uint32_t index) noexcept
        {
            auto& slot = slots_[index];
            slot.alive = false;
            --size_;
            // 代数耗尽的槽位永久退出空闲链，避免回绕后与历史句柄相同。
            if (slot.generation == UINT32_MAX)
                return;
            ++slot.generation;
            slot.nextFree = freeHead_;
            freeHead_ = index;
        }

        std::vector<Slot> slots_;
        uint32_t freeHead_ = NONE;
        size_t size_ = 0;
    };
}  // namespace Incubator::ECS::Detail
