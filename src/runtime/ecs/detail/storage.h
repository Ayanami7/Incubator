#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

#include "runtime/ecs/detail/sparse_set.h"

namespace Incubator::ECS::Detail
{
    /// @brief 连续存储的组件须支持无异常移动与析构。布尔标志使用具名结构体。
    template<typename T>
    concept Component = std::is_object_v<T> && std::is_same_v<T, std::remove_cv_t<T>> && !std::is_same_v<T, bool> &&
                        std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T> &&
                        std::is_nothrow_destructible_v<T>;

    /// @brief Registry 销毁实体或清空时使用的跨类型清理接口。
    class StorageBase
    {
    public:
        virtual ~StorageBase() = default;
        virtual bool erase(Entity entity) noexcept = 0;
        virtual void clear() noexcept = 0;
    };

    /// @brief 单一组件类型的紧密存储。实体存活性由 Registry 判断，结构改变后需重新获取借用。
    template<Component T>
    class Storage final : public StorageBase
    {
    public:
        /// @brief 为存活实体原位构造组件，成功后返回组件引用。
        /// @throws std::logic_error 该槽位已有组件。
        template<typename... Args>
        T& emplace(Entity entity, Args&&... args)
        {
            if (indices_.occupied(entity.index))
                throw std::logic_error("ECS component slot already occupied");

            components_.emplace_back(std::forward<Args>(args)...);
            try
            {
                indices_.append(entity);
            }
            catch (...)
            {
                // 索引扩容失败时撤回刚构造的组件，保持两个紧密数组同序。
                components_.pop_back();
                throw;
            }
            return components_.back();
        }

        /// @brief 按完整句柄借用组件，缺失或代数不匹配时返回 nullptr。
        T* tryGet(Entity entity) noexcept
        {
            const auto pos = indices_.indexOf(entity);
            return pos == SparseSet::NONE ? nullptr : std::addressof(components_[pos]);
        }

        /// @brief 按完整句柄只读借用组件，缺失或代数不匹配时返回 nullptr。
        const T* tryGet(Entity entity) const noexcept
        {
            const auto pos = indices_.indexOf(entity);
            return pos == SparseSet::NONE ? nullptr : std::addressof(components_[pos]);
        }

        /// @brief 交换删除组件，未命中时返回 false。删除会改变紧密数组的顺序。
        bool erase(Entity entity) noexcept override
        {
            const auto pos = indices_.indexOf(entity);
            if (pos == SparseSet::NONE)
                return false;
            if (pos != components_.size() - 1)
                components_[pos] = std::move(components_.back());
            components_.pop_back();
            indices_.eraseAt(pos);
            return true;
        }

        /// @brief 释放所有组件及对应的实体映射。
        void clear() noexcept override
        {
            components_.clear();
            indices_.clear();
        }

        /// @brief 返回当前组件数量。
        size_t size() const noexcept
        {
            return components_.size();
        }

        /// @brief 借用与组件同序的只读紧密句柄序列。
        std::span<const Entity> entities() const noexcept
        {
            return indices_.entities();
        }

        /// @brief 只读借用紧密组件序列，不保证业务顺序。
        std::span<const T> components() const noexcept
        {
            return components_;
        }

    private:
        SparseSet indices_;
        std::vector<T> components_;
    };
}  // namespace Incubator::ECS::Detail
