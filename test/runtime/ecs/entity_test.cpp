#include "runtime/ecs/detail/entity_pool.h"

#include <gtest/gtest.h>

#include <vector>

namespace
{
    using Incubator::ECS::Entity;
    using Incubator::ECS::Detail::EntityPool;

    TEST(EcsEntityPool, RejectsDefaultOutOfRangeAndWrongGeneration)
    {
        EntityPool pool;
        EXPECT_EQ(pool.size(), 0u);
        EXPECT_FALSE(pool.valid({}));
        EXPECT_FALSE(pool.destroy({0, 1}));

        const auto first = pool.create();
        EXPECT_EQ(first, (Entity{0, 1}));
        for (Entity invalid : {Entity{}, Entity{1, 1}, Entity{UINT32_MAX, 1}, Entity{0, 2}})
        {
            EXPECT_NE(first, invalid);
            EXPECT_FALSE(pool.valid(invalid));
            EXPECT_FALSE(pool.destroy(invalid));
        }
        EXPECT_TRUE(pool.valid(first));
        EXPECT_EQ(pool.size(), 1u);
    }

    TEST(EcsEntityPool, ReusesMiddleSlotOnceAndRejectsStaleHandle)
    {
        EntityPool pool;
        const auto first = pool.create();
        const auto middle = pool.create();
        const auto last = pool.create();
        ASSERT_TRUE(pool.destroy(middle));
        EXPECT_FALSE(pool.destroy(middle));
        EXPECT_EQ(pool.size(), 2u);

        const Entity next{middle.index, middle.generation + 1};
        EXPECT_FALSE(pool.valid(next));
        EXPECT_FALSE(pool.destroy(next));
        EXPECT_EQ(pool.create(), next);
        EXPECT_FALSE(pool.valid(middle));
        EXPECT_FALSE(pool.destroy(middle));
        EXPECT_EQ(pool.create(), (Entity{3, 1}));
        EXPECT_TRUE(pool.valid(first));
        EXPECT_TRUE(pool.valid(next));
        EXPECT_TRUE(pool.valid(last));
        EXPECT_EQ(pool.size(), 4u);
    }

    TEST(EcsEntityPool, ClearPreservesFreeSlotsAndInvalidatesEveryLiveHandle)
    {
        EntityPool pool;
        const auto first = pool.create();
        const auto second = pool.create();
        ASSERT_TRUE(pool.destroy(first));
        const auto reused = pool.create();
        ASSERT_TRUE(pool.destroy(second));

        pool.clear();
        pool.clear();
        EXPECT_EQ(pool.size(), 0u);
        EXPECT_FALSE(pool.valid(reused));
        const auto a = pool.create();
        const auto b = pool.create();
        EXPECT_NE(a.index, b.index);
        EXPECT_TRUE(pool.valid({first.index, reused.generation + 1}));
        EXPECT_TRUE(pool.valid({second.index, second.generation + 1}));
        EXPECT_FALSE(pool.valid(first));
        EXPECT_FALSE(pool.valid(second));
        EXPECT_FALSE(pool.valid(reused));
        EXPECT_EQ(pool.create(), (Entity{2, 1}));
        EXPECT_EQ(pool.size(), 3u);
    }

    TEST(EcsEntityPool, GrowthPreservesLiveHandles)
    {
        EntityPool pool;
        std::vector<Entity> entities;
        for (uint32_t i = 0; i < 4096; ++i)
        {
            entities.push_back(pool.create());
            ASSERT_EQ(entities.back(), (Entity{i, 1}));
        }
        EXPECT_EQ(pool.size(), entities.size());
        for (auto entity : entities)
            ASSERT_TRUE(pool.valid(entity));
    }

    TEST(EcsEntityPool, PoolsHaveIndependentLifetimes)
    {
        EntityPool a;
        EntityPool b;
        const auto first = a.create();
        const auto second = b.create();
        EXPECT_EQ(first, second);
        a.clear();
        EXPECT_FALSE(a.valid(first));
        EXPECT_TRUE(b.valid(second));
        const auto replacement = a.create();
        EXPECT_TRUE(b.destroy(second));
        EXPECT_TRUE(a.valid(replacement));
        EXPECT_EQ(a.size(), 1u);
        EXPECT_EQ(b.size(), 0u);
    }
}  // namespace
