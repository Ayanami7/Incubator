#include "runtime/ecs/detail/storage.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace
{
    using Incubator::ECS::Entity;
    using Incubator::ECS::Detail::Component;
    using Incubator::ECS::Detail::Storage;

    struct ThrowingMove
    {
        ThrowingMove(ThrowingMove&&) noexcept(false);
        ThrowingMove& operator=(ThrowingMove&&) noexcept;
    };

    static_assert(!Component<bool> && !Component<const int> && !Component<int&> && !Component<ThrowingMove>);
    static_assert(std::is_same_v<decltype(std::declval<const Storage<int>&>().tryGet({})), const int*>);
    static_assert(std::is_same_v<decltype(std::declval<Storage<int>&>().entities()), std::span<const Entity>>);

    TEST(EcsStorage, MatchesFullHandleAndRejectsOccupiedSlots)
    {
        Storage<int> pool;
        const Entity old{4096, 1};
        const Entity next{4096, 2};
        EXPECT_EQ(pool.tryGet(old), nullptr);
        auto& value = pool.emplace(old, 17);
        EXPECT_EQ(&value, pool.tryGet(old));
        EXPECT_EQ(pool.tryGet({4095, 1}), nullptr);
        EXPECT_EQ(pool.tryGet(next), nullptr);
        EXPECT_FALSE(pool.erase(next));
        EXPECT_THROW(pool.emplace(old, 99), std::logic_error);
        EXPECT_THROW(pool.emplace(next, 99), std::logic_error);
        ASSERT_EQ(pool.size(), 1u);
        ASSERT_NE(std::as_const(pool).tryGet(old), nullptr);
        EXPECT_EQ(*std::as_const(pool).tryGet(old), 17);

        ASSERT_TRUE(pool.erase(old));
        EXPECT_FALSE(pool.erase(old));
        pool.emplace(next, 23);
        EXPECT_EQ(pool.tryGet(old), nullptr);
        EXPECT_FALSE(pool.erase(old));
        ASSERT_NE(pool.tryGet(next), nullptr);
        EXPECT_EQ(*pool.tryGet(next), 23);
    }

    TEST(EcsStorage, ErasesFirstMiddleAndLastWithoutLosingReverseIndices)
    {
        Storage<int> pool;
        const Entity a{8, 1}, b{0, 2}, c{19, 3}, d{5, 4};
        pool.emplace(a, 1);
        pool.emplace(b, 2);
        pool.emplace(c, 3);
        pool.emplace(d, 4);
        ASSERT_TRUE(pool.erase(a));
        ASSERT_EQ(pool.entities().size(), 3u);
        EXPECT_EQ(pool.entities()[0], d);
        ASSERT_TRUE(pool.erase(b));
        ASSERT_EQ(pool.entities().size(), 2u);
        EXPECT_EQ(pool.entities()[1], c);
        ASSERT_TRUE(pool.erase(c));
        ASSERT_EQ(pool.entities().size(), 1u);
        EXPECT_EQ(pool.entities()[0], d);
        ASSERT_NE(pool.tryGet(d), nullptr);
        EXPECT_EQ(*pool.tryGet(d), 4);
        EXPECT_TRUE(pool.erase(d));
        EXPECT_TRUE(pool.entities().empty());
    }

    TEST(EcsStorage, RepeatedSwapsPreserveEverySurvivorAfterGrowth)
    {
        Storage<uint32_t> pool;
        constexpr uint32_t COUNT = 256;
        for (uint32_t i = 0; i < COUNT; ++i)
            pool.emplace({i * 7, i + 1}, i);

        for (uint32_t i = 0; i < COUNT; i += 2)
        {
            const Entity removed{i * 7, i + 1};
            ASSERT_TRUE(pool.erase(removed));
            EXPECT_EQ(pool.tryGet(removed), nullptr);
            ASSERT_EQ(pool.size(), COUNT - i / 2 - 1);
            ASSERT_EQ(pool.entities().size(), pool.size());
            for (uint32_t expected = 0; expected < COUNT; ++expected)
            {
                const auto* value = pool.tryGet({expected * 7, expected + 1});
                if (expected <= i && expected % 2 == 0)
                {
                    EXPECT_EQ(value, nullptr);
                    continue;
                }
                ASSERT_NE(value, nullptr);
                EXPECT_EQ(*value, expected);
            }
        }
    }

    struct Resource
    {
        explicit Resource(int& releases) : releases(releases) {}
        ~Resource() { ++releases; }
        int& releases;
    };

    TEST(EcsStorage, MoveOnlyResourcesAreReleasedExactlyOnce)
    {
        int releases = 0;
        {
            Storage<std::unique_ptr<Resource>> pool;
            const Entity a{3, 1}, b{17, 2};
            pool.emplace(a, std::make_unique<Resource>(releases));
            const auto* retained = pool.emplace(b, std::make_unique<Resource>(releases)).get();
            EXPECT_EQ(releases, 0);
            ASSERT_TRUE(pool.erase(a));
            EXPECT_EQ(releases, 1);
            ASSERT_NE(pool.tryGet(b), nullptr);
            EXPECT_EQ(pool.tryGet(b)->get(), retained);
            pool.clear();
            EXPECT_EQ(releases, 2);
            EXPECT_EQ(pool.tryGet(b), nullptr);
            EXPECT_TRUE(pool.entities().empty());
            pool.emplace(b, std::make_unique<Resource>(releases));
            EXPECT_EQ(pool.size(), 1u);
        }
        EXPECT_EQ(releases, 3);
    }

    struct alignas(64) AlignedValue
    {
        explicit AlignedValue(int value) : value(value)
        {
            if (value < 0)
                throw std::runtime_error("component construction failed");
        }
        int value;
    };

    TEST(EcsStorage, FailedConstructionLeavesNoEntryAndAllowsRetry)
    {
        Storage<AlignedValue> pool;
        const Entity a{7, 1}, b{33, 8};
        pool.emplace(a, 10);
        EXPECT_THROW(pool.emplace(b, -1), std::runtime_error);
        EXPECT_EQ(pool.size(), 1u);
        ASSERT_EQ(pool.entities().size(), 1u);
        EXPECT_EQ(pool.entities().front(), a);
        EXPECT_EQ(pool.tryGet(b), nullptr);
        ASSERT_NE(pool.tryGet(a), nullptr);
        EXPECT_EQ(pool.tryGet(a)->value, 10);

        pool.emplace(b, 20);
        ASSERT_EQ(pool.size(), 2u);
        for (auto entity : {a, b})
        {
            const auto* component = pool.tryGet(entity);
            ASSERT_NE(component, nullptr);
            EXPECT_EQ(reinterpret_cast<uintptr_t>(component) % alignof(AlignedValue), 0u);
            EXPECT_EQ(component->value, entity == a ? 10 : 20);
        }
    }
}  // namespace
