#include "runtime/render/vulkan/vulkan_command_list.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <tuple>
#include <vector>

#include "runtime/core/error/error.h"
#include "runtime/render/vulkan/vulkan_frame_scheduler.h"
#include "runtime/render/vulkan/vulkan_pipeline.h"
#include "runtime/render/vulkan/vulkan_swapchain.h"

namespace Incubator
{
    namespace Render
    {
        namespace Vulkan
        {
            namespace
            {
                void checkVk(VkResult result, const char* operation)
                {
                    if (result != VK_SUCCESS)
                    {
                        throw Error::Exception(Error::Code::RENDER, fmt::format("{} failed with VkResult {}", operation,
                                                                                static_cast<int>(result)));
                    }
                }

                auto sceneSortKey(const VulkanDrawItem& item, const VulkanPipeline* defaultPipeline) noexcept
                {
                    const auto* selected = item.pipeline ? item.pipeline : defaultPipeline;
                    return std::tuple{reinterpret_cast<std::uintptr_t>(selected), item.frontFace, item.materialSet,
                                      item.vertexBuffer, item.indexBuffer, item.indexCount};
                }

                auto shadowSortKey(const VulkanShadowDrawItem& item) noexcept
                {
                    const bool masked = item.materialSet != VK_NULL_HANDLE;
                    return std::tuple{masked, item.doubleSided, item.frontFace, item.materialSet, item.vertexBuffer,
                                      item.indexBuffer, item.indexCount};
                }

                bool canBatchSceneDraw(const VulkanDrawItem& first, const VulkanDrawItem& next,
                                       const VulkanPipeline* defaultPipeline, uint32_t expectedInstance) noexcept
                {
                    return next.instanceOffset == expectedInstance && next.alphaBlend == first.alphaBlend &&
                           sceneSortKey(first, defaultPipeline) == sceneSortKey(next, defaultPipeline);
                }

                bool canBatchShadowDraw(const VulkanShadowDrawItem& first, const VulkanShadowDrawItem& next,
                                        uint32_t expectedInstance) noexcept
                {
                    return next.instanceOffset == expectedInstance && shadowSortKey(first) == shadowSortKey(next);
                }

                // 通过索引间接重排，避免对含 16 字节对齐成员的结构体实例化扩展对齐临时缓冲。
                template <class T, class Less>
                void stableReorderSpan(std::span<T> items, Less&& less)
                {
                    const size_t count = items.size();
                    if (count < 2u)
                        return;
                    std::vector<size_t> order(count);
                    std::iota(order.begin(), order.end(), size_t(0));
                    std::stable_sort(order.begin(), order.end(),
                                     [&](size_t lhs, size_t rhs) { return less(items[lhs], items[rhs]); });
                    std::vector<T> reordered;
                    reordered.reserve(count);
                    for (const size_t idx : order)
                        reordered.push_back(items[idx]);
                    std::copy(reordered.begin(), reordered.end(), items.begin());
                }
            }  // namespace

            void sortSceneDraws(std::span<VulkanDrawItem> draws)
            {
                stableReorderSpan(draws, [](const VulkanDrawItem& a, const VulkanDrawItem& b) {
                    if (a.alphaBlend != b.alphaBlend)
                        return !a.alphaBlend;
                    if (a.alphaBlend)
                        return false;
                    return sceneSortKey(a, nullptr) < sceneSortKey(b, nullptr);
                });
            }

            void sortShadowDraws(std::span<VulkanShadowDrawItem> draws)
            {
                stableReorderSpan(draws, [](const VulkanShadowDrawItem& a, const VulkanShadowDrawItem& b) {
                    return shadowSortKey(a) < shadowSortKey(b);
                });
            }

            std::vector<DrawBatchRange> buildSceneDrawBatches(std::span<const VulkanDrawItem> draws,
                                                              const VulkanPipeline* defaultPipeline)
            {
                std::vector<DrawBatchRange> batches;
                if (draws.empty())
                    return batches;

                batches.push_back({0u, 1u, draws[0].instanceOffset});
                for (uint32_t i = 1; i < static_cast<uint32_t>(draws.size()); ++i)
                {
                    auto& current = batches.back();
                    if (canBatchSceneDraw(draws[current.drawStart], draws[i], defaultPipeline,
                                          current.firstInstance + current.drawCount))
                    {
                        ++current.drawCount;
                    }
                    else
                    {
                        batches.push_back({i, 1u, draws[i].instanceOffset});
                    }
                }
                return batches;
            }

            std::vector<DrawBatchRange> buildShadowDrawBatches(std::span<const VulkanShadowDrawItem> draws)
            {
                std::vector<DrawBatchRange> batches;
                if (draws.empty())
                    return batches;

                batches.push_back({0u, 1u, draws[0].instanceOffset});
                for (uint32_t i = 1; i < static_cast<uint32_t>(draws.size()); ++i)
                {
                    auto& current = batches.back();
                    if (canBatchShadowDraw(draws[current.drawStart], draws[i],
                                           current.firstInstance + current.drawCount))
                    {
                        ++current.drawCount;
                    }
                    else
                    {
                        batches.push_back({i, 1u, draws[i].instanceOffset});
                    }
                }
                return batches;
            }

            void VulkanCommandList::record(
                VkCommandBuffer commandBuffer, const VulkanSwapchain& swapchain, uint32_t imageIndex,
                const VkClearColorValue& clearColor, VkImage depthImage, VkImageView depthView,
                const std::function<void(VkCommandBuffer)>& recordScene,
                const std::function<void(VkCommandBuffer, ViewportTimestampRecorder*)>& beforeScene,
                VkQueryPool timestampPool, uint32_t* activePassMask)
            {
                VkCommandBufferBeginInfo beginInfo{};
                beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                checkVk(vkBeginCommandBuffer(commandBuffer, &beginInfo), "vkBeginCommandBuffer");

                if (beforeScene)
                {
                    uint32_t localActiveMask = 0u;
                    if (timestampPool != VK_NULL_HANDLE)
                    {
                        vkCmdResetQueryPool(commandBuffer, timestampPool, 0, VIEWPORT_TIMESTAMP_QUERY_COUNT);
                        vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, timestampPool, 0);
                    }
                    ViewportTimestampRecorder recorder(commandBuffer, timestampPool, localActiveMask);
                    beforeScene(commandBuffer, timestampPool != VK_NULL_HANDLE ? &recorder : nullptr);
                    if (timestampPool != VK_NULL_HANDLE)
                    {
                        vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, timestampPool, 1);
                    }
                    if (activePassMask != nullptr)
                        *activePassMask = localActiveMask;
                }

                VkImageMemoryBarrier2 toColor{};
                toColor.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                // 将布局转换排在获取信号量的颜色输出阶段等待之后。
                toColor.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                toColor.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                toColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                toColor.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                toColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                toColor.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toColor.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toColor.image = swapchain.image(imageIndex);
                toColor.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                toColor.subresourceRange.levelCount = 1;
                toColor.subresourceRange.layerCount = 1;
                VkImageMemoryBarrier2 toDepth{};
                toDepth.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                toDepth.dstStageMask =
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                toDepth.dstAccessMask =
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                toDepth.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                toDepth.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                toDepth.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toDepth.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toDepth.image = depthImage;
                toDepth.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
                toDepth.subresourceRange.levelCount = 1;
                toDepth.subresourceRange.layerCount = 1;
                VkDependencyInfo dependency{};
                dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                const VkImageMemoryBarrier2 initialBarriers[] = {toColor, toDepth};
                dependency.imageMemoryBarrierCount = 2;
                dependency.pImageMemoryBarriers = initialBarriers;
                vkCmdPipelineBarrier2(commandBuffer, &dependency);

                VkRenderingAttachmentInfo attachment{};
                attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                attachment.imageView = swapchain.imageView(imageIndex);
                attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                attachment.clearValue.color = clearColor;
                VkRenderingAttachmentInfo depthAttachment{};
                depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                depthAttachment.imageView = depthView;
                depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                depthAttachment.clearValue.depthStencil = {1.0f, 0};
                VkRenderingInfo rendering{};
                rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                rendering.renderArea.extent = swapchain.extent();
                rendering.layerCount = 1;
                rendering.colorAttachmentCount = 1;
                rendering.pColorAttachments = &attachment;
                rendering.pDepthAttachment = &depthAttachment;
                vkCmdBeginRendering(commandBuffer, &rendering);

                const VkExtent2D extent = swapchain.extent();
                VkViewport viewport{};
                viewport.width = static_cast<float>(extent.width);
                viewport.height = static_cast<float>(extent.height);
                viewport.maxDepth = 1.0f;
                VkRect2D scissor{};
                scissor.extent = extent;
                vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
                vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
                recordScene(commandBuffer);
                vkCmdEndRendering(commandBuffer);

                VkImageMemoryBarrier2 toPresent{};
                toPresent.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                toPresent.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                toPresent.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                toPresent.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
                toPresent.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                toPresent.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toPresent.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toPresent.image = swapchain.image(imageIndex);
                toPresent.subresourceRange = toColor.subresourceRange;
                dependency.pImageMemoryBarriers = &toPresent;
                dependency.imageMemoryBarrierCount = 1;
                vkCmdPipelineBarrier2(commandBuffer, &dependency);
                checkVk(vkEndCommandBuffer(commandBuffer), "vkEndCommandBuffer");
            }

            uint32_t VulkanCommandList::drawShadow(VkCommandBuffer commands, VkDescriptorSet frameSet,
                                                   std::span<const VulkanShadowDrawItem> draws,
                                                   const VulkanShadowPipelines& pipelines, uint32_t shadowIndex)
            {
                const auto batches = buildShadowDrawBatches(draws);
                const VulkanPipeline* bound = nullptr;
                auto frontFace = VK_FRONT_FACE_MAX_ENUM;
                VkDescriptorSet boundMaterialSet = VK_NULL_HANDLE;
                VkBuffer boundVertexBuffer = VK_NULL_HANDLE;
                VkBuffer boundIndexBuffer = VK_NULL_HANDLE;
                const VkDeviceSize offset = 0;
                const VulkanShadowPushConstants shadowPush{glm::uvec4(shadowIndex, 0u, 0u, 0u)};

                for (const auto& batch : batches)
                {
                    const auto& draw = draws[batch.drawStart];
                    const auto* pipeline = pipelines[draw.materialSet != VK_NULL_HANDLE][draw.doubleSided];
                    if (bound != pipeline)
                    {
                        bound = pipeline;
                        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, bound->handle());
                        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, bound->layout(), 0, 1,
                                                &frameSet, 0, nullptr);
                        vkCmdPushConstants(commands, bound->layout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(shadowPush),
                                           &shadowPush);
                        boundMaterialSet = VK_NULL_HANDLE;
                    }
                    if (frontFace != draw.frontFace)
                    {
                        frontFace = draw.frontFace;
                        vkCmdSetFrontFace(commands, frontFace);
                    }
                    if (draw.materialSet != VK_NULL_HANDLE && boundMaterialSet != draw.materialSet)
                    {
                        boundMaterialSet = draw.materialSet;
                        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, bound->layout(), 1, 1,
                                                &boundMaterialSet, 0, nullptr);
                    }
                    if (boundVertexBuffer != draw.vertexBuffer)
                    {
                        boundVertexBuffer = draw.vertexBuffer;
                        vkCmdBindVertexBuffers(commands, 0, 1, &boundVertexBuffer, &offset);
                    }
                    if (boundIndexBuffer != draw.indexBuffer)
                    {
                        boundIndexBuffer = draw.indexBuffer;
                        vkCmdBindIndexBuffer(commands, boundIndexBuffer, 0, VK_INDEX_TYPE_UINT32);
                    }
                    vkCmdDrawIndexed(commands, draw.indexCount, batch.drawCount, 0, 0, batch.firstInstance);
                }
                return static_cast<uint32_t>(batches.size());
            }

            uint32_t VulkanCommandList::drawIndexed(VkCommandBuffer commandBuffer, const VulkanPipeline& pipeline,
                                                    VkDescriptorSet frameSet, std::span<const VulkanDrawItem> draws)
            {
                const auto batches = buildSceneDrawBatches(draws, &pipeline);
                const VulkanPipeline* bound = nullptr;
                auto frontFace = VK_FRONT_FACE_MAX_ENUM;
                VkDescriptorSet boundMaterialSet = VK_NULL_HANDLE;
                VkBuffer boundVertexBuffer = VK_NULL_HANDLE;
                VkBuffer boundIndexBuffer = VK_NULL_HANDLE;
                const VkDeviceSize vertexOffset = 0;

                for (const auto& batch : batches)
                {
                    const auto& draw = draws[batch.drawStart];
                    const auto* selected = draw.pipeline ? draw.pipeline : &pipeline;
                    if (bound != selected)
                    {
                        bound = selected;
                        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, bound->handle());
                        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, bound->layout(), 0, 1,
                                                &frameSet, 0, nullptr);
                        boundMaterialSet = VK_NULL_HANDLE;
                    }
                    if (frontFace != draw.frontFace)
                    {
                        frontFace = draw.frontFace;
                        vkCmdSetFrontFace(commandBuffer, frontFace);
                    }
                    if (boundMaterialSet != draw.materialSet)
                    {
                        boundMaterialSet = draw.materialSet;
                        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, bound->layout(), 1, 1,
                                                &boundMaterialSet, 0, nullptr);
                    }
                    if (boundVertexBuffer != draw.vertexBuffer)
                    {
                        boundVertexBuffer = draw.vertexBuffer;
                        vkCmdBindVertexBuffers(commandBuffer, 0, 1, &boundVertexBuffer, &vertexOffset);
                    }
                    if (boundIndexBuffer != draw.indexBuffer)
                    {
                        boundIndexBuffer = draw.indexBuffer;
                        vkCmdBindIndexBuffer(commandBuffer, boundIndexBuffer, 0, VK_INDEX_TYPE_UINT32);
                    }
                    vkCmdDrawIndexed(commandBuffer, draw.indexCount, batch.drawCount, 0, 0, batch.firstInstance);
                }
                return static_cast<uint32_t>(batches.size());
            }
        }  // namespace Vulkan
    }  // namespace Render
}  // namespace Incubator
