#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <functional>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>
#include <span>
#include <type_traits>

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
                uint32_t instanceOffset = 0;  ///< 该绘制项在帧槽实例 SSBO 中的起始索引。
            };

            /// @brief 按实心或镂空、单面或双面索引与当前深度格式匹配的管线。
            using VulkanShadowPipelines = std::array<std::array<const VulkanPipeline*, 2>, 2>;

            class VulkanCommandList
            {
            public:
                static void record(
                    VkCommandBuffer commandBuffer, const VulkanSwapchain& swapchain, uint32_t imageIndex,
                    const VkClearColorValue& clearColor, VkImage depthImage, VkImageView depthView,
                    const std::function<void(VkCommandBuffer)>& recordScene,
                    const std::function<void(VkCommandBuffer, ViewportTimestampRecorder*)>& beforeScene = {},
                    VkQueryPool timestampPool = VK_NULL_HANDLE, uint32_t* activePassMask = nullptr);

                static void drawIndexed(VkCommandBuffer commandBuffer, const VulkanPipeline& pipeline,
                                        VkDescriptorSet frameSet, std::span<const VulkanDrawItem> draws);
                /// @brief 绑定光源帧参数并录制指定方向光级联或聚光灯层的深度绘制。
                static void drawShadow(VkCommandBuffer commandBuffer, VkDescriptorSet frameSet,
                                       std::span<const VulkanShadowDrawItem> draws,
                                       const VulkanShadowPipelines& pipelines, uint32_t shadowIndex);
            };
        }  // namespace Vulkan
    }  // namespace Render
}  // namespace Incubator
