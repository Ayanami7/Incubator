#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

#include "runtime/core/math/aabb.h"

namespace Incubator
{
    namespace Render
    {
        namespace Vulkan
        {
            class ViewportTimestampRecorder;
            class VulkanPipeline;
            class VulkanSwapchain;

            /// @brief 与顶点 Shader 的 ObjectInstance 对齐的逐物体实例数据。
            struct alignas(16) VulkanObjectData
            {
                glm::mat4 model;
                glm::vec4 normalColumns[3];  ///< 逆转置矩阵的列；每列按 16 字节对齐，w 为零。
                glm::vec4 tangentParams;     ///< x 为模型线性矩阵行列式符号（±1，无效时为 0），其余为零。
            };
            static_assert(std::is_standard_layout_v<VulkanObjectData>);
            static_assert(offsetof(VulkanObjectData, model) == 0);
            static_assert(offsetof(VulkanObjectData, normalColumns) == 64);
            static_assert(offsetof(VulkanObjectData, tangentParams) == 112);
            static_assert(sizeof(glm::vec4) == 16);
            static_assert(alignof(VulkanObjectData) == 16);
            static_assert(sizeof(VulkanObjectData) == 128);
            static_assert(sizeof(VulkanObjectData) <= 128);

            /// @brief 与深度阴影顶点 Shader 的 ShadowPushConstants 对齐的逐层级推送常量。
            struct alignas(16) VulkanShadowPushConstants
            {
                glm::uvec4 cascadeParams{};  ///< x 为方向光级联索引或聚光灯阴影层索引，其余为零。
            };
            static_assert(std::is_standard_layout_v<VulkanShadowPushConstants>);
            static_assert(offsetof(VulkanShadowPushConstants, cascadeParams) == 0);
            static_assert(sizeof(VulkanShadowPushConstants) == 16);

            struct VulkanDrawItem
            {
                VkBuffer vertexBuffer;
                VkBuffer indexBuffer;
                uint32_t indexCount;
                VkDescriptorSet materialSet;
                VulkanObjectData object;
                const VulkanPipeline* pipeline = nullptr;  ///< 指定该绘制项所用的管线变体。
                VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
                bool alphaBlend = false;
                uint32_t instanceOffset = 0;  ///< 该绘制项在帧槽实例 SSBO 中的起始索引。
            };

            /// @brief 深度绘制借用网格和模型矩阵，镂空变体还借用材质描述符集。
            struct VulkanShadowDrawItem
            {
                VkBuffer vertexBuffer;
                VkBuffer indexBuffer;
                uint32_t indexCount;
                glm::mat4 model;
                VkDescriptorSet materialSet;
                bool doubleSided;
                VkFrontFace frontFace;
                uint32_t instanceOffset = 0;          ///< 该绘制项在帧槽实例 SSBO 中的起始索引。
                std::optional<Math::Aabb> worldBounds{};  ///< 阴影投射物世界空间包围盒；不可用时保守保留。
            };

            /// @brief 按实心或镂空、单面或双面索引与当前深度格式匹配的管线。
            using VulkanShadowPipelines = std::array<std::array<const VulkanPipeline*, 2>, 2>;

            /// @brief 描述连续同状态绘制项合并后的单次多实例 vkCmdDrawIndexed 批次。
            struct DrawBatchRange
            {
                uint32_t drawStart = 0;      ///< 输入绘制切片中的起始索引。
                uint32_t drawCount = 0;      ///< 合批实例数量（即 vkCmdDrawIndexed 的 instanceCount）。
                uint32_t firstInstance = 0;  ///< 该批次在帧槽实例 SSBO 中的起始实例偏移。
            };

            /// @brief 将主场景不透明/镂空绘制项按渲染状态稳定排序，严格保留半透明项原深度顺序。
            void sortSceneDraws(std::span<VulkanDrawItem> draws);

            /// @brief 将阴影绘制项按镂空、双面、正面朝向与网格缓冲状态稳定排序。
            void sortShadowDraws(std::span<VulkanShadowDrawItem> draws);

            /// @brief 扫描已排列的主场景绘制列表，生成可多实例合并的连续同状态批次区间。
            std::vector<DrawBatchRange> buildSceneDrawBatches(std::span<const VulkanDrawItem> draws,
                                                              const VulkanPipeline* defaultPipeline = nullptr);

            /// @brief 扫描已排列的阴影绘制列表，生成可多实例合并的连续同状态批次区间。
            std::vector<DrawBatchRange> buildShadowDrawBatches(std::span<const VulkanShadowDrawItem> draws);

            class VulkanCommandList
            {
            public:
                static void record(
                    VkCommandBuffer commandBuffer, const VulkanSwapchain& swapchain, uint32_t imageIndex,
                    const VkClearColorValue& clearColor, VkImage depthImage, VkImageView depthView,
                    const std::function<void(VkCommandBuffer)>& recordScene,
                    const std::function<void(VkCommandBuffer, ViewportTimestampRecorder*)>& beforeScene = {},
                    VkQueryPool timestampPool = VK_NULL_HANDLE, uint32_t* activePassMask = nullptr);

                /// @brief 去重绑定并按连续多实例批次录制主场景网格绘制，返回实际发出的 Draw Call 批次数。
                static uint32_t drawIndexed(VkCommandBuffer commandBuffer, const VulkanPipeline& pipeline,
                                            VkDescriptorSet frameSet, std::span<const VulkanDrawItem> draws);
                /// @brief 绑定光源帧参数并去重录制指定方向光级联或聚光灯层的深度绘制，返回实际批次数。
                static uint32_t drawShadow(VkCommandBuffer commandBuffer, VkDescriptorSet frameSet,
                                           std::span<const VulkanShadowDrawItem> draws,
                                           const VulkanShadowPipelines& pipelines, uint32_t shadowIndex);
            };
        }  // namespace Vulkan
    }  // namespace Render
}  // namespace Incubator
