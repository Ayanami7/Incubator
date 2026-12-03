#pragma once

#include <vulkan/vulkan.h>

#include <vector>

namespace Incubator
{
    namespace Render
    {
        namespace Vulkan
        {
            enum class ValidationMode
            {
                Disabled,
                Optional,
                Required
            };

            class VulkanInstance
            {
            public:
                VulkanInstance(const std::vector<const char*>& requiredExtensions, ValidationMode validationMode);
                ~VulkanInstance();

                VulkanInstance(const VulkanInstance&) = delete;
                VulkanInstance& operator=(const VulkanInstance&) = delete;

                VkInstance handle() const noexcept;
                bool validationEnabled() const noexcept;
                /// @brief 判断实例是否已启用 VK_EXT_debug_utils 扩展。
                bool debugUtilsEnabled() const noexcept;
                /// @brief 判断实例是否已启用 VK_KHR_get_surface_capabilities2 与 VK_EXT_surface_maintenance1。
                bool surfaceMaintenance1Enabled() const noexcept;

                /// @brief 返回已缓存的 vkCmdBeginDebugUtilsLabelEXT 函数指针（扩展未启用时为空）。
                PFN_vkCmdBeginDebugUtilsLabelEXT cmdBeginDebugUtilsLabel() const noexcept;
                /// @brief 返回已缓存的 vkCmdEndDebugUtilsLabelEXT 函数指针（扩展未启用时为空）。
                PFN_vkCmdEndDebugUtilsLabelEXT cmdEndDebugUtilsLabel() const noexcept;
                /// @brief 返回已缓存的 vkSetDebugUtilsObjectNameEXT 函数指针（扩展未启用时为空）。
                PFN_vkSetDebugUtilsObjectNameEXT setDebugUtilsObjectName() const noexcept;

            private:
                VkInstance instance_ = VK_NULL_HANDLE;
                VkDebugUtilsMessengerEXT debugMessenger_ = VK_NULL_HANDLE;
                bool debugUtilsEnabled_ = false;
                bool surfaceMaintenance1Enabled_ = false;
                PFN_vkCmdBeginDebugUtilsLabelEXT cmdBeginDebugUtilsLabel_ = nullptr;
                PFN_vkCmdEndDebugUtilsLabelEXT cmdEndDebugUtilsLabel_ = nullptr;
                PFN_vkSetDebugUtilsObjectNameEXT setDebugUtilsObjectName_ = nullptr;
            };
        }  // namespace Vulkan
    }  // namespace Render
}  // namespace Incubator
