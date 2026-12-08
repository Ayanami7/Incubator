#include "runtime/render/vulkan/vulkan_frame_scheduler.h"

#include <array>
#include <limits>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/render/vulkan/vulkan_command_list.h"
#include "runtime/render/vulkan/vulkan_debug_utils.h"
#include "runtime/render/vulkan/vulkan_device.h"
#include "runtime/render/vulkan/vulkan_image.h"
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
            }  // namespace

            void ViewportTimestampRecorder::beginPass(ViewportTimestampPass pass) noexcept
            {
                if (!isActive())
                    return;
                const uint32_t passIndex = static_cast<uint32_t>(pass);
                if (passIndex >= VIEWPORT_PASS_COUNT)
                    return;
                vkCmdWriteTimestamp2(commandBuffer_, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, queryPool_,
                                     timestampBeginQueryIndex(pass));
            }

            void ViewportTimestampRecorder::endPass(ViewportTimestampPass pass) noexcept
            {
                if (!isActive())
                    return;
                const uint32_t passIndex = static_cast<uint32_t>(pass);
                if (passIndex >= VIEWPORT_PASS_COUNT)
                    return;
                vkCmdWriteTimestamp2(commandBuffer_, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, queryPool_,
                                     timestampEndQueryIndex(pass));
                *activePassMask_ |= viewportPassBit(pass);
            }

            VulkanFrameScheduler::VulkanFrameScheduler(const VulkanDevice& device)
                : device_(device),
                  supportsTimestamps_(device.supportsGraphicsTimestamps()),
                  supportsPresentFence_(device.supportsSwapchainMaintenance1())
            {
                try
                {
                    constexpr std::array<const char*, FRAME_COUNT> COMMAND_POOL_NAMES{"FrameSlot[0].CommandPool",
                                                                                      "FrameSlot[1].CommandPool"};
                    constexpr std::array<const char*, FRAME_COUNT> COMMAND_BUFFER_NAMES{"FrameSlot[0].CommandBuffer",
                                                                                        "FrameSlot[1].CommandBuffer"};
                    constexpr std::array<const char*, FRAME_COUNT> SEMAPHORE_NAMES{"FrameSlot[0].ImageAvailable",
                                                                                   "FrameSlot[1].ImageAvailable"};
                    constexpr std::array<const char*, FRAME_COUNT> FENCE_NAMES{"FrameSlot[0].CompletionFence",
                                                                               "FrameSlot[1].CompletionFence"};
                    constexpr std::array<const char*, FRAME_COUNT> QUERY_POOL_NAMES{"FrameSlot[0].TimestampPool",
                                                                                    "FrameSlot[1].TimestampPool"};
                    for (size_t index = 0; index < frames_.size(); ++index)
                    {
                        FrameSlot& frame = frames_[index];
                        VkCommandPoolCreateInfo poolInfo{};
                        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
                        poolInfo.queueFamilyIndex = device_.queueFamilies().graphics;
                        checkVk(vkCreateCommandPool(device_.handle(), &poolInfo, nullptr, &frame.commandPool),
                                "vkCreateCommandPool");
                        setObjectName(device_, VK_OBJECT_TYPE_COMMAND_POOL, debugObjectHandle(frame.commandPool),
                                      COMMAND_POOL_NAMES[index]);

                        VkCommandBufferAllocateInfo allocateInfo{};
                        allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                        allocateInfo.commandPool = frame.commandPool;
                        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                        allocateInfo.commandBufferCount = 1;
                        checkVk(vkAllocateCommandBuffers(device_.handle(), &allocateInfo, &frame.commandBuffer),
                                "vkAllocateCommandBuffers");
                        setObjectName(device_, VK_OBJECT_TYPE_COMMAND_BUFFER, debugObjectHandle(frame.commandBuffer),
                                      COMMAND_BUFFER_NAMES[index]);

                        VkSemaphoreCreateInfo semaphoreInfo{};
                        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
                        checkVk(vkCreateSemaphore(device_.handle(), &semaphoreInfo, nullptr, &frame.imageAvailable),
                                "vkCreateSemaphore");
                        setObjectName(device_, VK_OBJECT_TYPE_SEMAPHORE, debugObjectHandle(frame.imageAvailable),
                                      SEMAPHORE_NAMES[index]);

                        VkFenceCreateInfo fenceInfo{};
                        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
                        checkVk(vkCreateFence(device_.handle(), &fenceInfo, nullptr, &frame.completionFence),
                                "vkCreateFence");
                        setObjectName(device_, VK_OBJECT_TYPE_FENCE, debugObjectHandle(frame.completionFence),
                                      FENCE_NAMES[index]);

                        if (supportsTimestamps_)
                        {
                            VkQueryPoolCreateInfo queryInfo{};
                            queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
                            queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
                            queryInfo.queryCount = VIEWPORT_TIMESTAMP_QUERY_COUNT;
                            checkVk(vkCreateQueryPool(device_.handle(), &queryInfo, nullptr, &frame.timestampPool),
                                    "vkCreateQueryPool");
                            setObjectName(device_, VK_OBJECT_TYPE_QUERY_POOL, debugObjectHandle(frame.timestampPool),
                                          QUERY_POOL_NAMES[index]);
                        }
                    }
                }
                catch (...)
                {
                    for (FrameSlot& frame : frames_)
                    {
                        if (frame.timestampPool != VK_NULL_HANDLE)
                            vkDestroyQueryPool(device_.handle(), frame.timestampPool, nullptr);
                        if (frame.completionFence != VK_NULL_HANDLE)
                            vkDestroyFence(device_.handle(), frame.completionFence, nullptr);
                        if (frame.imageAvailable != VK_NULL_HANDLE)
                            vkDestroySemaphore(device_.handle(), frame.imageAvailable, nullptr);
                        if (frame.commandPool != VK_NULL_HANDLE)
                            vkDestroyCommandPool(device_.handle(), frame.commandPool, nullptr);
                    }
                    throw;
                }
            }

            VulkanFrameScheduler::~VulkanFrameScheduler()
            {
                if (supportsPresentFence_)
                {
                    for (size_t index = 0; index < presentFences_.size(); ++index)
                    {
                        if (presentPending_[index])
                        {
                            vkWaitForFences(device_.handle(), 1, &presentFences_[index], VK_TRUE,
                                            std::numeric_limits<uint64_t>::max());
                        }
                    }
                }
                else
                {
                    vkQueueWaitIdle(device_.presentQueue());
                }
                vkDeviceWaitIdle(device_.handle());
                destroySwapchainSync();
                for (FrameSlot& frame : frames_)
                {
                    if (frame.timestampPool != VK_NULL_HANDLE)
                        vkDestroyQueryPool(device_.handle(), frame.timestampPool, nullptr);
                    if (frame.completionFence != VK_NULL_HANDLE)
                        vkDestroyFence(device_.handle(), frame.completionFence, nullptr);
                    if (frame.imageAvailable != VK_NULL_HANDLE)
                        vkDestroySemaphore(device_.handle(), frame.imageAvailable, nullptr);
                    if (frame.commandPool != VK_NULL_HANDLE)
                        vkDestroyCommandPool(device_.handle(), frame.commandPool, nullptr);
                    frame.inFlightResources.clear();
                    frame.depthAttachment.reset();
                }
            }

            void VulkanFrameScheduler::initializeSwapchainImages(uint32_t imageCount, VkExtent2D extent,
                                                                 VkFormat depthFormat)
            {
                destroySwapchainSync();
                for (FrameSlot& frame : frames_)
                    frame.depthAttachment.reset();
                presentReady_.resize(imageCount, VK_NULL_HANDLE);
                if (supportsPresentFence_)
                    presentFences_.resize(imageCount, VK_NULL_HANDLE);
                presentPending_.assign(imageCount, false);
                imageOwners_.assign(imageCount, VK_NULL_HANDLE);
                VkSemaphoreCreateInfo semaphoreInfo{};
                semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
                VkFenceCreateInfo fenceInfo{};
                fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                try
                {
                    for (uint32_t index = 0; index < imageCount; ++index)
                    {
                        checkVk(vkCreateSemaphore(device_.handle(), &semaphoreInfo, nullptr, &presentReady_[index]),
                                "vkCreateSemaphore");
                        if (supportsPresentFence_)
                        {
                            checkVk(vkCreateFence(device_.handle(), &fenceInfo, nullptr, &presentFences_[index]),
                                    "vkCreateFence");
                        }
                    }
                    constexpr std::array<const char*, FRAME_COUNT> DEPTH_NAMES{"Swapchain.Depth[0]",
                                                                               "Swapchain.Depth[1]"};
                    for (size_t index = 0; index < frames_.size(); ++index)
                    {
                        frames_[index].depthAttachment = std::make_shared<VulkanImage>(
                            device_, extent, depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                            VK_IMAGE_ASPECT_DEPTH_BIT);
                        setObjectName(device_, VK_OBJECT_TYPE_IMAGE,
                                      debugObjectHandle(frames_[index].depthAttachment->handle()), DEPTH_NAMES[index]);
                    }
                }
                catch (...)
                {
                    destroySwapchainSync();
                    for (FrameSlot& frame : frames_)
                        frame.depthAttachment.reset();
                    throw;
                }
            }

            void VulkanFrameScheduler::waitForFrames()
            {
                std::array<VkFence, 2> fences{};
                for (size_t index = 0; index < frames_.size(); ++index)
                    fences[index] = frames_[index].completionFence;
                checkVk(vkWaitForFences(device_.handle(), static_cast<uint32_t>(frames_.size()), fences.data(), VK_TRUE,
                                        std::numeric_limits<uint64_t>::max()),
                        "vkWaitForFences");
                for (FrameSlot& frame : frames_)
                {
                    consumeFrameViewportSample(frame);
                    frame.inFlightResources.clear();
                }
            }

            void VulkanFrameScheduler::waitForCurrentFrame()
            {
                FrameSlot& frame = frames_[frameIndex_];
                checkVk(vkWaitForFences(device_.handle(), 1, &frame.completionFence, VK_TRUE,
                                        std::numeric_limits<uint64_t>::max()),
                        "vkWaitForFences(frame update)");
                consumeFrameViewportSample(frame);
                frame.inFlightResources.clear();
            }

            uint32_t VulkanFrameScheduler::currentFrameIndex() const noexcept
            {
                return frameIndex_;
            }

            bool VulkanFrameScheduler::supportsTimestamps() const noexcept
            {
                return supportsTimestamps_;
            }

            const std::optional<CompletedViewportSample>& VulkanFrameScheduler::lastCompletedViewportSample()
                const noexcept
            {
                return lastCompletedViewportSample_;
            }

            uint64_t VulkanFrameScheduler::completedViewportSampleCount() const noexcept
            {
                return completedViewportSampleCount_;
            }

            uint64_t VulkanFrameScheduler::depthAttachmentsAllocationSize() const noexcept
            {
                uint64_t total = 0;
                for (const FrameSlot& frame : frames_)
                {
                    if (frame.depthAttachment)
                        total += frame.depthAttachment->allocationSize();
                }
                return total;
            }

            void VulkanFrameScheduler::consumeFrameViewportSample(FrameSlot& frame)
            {
                if (!frame.viewportStatsPending)
                    return;

                CompletedViewportSample sample;
                sample.sceneDrawCount = frame.pendingSceneDrawCount;
                sample.sceneDrawCallCount = frame.pendingSceneDrawCallCount;
                sample.shadowDrawCount = frame.pendingShadowDrawCount;
                sample.shadowDrawCallCount = frame.pendingShadowDrawCallCount;

                if (supportsTimestamps_ && frame.timestampPool != VK_NULL_HANDLE)
                {
                    // 仅按需读取整帧总耗时槽位及已置位 Pass 槽位，禁止读取未写入的 query。
                    std::array<uint64_t, VIEWPORT_TIMESTAMP_QUERY_COUNT> timestamps{};
                    bool totalReady = false;
                    const VkResult totalResult = vkGetQueryPoolResults(
                        device_.handle(), frame.timestampPool, 0, 2, sizeof(uint64_t) * 2u, timestamps.data(),
                        sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
                    if (totalResult == VK_SUCCESS)
                    {
                        totalReady = true;
                        sample.gpuTimeMs = computeTimestampDurationMs(
                            timestamps[0], timestamps[1], device_.queueFamilies().graphicsTimestampValidBits,
                            device_.properties().limits.timestampPeriod);
                    }
                    else if (totalResult != VK_NOT_READY)
                    {
                        checkVk(totalResult, "vkGetQueryPoolResults");
                    }

                    if (totalReady && frame.pendingActivePassMask != 0u)
                    {
                        uint32_t readablePassMask = 0u;
                        for (uint32_t passIndex = 0; passIndex < VIEWPORT_PASS_COUNT; ++passIndex)
                        {
                            const auto pass = static_cast<ViewportTimestampPass>(passIndex);
                            const uint32_t bit = viewportPassBit(pass);
                            if ((frame.pendingActivePassMask & bit) == 0u)
                                continue;
                            const uint32_t beginQuery = timestampBeginQueryIndex(pass);
                            const VkResult passResult = vkGetQueryPoolResults(
                                device_.handle(), frame.timestampPool, beginQuery, 2, sizeof(uint64_t) * 2u,
                                &timestamps[beginQuery], sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
                            if (passResult == VK_SUCCESS)
                            {
                                readablePassMask |= bit;
                            }
                            else if (passResult != VK_NOT_READY)
                            {
                                checkVk(passResult, "vkGetQueryPoolResults(pass)");
                            }
                        }
                        sample.passTimings = decodeViewportPassTimings(
                            timestamps, readablePassMask, device_.queueFamilies().graphicsTimestampValidBits,
                            device_.properties().limits.timestampPeriod);
                    }
                }

                frame.viewportStatsPending = false;
                frame.pendingSceneDrawCount = 0;
                frame.pendingSceneDrawCallCount = 0;
                frame.pendingShadowDrawCount = 0;
                frame.pendingShadowDrawCallCount = 0;
                frame.pendingActivePassMask = 0u;
                lastCompletedViewportSample_ = sample;
                ++completedViewportSampleCount_;
            }

            void VulkanFrameScheduler::waitForPresentation()
            {
                if (!supportsPresentFence_)
                {
                    checkVk(vkQueueWaitIdle(device_.presentQueue()), "vkQueueWaitIdle(present)");
                    std::fill(presentPending_.begin(), presentPending_.end(), false);
                    return;
                }
                for (size_t index = 0; index < presentFences_.size(); ++index)
                {
                    if (presentPending_[index])
                    {
                        checkVk(vkWaitForFences(device_.handle(), 1, &presentFences_[index], VK_TRUE,
                                                std::numeric_limits<uint64_t>::max()),
                                "vkWaitForFences(present)");
                    }
                }
            }

            bool VulkanFrameScheduler::renderAndPresent(
                const VulkanSwapchain& swapchain, const VkClearColorValue& clearColor,
                const std::function<void(VkCommandBuffer)>& recordScene,
                std::span<const std::shared_ptr<void>> inFlightResources,
                const std::function<void(VkCommandBuffer, ViewportTimestampRecorder*)>& beforeScene,
                const ViewportSampleInput* viewportSample)
            {
                FrameSlot& frame = frames_[frameIndex_];
                checkVk(vkWaitForFences(device_.handle(), 1, &frame.completionFence, VK_TRUE,
                                        std::numeric_limits<uint64_t>::max()),
                        "vkWaitForFences(frame)");
                consumeFrameViewportSample(frame);
                frame.inFlightResources.clear();
                frame.inFlightResources.assign(inFlightResources.begin(), inFlightResources.end());

                uint32_t imageIndex = 0;
                const VkResult acquireResult =
                    vkAcquireNextImageKHR(device_.handle(), swapchain.handle(), std::numeric_limits<uint64_t>::max(),
                                          frame.imageAvailable, VK_NULL_HANDLE, &imageIndex);
                if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR)
                {
                    Log::Registry::get("render.vulkan").info(
                        "Swapchain acquire returned OUT_OF_DATE; scheduling recreation");
                    return false;
                }
                if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR)
                    checkVk(acquireResult, "vkAcquireNextImageKHR");
                bool shouldRecreate = acquireResult == VK_SUBOPTIMAL_KHR;
                if (acquireResult == VK_SUBOPTIMAL_KHR)
                    Log::Registry::get("render.vulkan").info(
                        "Swapchain acquire returned SUBOPTIMAL; scheduling recreation");

                if (imageOwners_[imageIndex] != VK_NULL_HANDLE && imageOwners_[imageIndex] != frame.completionFence)
                {
                    checkVk(vkWaitForFences(device_.handle(), 1, &imageOwners_[imageIndex], VK_TRUE,
                                            std::numeric_limits<uint64_t>::max()),
                            "vkWaitForFences(image owner)");
                }
                if (supportsPresentFence_ && presentPending_[imageIndex])
                {
                    checkVk(vkWaitForFences(device_.handle(), 1, &presentFences_[imageIndex], VK_TRUE,
                                            std::numeric_limits<uint64_t>::max()),
                            "vkWaitForFences(present image)");
                    checkVk(vkResetFences(device_.handle(), 1, &presentFences_[imageIndex]),
                            "vkResetFences(present image)");
                    presentPending_[imageIndex] = false;
                }

                checkVk(vkResetCommandPool(device_.handle(), frame.commandPool, 0), "vkResetCommandPool");
                const VkQueryPool timestampPool =
                    (viewportSample != nullptr && supportsTimestamps_) ? frame.timestampPool : VK_NULL_HANDLE;
                uint32_t recordedPassMask = 0u;
                VulkanCommandList::record(frame.commandBuffer, swapchain, imageIndex, clearColor,
                                          frame.depthAttachment->handle(), frame.depthAttachment->view(), recordScene,
                                          beforeScene, timestampPool, &recordedPassMask);

                VkSemaphoreSubmitInfo waitInfo{};
                waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
                waitInfo.semaphore = frame.imageAvailable;
                waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                VkCommandBufferSubmitInfo commandInfo{};
                commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
                commandInfo.commandBuffer = frame.commandBuffer;
                VkSemaphoreSubmitInfo signalInfo{};
                signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
                signalInfo.semaphore = presentReady_[imageIndex];
                signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                VkSubmitInfo2 submitInfo{};
                submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
                submitInfo.waitSemaphoreInfoCount = 1;
                submitInfo.pWaitSemaphoreInfos = &waitInfo;
                submitInfo.commandBufferInfoCount = 1;
                submitInfo.pCommandBufferInfos = &commandInfo;
                submitInfo.signalSemaphoreInfoCount = 1;
                submitInfo.pSignalSemaphoreInfos = &signalInfo;

                // 仅在图像获取和命令录制都成功后重置。
                checkVk(vkResetFences(device_.handle(), 1, &frame.completionFence), "vkResetFences(frame)");
                checkVk(vkQueueSubmit2(device_.graphicsQueue(), 1, &submitInfo, frame.completionFence),
                        "vkQueueSubmit2");
                if (viewportSample != nullptr)
                {
                    frame.viewportStatsPending = true;
                    frame.pendingSceneDrawCount = viewportSample->sceneDrawCount;
                    frame.pendingSceneDrawCallCount = viewportSample->sceneDrawCallCount;
                    frame.pendingShadowDrawCount = viewportSample->shadowDrawCount;
                    frame.pendingShadowDrawCallCount = viewportSample->shadowDrawCallCount;
                    frame.pendingActivePassMask = supportsTimestamps_ ? recordedPassMask : 0u;
                }
                imageOwners_[imageIndex] = frame.completionFence;

                VkSwapchainPresentFenceInfoEXT presentFenceInfo{};
                VkPresentInfoKHR presentInfo{};
                presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
                if (supportsPresentFence_)
                {
                    presentFenceInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT;
                    presentFenceInfo.swapchainCount = 1;
                    presentFenceInfo.pFences = &presentFences_[imageIndex];
                    presentInfo.pNext = &presentFenceInfo;
                }
                presentInfo.waitSemaphoreCount = 1;
                presentInfo.pWaitSemaphores = &presentReady_[imageIndex];
                const VkSwapchainKHR swapchainHandle = swapchain.handle();
                presentInfo.swapchainCount = 1;
                presentInfo.pSwapchains = &swapchainHandle;
                presentInfo.pImageIndices = &imageIndex;
                const VkResult presentResult = vkQueuePresentKHR(device_.presentQueue(), &presentInfo);
                if (presentResult == VK_SUCCESS || presentResult == VK_SUBOPTIMAL_KHR)
                {
                    presentPending_[imageIndex] = true;
                    shouldRecreate = shouldRecreate || presentResult == VK_SUBOPTIMAL_KHR;
                    if (presentResult == VK_SUBOPTIMAL_KHR)
                        Log::Registry::get("render.vulkan").info(
                            "Swapchain present returned SUBOPTIMAL; scheduling recreation");
                }
                else if (presentResult == VK_ERROR_OUT_OF_DATE_KHR)
                {
                    Log::Registry::get("render.vulkan").info(
                        "Swapchain present returned OUT_OF_DATE; scheduling recreation");
                    // 即使本次请求被拒绝，队列等待和呈现栅栏仍会提交。
                    presentPending_[imageIndex] = true;
                    shouldRecreate = true;
                }
                else if (presentResult == VK_ERROR_SURFACE_LOST_KHR)
                {
                    // 即使呈现引擎拒绝该表面，队列等待仍会提交。
                    presentPending_[imageIndex] = true;
                    checkVk(presentResult, "vkQueuePresentKHR");
                }
                else
                {
                    checkVk(presentResult, "vkQueuePresentKHR");
                }

                frameIndex_ = (frameIndex_ + 1) % static_cast<uint32_t>(frames_.size());
                return !shouldRecreate;
            }

            void VulkanFrameScheduler::destroySwapchainSync() noexcept
            {
                for (VkSemaphore semaphore : presentReady_)
                {
                    if (semaphore != VK_NULL_HANDLE)
                        vkDestroySemaphore(device_.handle(), semaphore, nullptr);
                }
                for (VkFence fence : presentFences_)
                {
                    if (fence != VK_NULL_HANDLE)
                        vkDestroyFence(device_.handle(), fence, nullptr);
                }
                presentReady_.clear();
                presentFences_.clear();
                presentPending_.clear();
                imageOwners_.clear();
            }

        }  // namespace Vulkan
    }  // namespace Render
}  // namespace Incubator
