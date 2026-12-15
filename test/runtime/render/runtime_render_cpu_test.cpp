#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "runtime/render/vulkan/vulkan_command_list.h"

namespace
{
    using namespace Incubator::Render::Vulkan;

    const VulkanPipeline* fakePipeline(uintptr_t id)
    {
        return reinterpret_cast<const VulkanPipeline*>(id);
    }

    VkBuffer fakeBuffer(uintptr_t id)
    {
        return reinterpret_cast<VkBuffer>(id);
    }

    VkDescriptorSet fakeDescriptorSet(uintptr_t id)
    {
        return reinterpret_cast<VkDescriptorSet>(id);
    }

    VulkanDrawItem makeSceneItem(uintptr_t pipelineId, VkFrontFace frontFace, uintptr_t materialId, uintptr_t vbId,
                                 uintptr_t ibId, uint32_t indexCount, bool alphaBlend, uint32_t tag,
                                 uint32_t instanceOffset = 0)
    {
        VulkanDrawItem item{};
        item.pipeline = fakePipeline(pipelineId);
        item.frontFace = frontFace;
        item.materialSet = fakeDescriptorSet(materialId);
        item.vertexBuffer = fakeBuffer(vbId);
        item.indexBuffer = fakeBuffer(ibId);
        item.indexCount = indexCount;
        item.alphaBlend = alphaBlend;
        item.object.tangentParams.y = static_cast<float>(tag);
        item.instanceOffset = instanceOffset;
        return item;
    }

    VulkanShadowDrawItem makeShadowItem(bool doubleSided, VkFrontFace frontFace, uintptr_t materialId, uintptr_t vbId,
                                        uintptr_t ibId, uint32_t indexCount, float tag, uint32_t instanceOffset = 0)
    {
        VulkanShadowDrawItem item{};
        item.doubleSided = doubleSided;
        item.frontFace = frontFace;
        item.materialSet = fakeDescriptorSet(materialId);
        item.vertexBuffer = fakeBuffer(vbId);
        item.indexBuffer = fakeBuffer(ibId);
        item.indexCount = indexCount;
        item.model[3][0] = tag;
        item.instanceOffset = instanceOffset;
        return item;
    }

    template <class T>
    void assignLinearOffsets(std::vector<T>& draws)
    {
        for (uint32_t i = 0; i < static_cast<uint32_t>(draws.size()); ++i)
            draws[i].instanceOffset = i;
    }

    TEST(RenderDrawBatchingCpuTest, EmptyAndSingleItemBatches)
    {
        std::vector<VulkanDrawItem> emptyScene;
        sortSceneDraws(emptyScene);
        EXPECT_TRUE(buildSceneDrawBatches(emptyScene).empty());

        std::vector<VulkanShadowDrawItem> emptyShadow;
        sortShadowDraws(emptyShadow);
        EXPECT_TRUE(buildShadowDrawBatches(emptyShadow).empty());

        std::vector<VulkanDrawItem> singleScene{
            makeSceneItem(0x100, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0x200, 0x300, 0x400, 36u, false, 1u, 7u)};
        sortSceneDraws(singleScene);
        const auto singleBatches = buildSceneDrawBatches(singleScene);
        ASSERT_EQ(singleBatches.size(), 1u);
        EXPECT_EQ(singleBatches[0].drawStart, 0u);
        EXPECT_EQ(singleBatches[0].drawCount, 1u);
        EXPECT_EQ(singleBatches[0].firstInstance, 7u);
    }

    TEST(RenderDrawBatchingCpuTest, SceneSortingGroupsMatchingOpaqueItemsAndBreaksOnEveryStateChange)
    {
        constexpr uintptr_t P1 = 0x100;
        constexpr uintptr_t P2 = 0x110;
        constexpr uintptr_t M1 = 0x200;
        constexpr uintptr_t M2 = 0x210;
        constexpr uintptr_t VB1 = 0x300;
        constexpr uintptr_t VB2 = 0x310;
        constexpr uintptr_t IB1 = 0x400;
        constexpr uintptr_t IB2 = 0x410;

        // 交错提交同状态项与不同管线/朝向/材质/网格项，验证排序归并效果。
        std::vector<VulkanDrawItem> draws{
            makeSceneItem(P2, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB1, IB1, 36u, false, 1u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M2, VB1, IB1, 36u, false, 2u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB1, IB1, 36u, false, 3u),
            makeSceneItem(P1, VK_FRONT_FACE_CLOCKWISE, M1, VB1, IB1, 36u, false, 4u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB2, IB1, 36u, false, 5u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB1, IB2, 36u, false, 6u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB1, IB1, 24u, false, 7u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB1, IB1, 36u, false, 8u),
        };
        sortSceneDraws(draws);
        assignLinearOffsets(draws);

        // 两个 (P1, CCW, M1, VB1, IB1, 36) 应当靠拢并保留原始相对先后（tag 3 在 tag 8 前）。
        const auto batches = buildSceneDrawBatches(draws);
        ASSERT_EQ(batches.size(), 7u);
        EXPECT_EQ(batches[0].drawCount, 1u);
        EXPECT_EQ(batches[1].drawCount, 2u);
        EXPECT_EQ(draws[batches[1].drawStart].object.tangentParams.y, 3.0f);
        EXPECT_EQ(draws[batches[1].drawStart + 1u].object.tangentParams.y, 8.0f);

        uint32_t totalInstances = 0;
        for (const auto& batch : batches)
            totalInstances += batch.drawCount;
        EXPECT_EQ(totalInstances, static_cast<uint32_t>(draws.size()));
    }

    TEST(RenderDrawBatchingCpuTest, SceneSortingStrictlyPreservesAlphaBlendDepthOrderAndRespectsGaps)
    {
        constexpr uintptr_t P1 = 0x100;
        constexpr uintptr_t M1 = 0x200;
        constexpr uintptr_t M2 = 0x210;
        constexpr uintptr_t VB = 0x300;
        constexpr uintptr_t IB = 0x400;

        // 半透明项提交顺序（从远到近）：tag 10(M1) -> 20(M2) -> 30(M1) -> 40(M1)，中间插入不透明项 tag 50。
        // 期望：不透明 tag 50 前移；半透明严格保持 10, 20, 30, 40 相对顺序；仅相邻的 (30, 40) 自然合批。
        std::vector<VulkanDrawItem> draws{
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB, IB, 6u, true, 10u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M2, VB, IB, 6u, true, 20u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB, IB, 6u, false, 50u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB, IB, 6u, true, 30u),
            makeSceneItem(P1, VK_FRONT_FACE_COUNTER_CLOCKWISE, M1, VB, IB, 6u, true, 40u),
        };
        sortSceneDraws(draws);
        assignLinearOffsets(draws);

        ASSERT_EQ(draws.size(), 5u);
        EXPECT_FALSE(draws[0].alphaBlend);
        EXPECT_FLOAT_EQ(draws[0].object.tangentParams.y, 50.0f);
        EXPECT_TRUE(draws[1].alphaBlend);
        EXPECT_FLOAT_EQ(draws[1].object.tangentParams.y, 10.0f);
        EXPECT_FLOAT_EQ(draws[2].object.tangentParams.y, 20.0f);
        EXPECT_FLOAT_EQ(draws[3].object.tangentParams.y, 30.0f);
        EXPECT_FLOAT_EQ(draws[4].object.tangentParams.y, 40.0f);

        const auto batches = buildSceneDrawBatches(draws);
        ASSERT_EQ(batches.size(), 4u);
        EXPECT_EQ(batches[0].drawCount, 1u);  // opaque 50
        EXPECT_EQ(batches[1].drawCount, 1u);  // blend 10 (不与 30/40 跨 M2 合并)
        EXPECT_EQ(batches[2].drawCount, 1u);  // blend 20
        EXPECT_EQ(batches[3].drawCount, 2u);  // 相邻同状态 blend 30 + 40

        // 若未按连续实例写入导致 instanceOffset 不连续，必须安全断批。
        draws[4].instanceOffset = 99u;
        const auto splitBatches = buildSceneDrawBatches(draws);
        ASSERT_EQ(splitBatches.size(), 5u);
        EXPECT_EQ(splitBatches[4].firstInstance, 99u);
    }

    TEST(RenderDrawBatchingCpuTest, ShadowSortingGroupsSolidAndMaskedByStateAndBreaksOnDifference)
    {
        constexpr uintptr_t MASK_A = 0x500;
        constexpr uintptr_t MASK_B = 0x510;
        constexpr uintptr_t VB1 = 0x600;
        constexpr uintptr_t VB2 = 0x610;
        constexpr uintptr_t IB1 = 0x700;

        std::vector<VulkanShadowDrawItem> draws{
            makeShadowItem(false, VK_FRONT_FACE_COUNTER_CLOCKWISE, MASK_B, VB1, IB1, 12u, 1.0f),
            makeShadowItem(false, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0u, VB1, IB1, 12u, 2.0f),
            makeShadowItem(true, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0u, VB1, IB1, 12u, 3.0f),
            makeShadowItem(false, VK_FRONT_FACE_CLOCKWISE, 0u, VB1, IB1, 12u, 4.0f),
            makeShadowItem(false, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0u, VB1, IB1, 12u, 5.0f),
            makeShadowItem(false, VK_FRONT_FACE_COUNTER_CLOCKWISE, MASK_A, VB2, IB1, 12u, 6.0f),
            makeShadowItem(false, VK_FRONT_FACE_COUNTER_CLOCKWISE, MASK_B, VB1, IB1, 12u, 7.0f),
        };
        sortShadowDraws(draws);
        assignLinearOffsets(draws);

        const auto batches = buildShadowDrawBatches(draws);
        ASSERT_EQ(batches.size(), 5u);
        // 第 0 批：两个同状态实心投射物 (tag 2, 5) 合并为 1 批；第 4 批：两个同状态镂空 MASK_B 投射物 (tag 1, 7) 合并。
        EXPECT_EQ(batches[0].drawCount, 2u);
        EXPECT_FLOAT_EQ(draws[batches[0].drawStart].model[3][0], 2.0f);
        EXPECT_FLOAT_EQ(draws[batches[0].drawStart + 1u].model[3][0], 5.0f);
        EXPECT_EQ(batches[4].drawCount, 2u);
        EXPECT_FLOAT_EQ(draws[batches[4].drawStart].model[3][0], 1.0f);
        EXPECT_FLOAT_EQ(draws[batches[4].drawStart + 1u].model[3][0], 7.0f);
    }
}  // namespace
