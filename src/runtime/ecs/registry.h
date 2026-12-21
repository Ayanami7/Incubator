#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <stdexcept>
#include <typeindex>
#include <unordered_map>
#include <utility>

#include "runtime/ecs/detail/entity_pool.h"
#include "runtime/ecs/detail/storage.h"
#include "runtime/ecs/view.h"

namespace Incubator::ECS
{
    /// @brief 单线程实体与组件集合，每种组件类型拥有一个独立的紧密存储池。
    /// @note 句柄仅在所属 Registry 中解释。结构修改后需重新获取组件指针或引用。
    /// 组件构造、移动、析构期间禁止对所属 Registry 再次修改结构。
    class Registry
    {
    public:
        Registry() = default;
        ~Registry()
        {
            mutating_ = true;
        }
        Registry(const Registry&) = delete;
        Registry& operator=(const Registry&) = delete;

        /// @brief 将实体及其组件一起移交，源 Registry 恢复为空。
        Registry(Registry&& other)
        {
            Mutation guard(other);
            swap(other);
        }

        /// @brief 释放原有组件并接管源 Registry 的实体与存储。
        Registry& operator=(Registry&& other) noexcept
        {
            if (this != &other && !mutating_ && !other.mutating_)
            {
                Mutation guard(other);
                clear();
                swap(other);
            }
            return *this;
        }

        /// @brief 创建尚未挂载任何组件的实体。
        Entity create()
        {
            Mutation guard(*this);
            return entities_.create();
        }

        /// @brief 移除所有关联组件后回收槽位。无效或过期句柄返回 false。
        bool destroy(Entity entity) noexcept
        {
            if (mutating_ || !valid(entity))
                return false;
            Mutation guard(*this);
            for (auto& [type, pool] : storages_)
                pool->erase(entity);
            return entities_.destroy(entity);
        }

        /// @brief 检查实体是否仍然存活。
        bool valid(Entity entity) const noexcept
        {
            return entities_.valid(entity);
        }

        /// @brief 返回存活实体数，包含没有组件的实体。
        size_t size() const noexcept
        {
            return entities_.size();
        }

        /// @brief 清空组件并使已发放的实体句柄失效，保留存储池供后续复用。
        void clear() noexcept
        {
            if (mutating_)
                return;
            Mutation guard(*this);
            for (auto& [type, pool] : storages_)
                pool->clear();
            entities_.clear();
        }

        /// @brief 在实体上构造组件，首次使用该类型时创建存储池。
        /// @throws std::out_of_range 实体无效。
        /// @throws std::logic_error 实体已有同类型组件，或组件生命周期回调尝试嵌套修改。
        template<Detail::Component T, typename... Args>
        T& emplace(Entity entity, Args&&... args)
        {
            Mutation guard(*this);
            if (!valid(entity))
                throw std::out_of_range("Invalid ECS entity");

            auto* pool = findStorage<T>();
            if (!pool)
            {
                auto storage = std::make_unique<Detail::Storage<T>>();
                pool = storage.get();
                storages_.emplace(typeid(T), std::move(storage));
            }
            return pool->emplace(entity, std::forward<Args>(args)...);
        }

        /// @brief 借用已有组件。
        /// @throws std::out_of_range 实体无效或组件缺失。
        template<Detail::Component T>
        T& get(Entity entity)
        {
            if (auto* value = tryGet<T>(entity))
                return *value;
            throw std::out_of_range("ECS component not found");
        }

        /// @brief 只读借用已有组件。
        /// @throws std::out_of_range 实体无效或组件缺失。
        template<Detail::Component T>
        const T& get(Entity entity) const
        {
            if (const auto* value = tryGet<T>(entity))
                return *value;
            throw std::out_of_range("ECS component not found");
        }

        /// @brief 借用组件，实体无效或组件缺失时返回 nullptr。
        template<Detail::Component T>
        T* tryGet(Entity entity) noexcept
        {
            auto* pool = findStorage<T>();
            return pool ? pool->tryGet(entity) : nullptr;
        }

        /// @brief 只读借用组件，实体无效或组件缺失时返回 nullptr。
        template<Detail::Component T>
        const T* tryGet(Entity entity) const noexcept
        {
            const auto* pool = findStorage<T>();
            return pool ? pool->tryGet(entity) : nullptr;
        }

        /// @brief 判断实体是否持有指定类型的组件。
        template<Detail::Component T>
        bool has(Entity entity) const noexcept
        {
            return tryGet<T>(entity) != nullptr;
        }

        /// @brief 移除单个组件，实体无效或组件缺失时返回 false。
        template<Detail::Component T>
        bool remove(Entity entity) noexcept
        {
            if (mutating_)
                return false;
            Mutation guard(*this);
            auto* pool = findStorage<T>();
            return pool && pool->erase(entity);
        }

        /// @brief 只读遍历单种组件，缺少组件池时返回空序列。结构修改后须重新获取。
        template<Detail::Component T>
        std::span<const T> components() const noexcept
        {
            const auto* pool = findStorage<T>();
            return pool ? pool->components() : std::span<const T>{};
        }

        /// @brief 借用同时持有全部指定组件的实体及其可写组件，缺少任一池时结果为空。
        /// @note 结构修改后须重新查询，遍历期间只允许改写组件值。
        template<typename... Ts>
            requires Detail::ViewComponents<Ts...>
        View<false, Ts...> view() noexcept
        {
            return View<false, Ts...>(findStorage<Ts>()...);
        }

        /// @brief 只读借用指定组件的交集，结构修改后须重新查询。
        template<typename... Ts>
            requires Detail::ViewComponents<Ts...>
        View<true, Ts...> view() const noexcept
        {
            return View<true, Ts...>(findStorage<Ts>()...);
        }

    private:
        // 组件构造可能抛出异常，离开当前修改作用域时必须恢复可写状态。
        struct Mutation
        {
            explicit Mutation(Registry& owner) : registry(owner)
            {
                if (registry.mutating_)
                    throw std::logic_error("Nested ECS registry mutation");
                registry.mutating_ = true;
            }
            ~Mutation() { registry.mutating_ = false; }
            Registry& registry;
        };

        bool mutating_ = false;
        void swap(Registry& other) noexcept
        {
            std::swap(entities_, other.entities_);
            storages_.swap(other.storages_);
        }

        // 只有存活实体能挂载组件，销毁时先擦除组件。池内完整句柄匹配即可排除过期访问。
        template<Detail::Component T>
        Detail::Storage<T>* findStorage() const noexcept
        {
            const auto it = storages_.find(typeid(T));
            return it == storages_.end() ? nullptr : static_cast<Detail::Storage<T>*>(it->second.get());
        }

        Detail::EntityPool entities_;
        std::unordered_map<std::type_index, std::unique_ptr<Detail::StorageBase>> storages_;
    };
}  // namespace Incubator::ECS
