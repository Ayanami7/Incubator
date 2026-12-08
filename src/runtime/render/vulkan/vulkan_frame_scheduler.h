#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "runtime/render/renderer.h"

namespace Incubator
{
    namespace Render
    {
        namespace Vulkan
        {
            class VulkanDevice;
            class VulkanImage;
            class VulkanSwapchain;

            /// @brief 离屏视口可独立计时的 GPU Pass 槽位标识。
            enum class ViewportTimestampPass : uint8_t
            {
                DirectionalShadow = 0,
                SpotShadow,
                SceneMain,
                Outline,
                Ssao,
                Bloom,
                Display,
                Fxaa,
                Count
            };

            inline constexpr uint32_t VIEWPORT_PASS_COUNT = static_cast<uint32_t>(ViewportTimestampPass::Count);
            /// @brief 槽位 0 保留给整帧离屏视口总耗时，槽位 1..8 对应各细分 Pass，共 9 对（18 个 query）。
            inline constexpr uint32_t VIEWPORT_TIMESTAMP_PAIR_COUNT = 1u + VIEWPORT_PASS_COUNT;
            inline constexpr uint32_t VIEWPORT_TIMESTAMP_QUERY_COUNT = VIEWPORT_TIMESTAMP_PAIR_COUNT * 2u;

            /// @brief 返回指定细分 Pass 在活跃掩码中对应的比特位。
            constexpr uint32_t viewportPassBit(ViewportTimestampPass pass) noexcept
            {
                const uint32_t index = static_cast<uint32_t>(pass);
                return index < VIEWPORT_PASS_COUNT ? (1u << index) : 0u;
            }

            /// @brief 返回指定细分 Pass 起始时间戳对应的 query 索引。
            constexpr uint32_t timestampBeginQueryIndex(ViewportTimestampPass pass) noexcept
            {
                return 2u * (1u + static_cast<uint32_t>(pass));
            }

            /// @brief 返回指定细分 Pass 结束时间戳对应的 query 索引。
            constexpr uint32_t timestampEndQueryIndex(ViewportTimestampPass pass) noexcept
            {
                return timestampBeginQueryIndex(pass) + 1u;
            }

            /// @brief 按图形队列时间戳有效位与周期换算耗时（毫秒），正确处理计数器回绕。
            inline std::optional<double> computeTimestampDurationMs(uint64_t beginTicks, uint64_t endTicks,
                                                                    uint32_t validBits,
                                                                    float timestampPeriodNs) noexcept
            {
                if (validBits == 0 || timestampPeriodNs <= 0.0f)
                    return std::nullopt;
                const uint64_t mask = validBits >= 64 ? ~0ULL : ((1ULL << validBits) - 1ULL);
                const uint64_t maskedBegin = beginTicks & mask;
                const uint64_t maskedEnd = endTicks & mask;
                const uint64_t deltaTicks = (maskedEnd >= maskedBegin)
                                                ? (maskedEnd - maskedBegin)
                                                : ((mask - maskedBegin) + 1ULL + maskedEnd);
                const double nanoseconds =
                    static_cast<double>(deltaTicks) * static_cast<double>(timestampPeriodNs);
                return nanoseconds / 1'000'000.0;
            }

            /// @brief 根据活跃 Pass 位掩码与原始时间戳数组解码各 Pass 耗时；未置位 Pass 严格返回 std::nullopt。
            inline ViewportPassTimings decodeViewportPassTimings(std::span<const uint64_t> timestamps,
                                                                 uint32_t activePassMask, uint32_t validBits,
                                                                 float timestampPeriodNs) noexcept
            {
                ViewportPassTimings timings{};
                if (validBits == 0 || timestampPeriodNs <= 0.0f || timestamps.size() < VIEWPORT_TIMESTAMP_QUERY_COUNT)
                    return timings;

                const auto decodePass = [&](ViewportTimestampPass pass, std::optional<double>& outMs) {
                    if ((activePassMask & viewportPassBit(pass)) == 0u)
                        return;
                    const uint32_t beginIdx = timestampBeginQueryIndex(pass);
                    const uint32_t endIdx = timestampEndQueryIndex(pass);
                    outMs = computeTimestampDurationMs(timestamps[beginIdx], timestamps[endIdx], validBits,
                                                       timestampPeriodNs);
                };

                decodePass(ViewportTimestampPass::DirectionalShadow, timings.directionalShadowMs);
                decodePass(ViewportTimestampPass::SpotShadow, timings.spotShadowMs);
                decodePass(ViewportTimestampPass::SceneMain, timings.sceneMainMs);
                decodePass(ViewportTimestampPass::Outline, timings.outlineMs);
                decodePass(ViewportTimestampPass::Ssao, timings.ssaoMs);
                decodePass(ViewportTimestampPass::Bloom, timings.bloomMs);
                decodePass(ViewportTimestampPass::Display, timings.displayMs);
                decodePass(ViewportTimestampPass::Fxaa, timings.fxaaMs);
                return timings;
            }

            /// @brief 离屏命令录制期间写入各 Pass 起止 GPU 时间戳并登记活跃掩码的轻量记录器。
            class ViewportTimestampRecorder
            {
            public:
                ViewportTimestampRecorder() noexcept = default;
                ViewportTimestampRecorder(VkCommandBuffer commandBuffer, VkQueryPool queryPool,
                                          uint32_t& activePassMask) noexcept
                    : commandBuffer_(commandBuffer), queryPool_(queryPool), activePassMask_(&activePassMask)
                {}

                bool isActive() const noexcept
                {
                    return commandBuffer_ != VK_NULL_HANDLE && queryPool_ != VK_NULL_HANDLE &&
                           activePassMask_ != nullptr;
                }

                void beginPass(ViewportTimestampPass pass) noexcept;
                void endPass(ViewportTimestampPass pass) noexcept;

            private:
                VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
                VkQueryPool queryPool_ = VK_NULL_HANDLE;
                uint32_t* activePassMask_ = nullptr;
            };

            /// @brief Pass 级 GPU 时间戳 RAII 作用域；记录器为空或未激活时静默无操作。
            class ScopedViewportPassTimestamp
            {
            public:
                ScopedViewportPassTimestamp(ViewportTimestampRecorder* recorder, ViewportTimestampPass pass) noexcept
                    : recorder_(recorder), pass_(pass)
                {
                    if (recorder_ != nullptr)
                        recorder_->beginPass(pass_);
                }

                ~ScopedViewportPassTimestamp() noexcept
                {
                    if (recorder_ != nullptr)
                        recorder_->endPass(pass_);
                }

                ScopedViewportPassTimestamp(const ScopedViewportPassTimestamp&) = delete;
                ScopedViewportPassTimestamp& operator=(const ScopedViewportPassTimestamp&) = delete;
                ScopedViewportPassTimestamp(ScopedViewportPassTimestamp&&) = delete;
                ScopedViewportPassTimestamp& operator=(ScopedViewportPassTimestamp&&) = delete;

            private:
                ViewportTimestampRecorder* recorder_ = nullptr;
                ViewportTimestampPass pass_;
            };

            /// @brief 离屏视口提交绑定的绘制计数与批次数输入。
            struct ViewportSampleInput
            {
                uint32_t sceneDrawCount = 0;
                uint32_t sceneDrawCallCount = 0;
                uint32_t shadowDrawCount = 0;
                uint32_t shadowDrawCallCount = 0;
            };

            /// @brief 帧槽 Fence 完成后读取到的离屏视口样本。
            struct CompletedViewportSample
            {
                std::optional<double> gpuTimeMs;
                ViewportPassTimings passTimings{};
                uint32_t sceneDrawCount = 0;
                uint32_t sceneDrawCallCount = 0;
                uint32_t shadowDrawCount = 0;
                uint32_t shadowDrawCallCount = 0;
            };

            class VulkanFrameScheduler
            {
            public:
                static constexpr uint32_t FRAME_COUNT = 2;

                explicit VulkanFrameScheduler(const VulkanDevice& device);
                ~VulkanFrameScheduler();

                VulkanFrameScheduler(const VulkanFrameScheduler&) = delete;
                VulkanFrameScheduler& operator=(const VulkanFrameScheduler&) = delete;

                void initializeSwapchainImages(uint32_t imageCount, VkExtent2D extent, VkFormat depthFormat);
                void waitForFrames();
                void waitForCurrentFrame();
                void waitForPresentation();
                uint32_t currentFrameIndex() const noexcept;
                bool supportsTimestamps() const noexcept;
                const std::optional<CompletedViewportSample>& lastCompletedViewportSample() const noexcept;
                uint64_t completedViewportSampleCount() const noexcept;
                /// @brief 返回各帧槽交换链深度附件显存分配字节数之和。
                uint64_t depthAttachmentsAllocationSize() const noexcept;
                bool renderAndPresent(
                    const VulkanSwapchain& swapchain, const VkClearColorValue& clearColor,
                    const std::function<void(VkCommandBuffer)>& recordScene,
                    std::span<const std::shared_ptr<void>> inFlightResources = {},
                    const std::function<void(VkCommandBuffer, ViewportTimestampRecorder*)>& beforeScene = {},
                    const ViewportSampleInput* viewportSample = nullptr);

            private:
                struct FrameSlot
                {
                    VkCommandPool commandPool = VK_NULL_HANDLE;
                    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
                    VkSemaphore imageAvailable = VK_NULL_HANDLE;
                    VkFence completionFence = VK_NULL_HANDLE;
                    VkQueryPool timestampPool = VK_NULL_HANDLE;
                    bool viewportStatsPending = false;
                    uint32_t pendingSceneDrawCount = 0;
                    uint32_t pendingSceneDrawCallCount = 0;
                    uint32_t pendingShadowDrawCount = 0;
                    uint32_t pendingShadowDrawCallCount = 0;
                    uint32_t pendingActivePassMask = 0;
                    std::vector<std::shared_ptr<void>> inFlightResources;
                    std::shared_ptr<VulkanImage> depthAttachment;
                };

                void consumeFrameViewportSample(FrameSlot& frame);
                void destroySwapchainSync() noexcept;
                const VulkanDevice& device_;
                bool supportsTimestamps_ = false;
                bool supportsPresentFence_ = false;
                std::optional<CompletedViewportSample> lastCompletedViewportSample_;
                uint64_t completedViewportSampleCount_ = 0;
                std::array<FrameSlot, FRAME_COUNT> frames_{};
                std::vector<VkSemaphore> presentReady_;
                std::vector<VkFence> presentFences_;
                std::vector<bool> presentPending_;
                std::vector<VkFence> imageOwners_;
                uint32_t frameIndex_ = 0;
            };
        }  // namespace Vulkan
    }  // namespace Render
}  // namespace Incubator
