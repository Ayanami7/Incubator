#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>

namespace Incubator::Render
{
    namespace Integration
    {
        class ImGuiRenderer;
    }

    namespace Detail
    {
        /// @brief Renderer 内部对 ImGui Vulkan 后端初始化与场景纹理绑定的窄访问入口。
        struct ImGuiVulkanAccess
        {
            static void initializeVulkan(Integration::ImGuiRenderer& imgui, VkInstance instance,
                                         VkPhysicalDevice physicalDevice, VkDevice device, uint32_t queueFamily,
                                         VkQueue queue, VkFormat colorFormat, VkFormat depthFormat,
                                         uint32_t imageCount);
            static uint64_t sceneImage(Integration::ImGuiRenderer& imgui, uint32_t slot, VkImageView image,
                                       bool fxaa = false);
            static uint64_t registerTexture(Integration::ImGuiRenderer& imgui, VkImageView image);
            static void unregisterTexture(Integration::ImGuiRenderer& imgui, uint64_t textureId) noexcept;
        };
    }  // namespace Detail
}  // namespace Incubator::Render
