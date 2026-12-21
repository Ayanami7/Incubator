#include "runtime/ecs/view.h"
#include "runtime/ecs/registry.h"

#include <gtest/gtest.h>

#include <type_traits>
#include <utility>
#include <vector>

namespace
{
    using Incubator::ECS::Entity;
    using Incubator::ECS::Registry;

    struct Position
    {
        int x;
    };

    struct Velocity
    {
        int dx;
    };

    template<typename... Ts>
    concept Queryable = requires(Registry& registry) { registry.view<Ts...>(); };

    template<typename V, typename F>
    concept Accepts = requires(V view, F callback) { view.each(callback); };

    using ReadView = decltype(std::declval<const Registry&>().view<Position>());
    using WriteView = decltype(std::declval<Registry&>().view<Position>());
    using Write = void (*)(Entity, Position&);
    static_assert(Queryable<Position> && Queryable<Position, Velocity>);
    static_assert(!Queryable<> && !Queryable<Position, Velocity, Position>);
    static_assert(!Queryable<Position, const Velocity> && !Queryable<Velocity&> && !Queryable<bool>);
    static_assert(Accepts<WriteView, Write> && !Accepts<ReadView, Write>);
    static_assert(!Accepts<WriteView, void (*)(Position&)>);

    TEST(EcsView, MissingEmptyAndDisjointPoolsHaveNoMatches)
    {
        Registry registry;
        const auto a = registry.create();
        const auto b = registry.create();
        const auto count = [&] {
            int hits = 0;
            registry.view<Position, Velocity>().each([&](Entity, Position&, Velocity&) { ++hits; });
            return hits;
        };
        EXPECT_EQ(count(), 0);
        registry.emplace<Position>(a, 1);
        EXPECT_EQ(count(), 0);
        registry.emplace<Velocity>(b, 2);
        EXPECT_EQ(count(), 0);
        registry.remove<Velocity>(b);
        EXPECT_EQ(count(), 0);
        registry.emplace<Velocity>(a, 3);
        EXPECT_EQ(count(), 1);
        registry.clear();
        EXPECT_EQ(count(), 0);
    }

    TEST(EcsView, SingleComponentVisitsEachEntityByReference)
    {
        Registry registry;
        const auto a = registry.create();
        const auto b = registry.create();
        registry.create();
        registry.emplace<Position>(a, 10);
        registry.emplace<Position>(b, 20);
        registry.view<Position>().each([](Entity, Position& position) { ++position.x; });
        EXPECT_EQ(registry.get<Position>(a).x, 11);
        EXPECT_EQ(registry.get<Position>(b).x, 21);
        int hits = 0;
        std::as_const(registry).view<Position>().each([&](Entity entity, auto& position) {
            static_assert(std::is_same_v<decltype(position), const Position&>);
            EXPECT_EQ(&position, &registry.get<Position>(entity));
            ++hits;
        });
        EXPECT_EQ(hits, 2);
    }

    TEST(EcsView, IntersectsByHandleAndSuppliesArgumentsInQueryOrder)
    {
        Registry registry;
        const auto a = registry.create();
        const auto b = registry.create();
        const auto c = registry.create();
        const auto d = registry.create();
        registry.emplace<Position>(a, 10);
        registry.emplace<Position>(b, 20);
        registry.emplace<Position>(c, 30);
        registry.emplace<Velocity>(c, 3);
        registry.emplace<Velocity>(d, 4);
        registry.emplace<Velocity>(a, 1);
        registry.view<Position, Velocity>().each([](Entity, Position& p, Velocity& v) { p.x += v.dx; });
        EXPECT_EQ(registry.get<Position>(a).x, 11);
        EXPECT_EQ(registry.get<Position>(b).x, 20);
        EXPECT_EQ(registry.get<Position>(c).x, 33);

        int hits = 0;
        std::as_const(registry).view<Velocity, Position>().each([&](Entity entity, auto& v, auto& p) {
            static_assert(std::is_same_v<decltype(v), const Velocity&>);
            static_assert(std::is_same_v<decltype(p), const Position&>);
            EXPECT_EQ(&v, &registry.get<Velocity>(entity));
            EXPECT_EQ(&p, &registry.get<Position>(entity));
            ++hits;
        });
        EXPECT_EQ(hits, 2);
    }

    TEST(EcsView, SelectsSmallestPoolAndBreaksTiesByQueryOrder)
    {
        Registry registry;
        const auto a = registry.create();
        const auto b = registry.create();
        const auto c = registry.create();
        registry.emplace<Position>(a, 1);
        registry.emplace<Position>(b, 2);
        registry.emplace<Position>(c, 3);
        registry.emplace<Velocity>(b, 2);
        registry.emplace<Velocity>(a, 1);
        registry.emplace<int>(a, 1);
        registry.emplace<int>(b, 2);
        registry.emplace<int>(c, 3);

        // 通过不同池的插入顺序验证选池策略；业务代码不能依赖此顺序。
        std::vector<Entity> hits;
        const auto record = [&](Entity entity, auto&...) { hits.push_back(entity); };
        registry.view<Position, Velocity, int>().each(record);
        EXPECT_EQ(hits, (std::vector<Entity>{b, a}));
        registry.remove<int>(c);
        hits.clear();
        registry.view<Position, int, Velocity>().each(record);
        EXPECT_EQ(hits, (std::vector<Entity>{a, b}));
        hits.clear();
        registry.view<Position, Velocity, int>().each(record);
        EXPECT_EQ(hits, (std::vector<Entity>{b, a}));
    }

    TEST(EcsView, FreshQueryAfterSwapRemovalAndSlotReuseSeesOnlyLiveMatches)
    {
        Registry registry;
        const auto old = registry.create();
        const auto kept = registry.create();
        registry.emplace<Position>(old, 1);
        registry.emplace<Position>(kept, 2);
        registry.emplace<Velocity>(kept, 3);
        registry.emplace<Velocity>(old, 4);
        const auto update = [&] {
            registry.view<Position, Velocity>().each([&](Entity entity, Position& p, Velocity& v) {
                EXPECT_TRUE(registry.valid(entity));
                p.x += v.dx;
            });
        };
        update();
        ASSERT_TRUE(registry.destroy(old));
        const auto replacement = registry.create();
        ASSERT_EQ(replacement.index, old.index);
        ASSERT_NE(replacement.generation, old.generation);
        registry.emplace<Position>(replacement, 10);
        update();
        EXPECT_EQ(registry.get<Position>(replacement).x, 10);
        EXPECT_EQ(registry.get<Position>(kept).x, 8);
        registry.emplace<Velocity>(replacement, 11);
        registry.remove<Position>(kept);
        update();
        EXPECT_EQ(registry.get<Position>(replacement).x, 21);
    }
}  // namespace
