#include "runtime/ecs/registry.h"

#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace
{
    using Incubator::ECS::Entity;
    using Incubator::ECS::Registry;

    static_assert(!std::is_copy_constructible_v<Registry> && !std::is_copy_assignable_v<Registry>);
    static_assert(std::is_move_constructible_v<Registry> && std::is_move_assignable_v<Registry>);
    static_assert(std::is_same_v<decltype(std::declval<Registry&>().get<int>({})), int&>);
    static_assert(std::is_same_v<decltype(std::declval<const Registry&>().get<int>({})), const int&>);
    static_assert(std::is_same_v<decltype(std::declval<Registry&>().tryGet<int>({})), int*>);
    static_assert(std::is_same_v<decltype(std::declval<const Registry&>().tryGet<int>({})), const int*>);

    void expectMissingInt(Registry& registry, Entity entity)
    {
        const auto& readOnly = registry;
        EXPECT_FALSE(readOnly.has<int>(entity));
        EXPECT_EQ(registry.tryGet<int>(entity), nullptr);
        EXPECT_EQ(readOnly.tryGet<int>(entity), nullptr);
        EXPECT_THROW(registry.get<int>(entity), std::out_of_range);
        EXPECT_THROW(readOnly.get<int>(entity), std::out_of_range);
        EXPECT_FALSE(registry.remove<int>(entity));
    }

    TEST(EcsRegistry, MissingAndInvalidEntitiesDoNotAcquireComponents)
    {
        Registry registry;
        const auto live = registry.create();
        for (const auto invalid : {Entity{}, Entity{99, 1}, Entity{live.index, live.generation + 1}})
        {
            expectMissingInt(registry, invalid);
            EXPECT_THROW(registry.emplace<int>(invalid, 1), std::out_of_range);
            EXPECT_FALSE(registry.destroy(invalid));
        }
        expectMissingInt(registry, live);
        EXPECT_EQ(registry.size(), 1u);
        EXPECT_EQ(registry.emplace<int>(live, 42), 42);
        expectMissingInt(registry, registry.create());
        EXPECT_EQ(registry.size(), 2u);
        EXPECT_EQ(registry.get<int>(live), 42);
    }

    TEST(EcsRegistry, ReadOnlyComponentsFollowRemovalAndClear)
    {
        Registry registry;
        const auto& read = registry;
        static_assert(std::is_same_v<decltype(registry.components<int>()), std::span<const int>>);
        EXPECT_TRUE(read.components<int>().empty());
        const auto first = registry.create();
        const auto second = registry.create();
        registry.emplace<int>(first, 12);
        registry.emplace<int>(second, 34);
        EXPECT_EQ(read.components<int>().size(), 2u);
        ASSERT_TRUE(registry.destroy(first));
        ASSERT_EQ(read.components<int>().size(), 1u);
        EXPECT_EQ(&read.components<int>().front(), &read.get<int>(second));
        registry.clear();
        EXPECT_TRUE(read.components<int>().empty());
    }

    TEST(EcsRegistry, ComponentsAreIndependentByTypeAndEntity)
    {
        Registry registry;
        const auto a = registry.create();
        const auto b = registry.create();
        registry.emplace<int>(a, 10);
        registry.emplace<int>(b, 20);
        registry.emplace<std::string>(a, "player");
        const auto& readOnly = registry;
        EXPECT_TRUE(readOnly.has<int>(a));
        EXPECT_FALSE(readOnly.has<std::string>(b));
        registry.get<int>(a) += 1;
        EXPECT_EQ(readOnly.get<int>(a), 11);
        EXPECT_EQ(readOnly.tryGet<int>(a), &registry.get<int>(a));
        EXPECT_TRUE(registry.remove<int>(a));
        expectMissingInt(registry, a);
        EXPECT_TRUE(registry.valid(a));
        EXPECT_EQ(registry.get<std::string>(a), "player");
        EXPECT_EQ(registry.get<int>(b), 20);
        EXPECT_EQ(registry.emplace<int>(a, 30), 30);
        EXPECT_EQ(registry.size(), 2u);
    }

    TEST(EcsRegistry, DuplicateAndFailedConstructionPreserveExistingValues)
    {
        struct Value
        {
            explicit Value(int value) : value(value)
            {
                if (value < 0)
                    throw std::runtime_error("component construction failed");
            }
            int value;
        };

        Registry registry;
        const auto a = registry.create();
        const auto b = registry.create();
        EXPECT_THROW(registry.emplace<Value>(a, -1), std::runtime_error);
        EXPECT_FALSE(registry.has<Value>(a));
        EXPECT_EQ(registry.emplace<Value>(a, 1).value, 1);
        // 重复添加应在构造之前拒绝，不能触发 Value 的构造异常。
        EXPECT_THROW(registry.emplace<Value>(a, -1), std::logic_error);
        EXPECT_THROW(registry.emplace<Value>(b, -1), std::runtime_error);
        EXPECT_EQ(registry.get<Value>(a).value, 1);
        EXPECT_EQ(registry.tryGet<Value>(b), nullptr);
        EXPECT_EQ(registry.emplace<Value>(b, 2).value, 2);
    }

    TEST(EcsRegistry, DestroyReleasesAllComponentsBeforeSlotReuse)
    {
        Registry registry;
        const auto old = registry.create();
        using Owner = std::shared_ptr<int>;
        std::weak_ptr<int> resource = registry.emplace<Owner>(old, std::make_shared<int>(1));
        registry.emplace<int>(old, 9);
        ASSERT_TRUE(registry.destroy(old));
        EXPECT_TRUE(resource.expired());
        EXPECT_FALSE(registry.valid(old));
        EXPECT_EQ(registry.size(), 0u);

        const auto next = registry.create();
        ASSERT_EQ(next.index, old.index);
        ASSERT_NE(next.generation, old.generation);
        EXPECT_FALSE(registry.has<Owner>(next));
        expectMissingInt(registry, next);
        registry.emplace<int>(next, 17);
        expectMissingInt(registry, old);
        EXPECT_THROW(registry.emplace<int>(old, 33), std::out_of_range);
        EXPECT_FALSE(registry.destroy(old));
        EXPECT_EQ(registry.get<int>(next), 17);
        EXPECT_EQ(registry.size(), 1u);
    }

    TEST(EcsRegistry, RemoveClearAndDestructionReleaseOwnedResources)
    {
        using Owner = std::shared_ptr<int>;
        std::weak_ptr<int> remaining;
        {
            Registry registry;
            const auto a = registry.create();
            const auto b = registry.create();
            std::weak_ptr<int> first = registry.emplace<Owner>(a, std::make_shared<int>(1));
            std::weak_ptr<int> second = registry.emplace<Owner>(b, std::make_shared<int>(2));
            registry.emplace<int>(b, 3);
            EXPECT_TRUE(registry.remove<Owner>(a));
            EXPECT_TRUE(first.expired());
            EXPECT_FALSE(second.expired());
            registry.clear();
            EXPECT_TRUE(second.expired());
            EXPECT_EQ(registry.size(), 0u);
            EXPECT_FALSE(registry.valid(a));
            EXPECT_FALSE(registry.valid(b));
            expectMissingInt(registry, b);
            const auto c = registry.create();
            EXPECT_NE(c, a);
            EXPECT_NE(c, b);
            remaining = registry.emplace<Owner>(c, std::make_shared<int>(4));
            EXPECT_FALSE(remaining.expired());
        }
        EXPECT_TRUE(remaining.expired());
    }

    TEST(EcsRegistry, LifecycleCallbacksCannotInvalidateTheCurrentMutation)
    {
        struct Hook
        {
            Hook(Registry& owner, Entity id) : registry(&owner), entity(id)
            {
                EXPECT_FALSE(owner.destroy(id));
                EXPECT_THROW(owner.emplace<int>(id, 7), std::logic_error);
                owner.clear();
            }
            ~Hook() noexcept
            {
                EXPECT_FALSE(registry->remove<int>(entity));
                EXPECT_FALSE(registry->destroy(entity));
            }
            Registry* registry;
            Entity entity;
        };
        Registry registry;
        const auto id = registry.create();
        registry.emplace<Hook>(id, registry, id);
        ASSERT_TRUE(registry.valid(id));
        EXPECT_TRUE(registry.has<Hook>(id));
        EXPECT_FALSE(registry.has<int>(id));
        registry.emplace<int>(id, 42);
        ASSERT_TRUE(registry.remove<Hook>(id));
        EXPECT_EQ(registry.get<int>(id), 42);
        ASSERT_TRUE(registry.destroy(id));
        const auto reused = registry.create();
        EXPECT_EQ(reused.index, id.index);
        registry.emplace<Hook>(reused, registry, reused);
        EXPECT_FALSE(registry.has<Hook>(id));
        EXPECT_TRUE(registry.destroy(reused));
    }

    TEST(EcsRegistry, NestedConstructionFailureReleasesMutationGuard)
    {
        struct Nested
        {
            explicit Nested(Registry& registry) { registry.create(); }
        };
        Registry registry;
        const auto id = registry.create();
        EXPECT_THROW(registry.emplace<Nested>(id, registry), std::logic_error);
        EXPECT_EQ(registry.size(), 1u);
        EXPECT_FALSE(registry.has<Nested>(id));
        EXPECT_EQ(registry.emplace<int>(id, 42), 42);
    }

    TEST(EcsRegistry, MoveTransfersLiveEntitiesAndFreeSlotsTogether)
    {
        Registry source;
        const auto live = source.create();
        const auto freed = source.create();
        source.emplace<std::unique_ptr<int>>(live, std::make_unique<int>(42));
        ASSERT_TRUE(source.destroy(freed));
        Registry moved(std::move(source));
        EXPECT_EQ(source.size(), 0u);
        EXPECT_TRUE(source.valid(source.create()));
        EXPECT_EQ(moved.size(), 1u);
        EXPECT_TRUE(moved.valid(live));
        EXPECT_FALSE(moved.valid(freed));

        Registry target;
        std::weak_ptr<int> previous = target.emplace<std::shared_ptr<int>>(target.create(), std::make_shared<int>(1));
        target = std::move(moved);
        EXPECT_TRUE(previous.expired());
        EXPECT_EQ(moved.size(), 0u);
        EXPECT_TRUE(moved.valid(moved.create()));
        EXPECT_EQ(*target.get<std::unique_ptr<int>>(live), 42);
        const auto reused = target.create();
        EXPECT_EQ(reused.index, freed.index);
        EXPECT_NE(reused.generation, freed.generation);
        EXPECT_EQ(target.size(), 2u);
    }
}  // namespace
