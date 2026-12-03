#include "runtime/render/vulkan/vulkan_instance.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"

namespace Incubator
{
    namespace Render
    {
        namespace Vulkan
        {
            namespace
            {
                constexpr const char* VALIDATION_LAYER = "VK_LAYER_KHRONOS_validation";

                void checkVk(VkResult result, std::string_view operation)
                {
                    if (result != VK_SUCCESS)
                    {
                        throw Error::Exception(Error::Code::RENDER,
                                               fmt::format("{} failed with VkResult {}", operation,
                                                           static_cast<int>(result)));
                    }
                }

                template <typename Property, typename EnumerateFunction>
                std::vector<Property> enumerateProperties(EnumerateFunction enumerate, const char* operation)
                {
                    uint32_t count = 0;
                    checkVk(enumerate(&count, nullptr), operation);

                    std::vector<Property> properties(count);
                    if (count != 0)
                    {
                        checkVk(enumerate(&count, properties.data()), operation);
                        properties.resize(count);
                    }
                    return properties;
                }

                bool hasLayer(const std::vector<VkLayerProperties>& layers, const char* name)
                {
                    return std::any_of(layers.begin(), layers.end(), [name](const VkLayerProperties& layer) {
                        return std::string_view(layer.layerName) == name;
                    });
                }

                bool hasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name)
                {
                    return std::any_of(extensions.begin(), extensions.end(), [name](const VkExtensionProperties& ext) {
                        return std::string_view(ext.extensionName) == name;
                    });
                }

                VkBool32 VKAPI_CALL debugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                 VkDebugUtilsMessageTypeFlagsEXT,
                                                 const VkDebugUtilsMessengerCallbackDataEXT* callbackData, void*)
                {
                    const char* message = callbackData->pMessage ? callbackData->pMessage : "(no message)";
                    auto logger = Log::Registry::get("render.vulkan");
                    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0)
                    {
                        logger.error("{}", message);
                    }
                    else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0)
                    {
                        logger.warn("{}", message);
                    }
                    else
                    {
                        logger.debug("{}", message);
                    }
                    return VK_FALSE;
                }

                VkDebugUtilsMessengerCreateInfoEXT debugMessengerInfo()
                {
                    VkDebugUtilsMessengerCreateInfoEXT createInfo{};
                    createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
                    createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                                 VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
                    createInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                             VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                             VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
                    createInfo.pfnUserCallback = debugMessage;
                    return createInfo;
                }
            }  // namespace

            VulkanInstance::VulkanInstance(const std::vector<const char*>& requiredExtensions,
                                           ValidationMode validationMode)
            {
                uint32_t loaderVersion = VK_API_VERSION_1_0;
                checkVk(vkEnumerateInstanceVersion(&loaderVersion), "vkEnumerateInstanceVersion");
                if (loaderVersion < VK_API_VERSION_1_3)
                {
                    throw Error::Exception(Error::Code::RENDER,
                                           fmt::format("Vulkan 1.3 loader required; found {}.{}.{}",
                                                       VK_API_VERSION_MAJOR(loaderVersion),
                                                       VK_API_VERSION_MINOR(loaderVersion),
                                                       VK_API_VERSION_PATCH(loaderVersion)));
                }

                const auto availableExtensions = enumerateProperties<VkExtensionProperties>(
                    [](uint32_t* count, VkExtensionProperties* properties) {
                        return vkEnumerateInstanceExtensionProperties(nullptr, count, properties);
                    },
                    "vkEnumerateInstanceExtensionProperties");
                const auto availableLayers = enumerateProperties<VkLayerProperties>(
                    [](uint32_t* count, VkLayerProperties* properties) {
                        return vkEnumerateInstanceLayerProperties(count, properties);
                    },
                    "vkEnumerateInstanceLayerProperties");

                for (const char* extension : requiredExtensions)
                {
                    if (!hasExtension(availableExtensions, extension))
                    {
                        throw Error::Exception(Error::Code::RENDER,
                                               fmt::format("Required Vulkan instance extension is unavailable: {}",
                                                           extension));
                    }
                }

                const bool validationRequested = validationMode != ValidationMode::Disabled;
                const bool validationLayerAvailable = hasLayer(availableLayers, VALIDATION_LAYER);
                const bool debugUtilsAvailable = hasExtension(availableExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                const bool validationAvailable = validationLayerAvailable && debugUtilsAvailable;
                if (validationRequested && !validationAvailable)
                {
                    auto logger = Log::Registry::get("render.vulkan");
                    const std::string missing = !validationLayerAvailable ? VALIDATION_LAYER :
                                                                          VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
                    if (validationMode == ValidationMode::Required)
                    {
                        throw Error::Exception(Error::Code::RENDER,
                                               fmt::format("Required Vulkan validation component is unavailable: {}",
                                                           missing));
                    }
                    logger.warn("Vulkan validation requested but {} is unavailable; continuing without validation",
                                missing);
                }

                const bool enableValidation = validationRequested && validationAvailable;
                debugUtilsEnabled_ = debugUtilsAvailable;
                std::vector<const char*> enabledExtensions = requiredExtensions;
                const auto appendExtensionIfMissing = [&enabledExtensions](const char* extension) {
                    if (std::none_of(enabledExtensions.begin(), enabledExtensions.end(),
                                     [extension](const char* current) { return std::string_view(current) == extension; }))
                    {
                        enabledExtensions.push_back(extension);
                    }
                };
                // 只要实例支持 VK_EXT_debug_utils 即启用，以兼容未开 Validation 时的 RenderDoc 等外部抓帧工具。
                if (debugUtilsEnabled_)
                {
                    appendExtensionIfMissing(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                }
                else
                {
                    Log::Registry::get("render.vulkan")
                        .debug("Optional instance extension VK_EXT_debug_utils is unavailable; "
                               "debug labels and object names will be no-op");
                }

                // 仅当 surface_maintenance1 与其依赖扩展同时可用时启用，否则在设备与帧调度层自动回退。
                const bool hasSurfaceCaps2 =
                    hasExtension(availableExtensions, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
                const bool hasSurfaceMaintenance1 =
                    hasExtension(availableExtensions, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
                surfaceMaintenance1Enabled_ = hasSurfaceCaps2 && hasSurfaceMaintenance1;
                if (surfaceMaintenance1Enabled_)
                {
                    appendExtensionIfMissing(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
                    appendExtensionIfMissing(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
                }
                else
                {
                    Log::Registry::get("render.vulkan")
                        .debug("Optional instance extension VK_EXT_surface_maintenance1 is unavailable; "
                               "swapchain presentation will fall back without present fences");
                }

                std::vector<const char*> enabledLayers;
                if (enableValidation)
                {
                    enabledLayers.push_back(VALIDATION_LAYER);
                }

                VkApplicationInfo applicationInfo{};
                applicationInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
                applicationInfo.pApplicationName = "Incubator";
                applicationInfo.applicationVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
                applicationInfo.pEngineName = "IncubatorRuntime";
                applicationInfo.engineVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
                applicationInfo.apiVersion = VK_API_VERSION_1_3;

                VkDebugUtilsMessengerCreateInfoEXT debugInfo = debugMessengerInfo();
                VkInstanceCreateInfo createInfo{};
                createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
                createInfo.pApplicationInfo = &applicationInfo;
                createInfo.enabledExtensionCount = static_cast<uint32_t>(enabledExtensions.size());
                createInfo.ppEnabledExtensionNames = enabledExtensions.data();
                createInfo.enabledLayerCount = static_cast<uint32_t>(enabledLayers.size());
                createInfo.ppEnabledLayerNames = enabledLayers.data();
                createInfo.pNext = enableValidation ? &debugInfo : nullptr;

                checkVk(vkCreateInstance(&createInfo, nullptr, &instance_), "vkCreateInstance");

                if (enableValidation)
                {
                    const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                        vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
                    if (createMessenger == nullptr)
                    {
                        vkDestroyInstance(instance_, nullptr);
                        instance_ = VK_NULL_HANDLE;
                        throw Error::Exception(Error::Code::RENDER,
                                               "vkCreateDebugUtilsMessengerEXT is unavailable");
                    }

                    const VkResult result = createMessenger(instance_, &debugInfo, nullptr, &debugMessenger_);
                    if (result != VK_SUCCESS)
                    {
                        vkDestroyInstance(instance_, nullptr);
                        instance_ = VK_NULL_HANDLE;
                        checkVk(result, "vkCreateDebugUtilsMessengerEXT");
                    }
                }

                if (debugUtilsEnabled_)
                {
                    cmdBeginDebugUtilsLabel_ = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(
                        vkGetInstanceProcAddr(instance_, "vkCmdBeginDebugUtilsLabelEXT"));
                    cmdEndDebugUtilsLabel_ = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(
                        vkGetInstanceProcAddr(instance_, "vkCmdEndDebugUtilsLabelEXT"));
                    setDebugUtilsObjectName_ = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(
                        vkGetInstanceProcAddr(instance_, "vkSetDebugUtilsObjectNameEXT"));
                }

                Log::Registry::get("render.vulkan").info(
                    "Created Vulkan 1.3 instance (validation: {}, debugUtils: {}, surfaceMaintenance1: {})",
                    enableValidation ? "enabled" : "disabled", debugUtilsEnabled_ ? "enabled" : "disabled",
                    surfaceMaintenance1Enabled_ ? "enabled" : "disabled");
                Log::Registry::get("render.vulkan").debug(
                    "Instance setup: loader {}.{}.{}, {} enabled extensions, {} enabled layers",
                    VK_API_VERSION_MAJOR(loaderVersion), VK_API_VERSION_MINOR(loaderVersion),
                    VK_API_VERSION_PATCH(loaderVersion), enabledExtensions.size(), enabledLayers.size());
            }

            VulkanInstance::~VulkanInstance()
            {
                if (debugMessenger_ != VK_NULL_HANDLE)
                {
                    const auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                        vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
                    if (destroyMessenger != nullptr)
                    {
                        destroyMessenger(instance_, debugMessenger_, nullptr);
                    }
                }
                if (instance_ != VK_NULL_HANDLE)
                {
                    vkDestroyInstance(instance_, nullptr);
                }
            }

            VkInstance VulkanInstance::handle() const noexcept
            {
                return instance_;
            }

            bool VulkanInstance::validationEnabled() const noexcept
            {
                return debugMessenger_ != VK_NULL_HANDLE;
            }

            bool VulkanInstance::debugUtilsEnabled() const noexcept
            {
                return debugUtilsEnabled_;
            }

            bool VulkanInstance::surfaceMaintenance1Enabled() const noexcept
            {
                return surfaceMaintenance1Enabled_;
            }

            PFN_vkCmdBeginDebugUtilsLabelEXT VulkanInstance::cmdBeginDebugUtilsLabel() const noexcept
            {
                return cmdBeginDebugUtilsLabel_;
            }

            PFN_vkCmdEndDebugUtilsLabelEXT VulkanInstance::cmdEndDebugUtilsLabel() const noexcept
            {
                return cmdEndDebugUtilsLabel_;
            }

            PFN_vkSetDebugUtilsObjectNameEXT VulkanInstance::setDebugUtilsObjectName() const noexcept
            {
                return setDebugUtilsObjectName_;
            }
        }  // namespace Vulkan
    }  // namespace Render
}  // namespace Incubator
