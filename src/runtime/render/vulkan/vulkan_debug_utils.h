#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <type_traits>

#include "runtime/render/vulkan/vulkan_device.h"

namespace Incubator::Render::Vulkan
{
    /// @brief 将 dispatchable/non-dispatchable Vulkan 句柄统一转换为 uint64_t。
    template <typename Handle>
    inline uint64_t debugObjectHandle(Handle handle) noexcept
    {
        if constexpr (std::is_pointer_v<Handle>)
            return reinterpret_cast<uint64_t>(handle);
        else
            return static_cast<uint64_t>(handle);
    }

    /// @brief 直接通过已解析函数指针为 Vulkan 对象命名；指针或参数无效时静默无操作。
    inline void setObjectName(PFN_vkSetDebugUtilsObjectNameEXT setObjectNameFn, VkDevice device,
                              VkObjectType objectType, uint64_t handle, const char* name) noexcept
    {
        if (setObjectNameFn == nullptr || device == VK_NULL_HANDLE || handle == 0 || name == nullptr ||
            name[0] == '\0')
        {
            return;
        }
        VkDebugUtilsObjectNameInfoEXT nameInfo{};
        nameInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
        nameInfo.objectType = objectType;
        nameInfo.objectHandle = handle;
        nameInfo.pObjectName = name;
        (void)setObjectNameFn(device, &nameInfo);
    }

    /// @brief 为所属逻辑设备下的 Vulkan 对象设置调试名称；扩展不可用时静默无操作。
    inline void setObjectName(const VulkanDevice& device, VkObjectType objectType, uint64_t handle,
                              const char* name) noexcept
    {
        setObjectName(device.setDebugUtilsObjectName(), device.handle(), objectType, handle, name);
    }

    /// @brief 命令缓冲 RAII GPU 调试区域标记；函数指针缺失时构造和析构均无操作，保证严格配对。
    class ScopedCommandLabel
    {
    public:
        static constexpr std::array<float, 4> DEFAULT_COLOR{0.45f, 0.70f, 0.95f, 1.0f};
        static constexpr std::array<float, 4> SHADOW_COLOR{0.85f, 0.55f, 0.25f, 1.0f};
        static constexpr std::array<float, 4> SCENE_COLOR{0.35f, 0.75f, 0.45f, 1.0f};
        static constexpr std::array<float, 4> POSTPROCESS_COLOR{0.60f, 0.50f, 0.90f, 1.0f};
        static constexpr std::array<float, 4> UI_COLOR{0.30f, 0.75f, 0.85f, 1.0f};
        static constexpr std::array<float, 4> PRECOMPUTE_COLOR{0.80f, 0.70f, 0.30f, 1.0f};

        ScopedCommandLabel(PFN_vkCmdBeginDebugUtilsLabelEXT beginLabel, PFN_vkCmdEndDebugUtilsLabelEXT endLabel,
                           VkCommandBuffer commandBuffer, const char* labelName,
                           const std::array<float, 4>& color = DEFAULT_COLOR) noexcept
        {
            if (beginLabel == nullptr || endLabel == nullptr || commandBuffer == VK_NULL_HANDLE ||
                labelName == nullptr || labelName[0] == '\0')
            {
                return;
            }
            VkDebugUtilsLabelEXT labelInfo{};
            labelInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
            labelInfo.pLabelName = labelName;
            labelInfo.color[0] = color[0];
            labelInfo.color[1] = color[1];
            labelInfo.color[2] = color[2];
            labelInfo.color[3] = color[3];
            beginLabel(commandBuffer, &labelInfo);
            endLabel_ = endLabel;
            commandBuffer_ = commandBuffer;
        }

        ScopedCommandLabel(const VulkanDevice& device, VkCommandBuffer commandBuffer, const char* labelName,
                           const std::array<float, 4>& color = DEFAULT_COLOR) noexcept
            : ScopedCommandLabel(device.cmdBeginDebugUtilsLabel(), device.cmdEndDebugUtilsLabel(), commandBuffer,
                                 labelName, color)
        {}

        ~ScopedCommandLabel() noexcept
        {
            if (endLabel_ != nullptr)
                endLabel_(commandBuffer_);
        }

        ScopedCommandLabel(const ScopedCommandLabel&) = delete;
        ScopedCommandLabel& operator=(const ScopedCommandLabel&) = delete;
        ScopedCommandLabel(ScopedCommandLabel&&) = delete;
        ScopedCommandLabel& operator=(ScopedCommandLabel&&) = delete;

    private:
        PFN_vkCmdEndDebugUtilsLabelEXT endLabel_ = nullptr;
        VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    };
}  // namespace Incubator::Render::Vulkan
