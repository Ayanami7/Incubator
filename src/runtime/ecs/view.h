#pragma once

#include <algorithm>
#include <concepts>
#include <functional>
#include <span>
#include <tuple>
#include <type_traits>

#include "runtime/ecs/detail/storage.h"

namespace Incubator::ECS
{
    namespace Detail
    {
        template<typename... Ts>
        inline constexpr bool UNIQUE_TYPES = true;

        template<typename T, typename... Rest>
        inline constexpr bool UNIQUE_TYPES<T, Rest...> = (!std::same_as<T, Rest> && ...) && UNIQUE_TYPES<Rest...>;

        /// @brief 查询至少包含一种组件，类型不重复且满足存储约束。
        template<typename... Ts>
        concept ViewComponents = sizeof...(Ts) > 0 && (Component<Ts> && ...) && UNIQUE_TYPES<Ts...>;
    }  // namespace Detail

    /// @brief 借用多个组件池的交集。Registry 的只读性决定回调能否修改组件。
    /// @note 实体或组件增删、清空、移动 Registry 后需重新查询。遍历顺序不作保证。
    template<bool ReadOnly, typename... Ts>
        requires Detail::ViewComponents<Ts...>
    class View
    {
        friend class Registry;

        template<typename T>
        using Access = std::conditional_t<ReadOnly, const T, T>;

        template<typename T>
        using Pool = Access<Detail::Storage<T>>;

    public:
        /// @brief 对每个匹配实体调用一次回调，依次传入实体值和查询顺序对应的组件引用。
        /// @note 可写查询允许修改组件值。遍历期间不得增删实体或组件、清空或移动 Registry。
        template<typename F>
            requires std::invocable<F&, Entity, Access<Ts>&...>
        void each(F&& callback) const
        {
            for (const Entity entity : candidates_)
            {
                const auto visit = [&](Access<Ts>*... values) {
                    if ((values && ...))
                        std::invoke(callback, Entity{entity}, *values...);
                };
                visit(std::get<Pool<Ts>*>(pools_)->tryGet(entity)...);
            }
        }

    private:
        explicit View(Pool<Ts>*... pools) noexcept : pools_(pools...)
        {
            if ((!pools || ...))
                return;

            // 大小相同时 std::min 保留查询中靠前的池。
            candidates_ = (std::min)({pools->entities()...}, [](auto a, auto b) { return a.size() < b.size(); });
        }

        std::tuple<Pool<Ts>*...> pools_;
        std::span<const Entity> candidates_;
    };
}  // namespace Incubator::ECS
