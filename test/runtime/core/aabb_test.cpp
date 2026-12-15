#include "runtime/core/math/aabb.h"

#include <gtest/gtest.h>

#include <array>
#include <glm/ext/matrix_transform.hpp>
#include <limits>

namespace
{
    using Incubator::Math::Aabb;
    using Incubator::Math::intersectSegmentTriangle;

    TEST(AabbTest, SegmentIntersectionHandlesClippingParallelAndDegenerateBounds)
    {
        using Incubator::Math::intersectSegment;
        const Aabb box{{-1, -1, -1}, {1, 1, 1}};
        EXPECT_DOUBLE_EQ(*intersectSegment({{0, 0, 3}, {0, 0, -3}}, box), 1.0 / 3.0);
        EXPECT_DOUBLE_EQ(*intersectSegment({{0, 0, 0}, {3, 0, 0}}, box), 0.0);
        EXPECT_DOUBLE_EQ(*intersectSegment({{1, 1, 2}, {1, 1, 1}}, box), 1.0);
        EXPECT_FALSE(intersectSegment({{2, 0, 3}, {2, 0, -3}}, box));
        EXPECT_FALSE(intersectSegment({{0, 0, 4}, {0, 0, 2}}, box));
        EXPECT_FALSE(intersectSegment({{0, 0, -2}, {0, 0, -4}}, box));
        const Aabb point{{0, 0, 0}, {0, 0, 0}};
        EXPECT_DOUBLE_EQ(*intersectSegment({{0, 0, 1}, {0, 0, -1}}, point), 0.5);
        EXPECT_FALSE(intersectSegment({{0.1f, 0, 1}, {0.1f, 0, -1}}, point));
        EXPECT_FALSE(intersectSegment({{0, 0, 0}, {std::numeric_limits<float>::infinity(), 0, 0}}, box));
    }

    TEST(AabbTest, TriangleIntersectionIncludesBothFacesEdgesVerticesAndSegmentEndpoints)
    {
        const glm::vec3 a{0, 0, 0}, b{2, 0, 0}, c{0, 2, 0};
        for (const glm::vec3 point : {glm::vec3(0.5f, 0.5f, 0), glm::vec3(1, 1, 0), a, b, c})
        {
            const glm::vec3 above = point + glm::vec3(0, 0, 1);
            const glm::vec3 below = point - glm::vec3(0, 0, 3);
            EXPECT_EQ(intersectSegmentTriangle({above, below}, a, b, c), 0.25);
            EXPECT_EQ(intersectSegmentTriangle({below, above}, a, b, c), 0.75);
            EXPECT_EQ(intersectSegmentTriangle({point, below}, a, b, c), 0.0);
            EXPECT_EQ(intersectSegmentTriangle({above, point}, a, b, c), 1.0);
        }

        const float tiny = 1e-20f;
        EXPECT_EQ(intersectSegmentTriangle({{0, 0, tiny}, {0, 0, -tiny}}, a, {tiny, 0, 0}, {0, tiny, 0}), 0.5);
    }

    TEST(AabbTest, TriangleIntersectionRejectsMissesParallelDegenerateAndNonFiniteInput)
    {
        const glm::vec3 a{0, 0, 0}, b{2, 0, 0}, c{0, 2, 0};
        const Incubator::Math::LineSegment through{{0.5f, 0.5f, 1}, {0.5f, 0.5f, -1}};
        EXPECT_FALSE(intersectSegmentTriangle({{0.5f, 0.5f, 2}, {0.5f, 0.5f, 1}}, a, b, c));
        EXPECT_FALSE(intersectSegmentTriangle({{0.5f, 0.5f, -1}, {0.5f, 0.5f, -2}}, a, b, c));
        EXPECT_FALSE(intersectSegmentTriangle({{1.5f, 1.5f, 1}, {1.5f, 1.5f, -1}}, a, b, c));
        EXPECT_FALSE(intersectSegmentTriangle({{-1, 0.5f, 0}, {1, 0.5f, 0}}, a, b, c));
        EXPECT_FALSE(intersectSegmentTriangle({{-1, 0.5f, 1}, {1, 0.5f, 1}}, a, b, c));
        EXPECT_FALSE(intersectSegmentTriangle({a, a}, a, b, c));
        EXPECT_FALSE(intersectSegmentTriangle(through, a, b, {1, 0, 0}));
        EXPECT_FALSE(intersectSegmentTriangle(through, a, b, a));

        const float infinity = std::numeric_limits<float>::infinity();
        const float nan = std::numeric_limits<float>::quiet_NaN();
        EXPECT_FALSE(intersectSegmentTriangle({{infinity, 0, 1}, through.end}, a, b, c));
        EXPECT_FALSE(intersectSegmentTriangle({through.start, {0, nan, -1}}, a, b, c));
        EXPECT_FALSE(intersectSegmentTriangle(through, a, {0, infinity, 0}, c));
        EXPECT_FALSE(intersectSegmentTriangle(through, a, b, {0, 0, nan}));
    }

    void expectBounds(const Aabb& actual, const glm::vec3& min, const glm::vec3& max)
    {
        for (int axis = 0; axis < 3; ++axis)
        {
            EXPECT_FLOAT_EQ(actual.min[axis], min[axis]);
            EXPECT_FLOAT_EQ(actual.max[axis], max[axis]);
        }
    }

    TEST(AabbTest, IncludesPointsMergesBoundsAndContainsBoundary)
    {
        Aabb bounds{{1.0f, 2.0f, 3.0f}, {1.0f, 2.0f, 3.0f}};
        EXPECT_TRUE(bounds.contains({1.0f, 2.0f, 3.0f}));
        EXPECT_FALSE(bounds.contains({0.0f, 2.0f, 3.0f}));
        bounds.include({-2.0f, 4.0f, 1.0f});
        expectBounds(bounds, {-2.0f, 2.0f, 1.0f}, {1.0f, 4.0f, 3.0f});
        bounds.merge({{-1.0f, -3.0f, 2.0f}, {5.0f, 3.0f, 7.0f}});
        expectBounds(bounds, {-2.0f, -3.0f, 1.0f}, {5.0f, 4.0f, 7.0f});
        EXPECT_TRUE(bounds.contains(bounds.min));
        EXPECT_TRUE(bounds.contains(bounds.max));
        for (const glm::vec3 outside : {glm::vec3(-3, 0, 2), glm::vec3(0, 5, 2), glm::vec3(0, 0, 8)})
        {
            EXPECT_FALSE(bounds.contains(outside));
        }
    }

    TEST(AabbTest, AffineTransformsMatchFixedBoundsAndCoverAllEightCorners)
    {
        const Aabb bounds{{-1.0f, -2.0f, -3.0f}, {2.0f, 4.0f, 5.0f}};
        glm::mat4 rotation(1.0f);
        rotation[0] = {0.0f, 1.0f, 0.0f, 0.0f};
        rotation[1] = {-1.0f, 0.0f, 0.0f, 0.0f};
        glm::mat4 shear(1.0f);
        shear[1][0] = -2.0f;
        shear[0][2] = 3.0f;
        struct Example
        {
            glm::mat4 matrix;
            Aabb expected;
        };
        const std::array<Example, 5> examples{{
            {glm::translate(glm::mat4(1.0f), {3.0f, -1.0f, 2.0f}), {{2, -3, -1}, {5, 3, 7}}},
            {rotation, {{-4, -1, -3}, {2, 2, 5}}},
            {glm::scale(glm::mat4(1.0f), {2.0f, 3.0f, 4.0f}), {{-2, -6, -12}, {4, 12, 20}}},
            {glm::scale(glm::mat4(1.0f), {-2.0f, 0.0f, 3.0f}), {{-4, 0, -9}, {2, 0, 15}}},
            {shear, {{-9, -2, -6}, {6, 4, 11}}},
        }};
        for (size_t i = 0; i < examples.size(); ++i)
        {
            SCOPED_TRACE(i);
            const auto& example = examples[i];
            const auto moved = bounds.transformed(example.matrix);
            ASSERT_TRUE(moved);
            expectBounds(*moved, example.expected.min, example.expected.max);
            for (int corner = 0; corner < 8; ++corner)
            {
                const glm::vec3 point((corner & 1) ? 2 : -1, (corner & 2) ? 4 : -2, (corner & 4) ? 5 : -3);
                EXPECT_TRUE(moved->contains(glm::vec3(example.matrix * glm::vec4(point, 1.0f))));
            }
        }
    }

    TEST(AabbTest, ZeroScaleProducesValidPointInsteadOfEmptyBounds)
    {
        const Aabb bounds{{-1, -2, -3}, {2, 4, 5}};
        const auto matrix =
            glm::translate(glm::mat4(1.0f), {3.0f, 4.0f, 5.0f}) * glm::scale(glm::mat4(1.0f), glm::vec3(0.0f));
        const auto moved = bounds.transformed(matrix);
        ASSERT_TRUE(moved);
        expectBounds(*moved, {3, 4, 5}, {3, 4, 5});
        EXPECT_TRUE(moved->contains({3, 4, 5}));
    }

    TEST(AabbTest, NonAffineOrNonFiniteDerivedBoundsAreUnavailable)
    {
        const Aabb bounds{{-1, -2, -3}, {2, 4, 5}};
        glm::mat4 matrix(1.0f);
        matrix[0][3] = 0.5f;
        EXPECT_FALSE(bounds.transformed(matrix));
        matrix = glm::mat4(1.0f);
        matrix[3][3] = 2.0f;
        EXPECT_FALSE(bounds.transformed(matrix));
        matrix = glm::mat4(1.0f);
        matrix[3][0] = std::numeric_limits<float>::quiet_NaN();
        EXPECT_FALSE(bounds.transformed(matrix));
        matrix = glm::scale(glm::mat4(1.0f), glm::vec3(std::numeric_limits<float>::max()));
        EXPECT_FALSE(bounds.transformed(matrix));
    }
}  // namespace
