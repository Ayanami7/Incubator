#include "runtime/render/integration/imgui_renderer.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <exception>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/platform/window/window.h"
#include "runtime/render/detail/imgui_vulkan_access.h"
#include "runtime/render/vulkan/vulkan_frame_scheduler.h"

namespace Incubator
{
    namespace Render
    {
        namespace Integration
        {
            struct ImGuiRenderer::Impl
            {
                struct SceneBinding
                {
                    VkImageView image = VK_NULL_HANDLE;
                    VkDescriptorSet set = VK_NULL_HANDLE;
                };

                static constexpr size_t SCENE_OUTPUT_MODE_COUNT = 2;  // 0: 原 LDR 输出，1: FXAA 输出。

                explicit Impl(Window::Window& window) : window_(window)
                {
                    IMGUI_CHECKVERSION();
                    ImGui::CreateContext();
                    contextCreated_ = true;
                    ImGuiIO& io = ImGui::GetIO();
                    io.IniFilename = nullptr;
                    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
                    // 只使用主窗口，不启用多视口。
                    io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
                    try
                    {
                        auto fileIO = FileIO::createPlatformFileIO();
                        fontData_ = readFont(*fileIO, "assets/fonts/NotoSansSC-Regular.otf");
                        iconFontData_ = readFont(*fileIO, "assets/fonts/lucide.ttf", true);
                        updateDpi();
                        auto* glfwWindow = static_cast<GLFWwindow*>(window_.getNativeHandle());
                        if (!glfwWindow || !ImGui_ImplGlfw_InitForVulkan(glfwWindow, true))
                            throw Error::Exception(Error::Code::RENDER, "Failed to initialize ImGui GLFW backend");
                        glfwInitialized_ = true;
                    }
                    catch (...)
                    {
                        ImGui::DestroyContext();
                        contextCreated_ = false;
                        throw;
                    }
                }

                ~Impl()
                {
                    shutdownVulkan();
                    if (sceneSampler_)
                        vkDestroySampler(descriptorDevice_, sceneSampler_, nullptr);
                    if (descriptorPool_)
                        vkDestroyDescriptorPool(descriptorDevice_, descriptorPool_, nullptr);
                    if (glfwInitialized_)
                        ImGui_ImplGlfw_Shutdown();
                    if (contextCreated_)
                        ImGui::DestroyContext();
                }

                void applyStyle(float contentScale, float framebufferScale)
                {
                    // 每次从相同的 1x 基础样式出发再按当前 DPI 缩放，避免 DPI 往返累积误差或覆盖自定义主题。
                    ImGuiStyle& style = ImGui::GetStyle();
                    style = ImGuiStyle{};
                    if (styleCallback_)
                    {
                        styleCallback_();
                    }
                    else
                    {
                        ImGui::StyleColorsDark(&style);
                        // 统一蓝色强调选中、悬停及停靠状态，按基础样式随 DPI 重算。
                        style.Colors[ImGuiCol_Header] = {0.16f, 0.32f, 0.46f, 1};
                        style.Colors[ImGuiCol_HeaderHovered] = {0.2f, 0.45f, 0.65f, 1};
                        style.Colors[ImGuiCol_HeaderActive] = {0.22f, 0.52f, 0.76f, 1};
                        style.Colors[ImGuiCol_DockingPreview] = {0.22f, 0.52f, 0.76f, 0.7f};
                        style.WindowPadding = {12, 12};
                        style.FramePadding = {8, 6};
                        style.ItemSpacing = {8, 8};
                        style.ItemInnerSpacing = {6, 4};
                        style.ScrollbarSize = 16;
                        style.WindowRounding = 4;
                        style.FrameRounding = 3;
                        style.GrabRounding = 3;
                    }
                    style.ScaleAllSizes(contentScale / framebufferScale);
                }

                static std::vector<uint8_t> readFont(FileIO::FileIO& fileIO, const char* path, bool icon = false)
                {
                    try
                    {
                        auto file = fileIO.open(path, FileIO::OpenMode::Read);
                        const auto size = file ? file->size() : 0;
                        if (size <= 100 || size > std::numeric_limits<int>::max())
                            throw Error::Exception(Error::Code::IO, "Invalid UI font size");
                        std::vector<uint8_t> bytes(static_cast<size_t>(size));
                        size_t offset = 0;
                        while (offset < bytes.size())
                        {
                            const auto count = file->read(std::span(bytes).subspan(offset));
                            if (!count)
                                throw Error::Exception(Error::Code::IO, "Incomplete UI font read");
                            offset += count;
                        }
                        if (icon && !validIconFont(bytes))
                            throw Error::Exception(Error::Code::IO, "Invalid Lucide TrueType font");
                        return bytes;
                    }
                    catch (const std::exception& error)
                    {
                        Log::Registry::get("render").warn("Cannot load UI font '{}', falling back to {}: {}",
                                                         path, icon ? "text labels" : "ImGui default font",
                                                         error.what());
                        return {};
                    }
                }

                static bool validIconFont(std::span<const uint8_t> bytes)
                {
                    // ImGui 的字体解析器依赖有效的 TrueType 表目录，先排除错误文件与截断文件。
                    const auto read32 = [&](size_t offset) {
                        return (uint32_t(bytes[offset]) << 24) | (uint32_t(bytes[offset + 1]) << 16) |
                               (uint32_t(bytes[offset + 2]) << 8) | bytes[offset + 3];
                    };
                    if (read32(0) != 0x00010000)
                        return false;
                    const size_t tableCount = read32(4) >> 16;
                    if (12 + tableCount * 16 > bytes.size())
                        return false;
                    constexpr std::array required{0x636d6170u, 0x68656164u, 0x68686561u,
                                                  0x686d7478u, 0x676c7966u, 0x6c6f6361u};
                    std::array<bool, required.size()> present{};
                    for (size_t i = 0; i < tableCount; ++i)
                    {
                        const size_t entry = 12 + 16 * i;
                        const auto offset = read32(entry + 8);
                        const auto length = read32(entry + 12);
                        if (offset > bytes.size() || length > bytes.size() - offset)
                            return false;
                        const auto table = std::ranges::find(required, read32(entry));
                        if (table != required.end() && length != 0)
                            present[table - required.begin()] = true;
                    }
                    return std::ranges::all_of(present, [](bool found) { return found; });
                }

                bool buildMainFont(ImGuiIO& io, float contentScale)
                {
                    ImFontConfig textConfig;
                    textConfig.FontDataOwnedByAtlas = false;
                    io.FontDefault = io.Fonts->AddFontFromMemoryTTF(
                        fontData_.data(), static_cast<int>(fontData_.size()), 18.0f * contentScale, &textConfig,
                        io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
                    if (io.FontDefault && !iconFontData_.empty())
                    {
                        // 范围与随仓库部署的 Lucide 0.563.0 字体一致。
                        static constexpr ImWchar ICON_RANGES[]{0xE038, 0xE6BB, 0};
                        ImFontConfig iconConfig;
                        iconConfig.FontDataOwnedByAtlas = false;
                        iconConfig.MergeMode = true;
                        iconConfig.PixelSnapH = true;
                        iconConfig.GlyphMinAdvanceX = 16.0f * contentScale;
                        iconConfig.GlyphOffset.y = 2.0f * contentScale;
                        io.Fonts->AddFontFromMemoryTTF(iconFontData_.data(), static_cast<int>(iconFontData_.size()),
                                                       15.0f * contentScale, &iconConfig, ICON_RANGES);
                    }
                    return io.FontDefault && io.Fonts->Build();
                }

                void updateDpi()
                {
                    const float contentScale = window_.getContentScale();
                    int width, height, framebufferWidth, framebufferHeight;
                    window_.getWindowSize(width, height);
                    window_.getFramebufferSize(framebufferWidth, framebufferHeight);
                    const float framebufferScale = height > 0 && framebufferHeight > 0
                                                       ? float(framebufferHeight) / float(height)
                                                       : 1.0f;
                    if (contentScale == contentScale_ && framebufferScale == framebufferScale_)
                        return;

                    // 在 NewFrame 之前等待旧字体的所有 GPU 使用结束，不使本轮绘制数据失效。
                    if (vulkanInitialized_ && vkDeviceWaitIdle(device_) != VK_SUCCESS)
                        throw Error::Exception(Error::Code::RENDER, "Failed to wait before UI font rebuild");
                    auto& io = ImGui::GetIO();
                    io.Fonts->Clear();
                    if (!fontData_.empty() && !buildMainFont(io, contentScale))
                    {
                        io.Fonts->Clear();
                        if (!iconFontData_.empty())
                        {
                            iconFontData_.clear();
                            Log::Registry::get("render").warn(
                                "Failed to merge UI font 'assets/fonts/lucide.ttf', falling back to text labels");
                        }
                        if (!buildMainFont(io, contentScale))
                        {
                            fontData_.clear();
                            io.Fonts->Clear();
                            Log::Registry::get("render").warn(
                                "Failed to build UI font 'assets/fonts/NotoSansSC-Regular.otf', "
                                "falling back to ImGui default font");
                        }
                    }
                    if (fontData_.empty())
                    {
                        ImFontConfig fallbackConfig;
                        fallbackConfig.SizePixels = std::max(1.0f, 13.0f * contentScale);
                        io.FontDefault = io.Fonts->AddFontDefault(&fallbackConfig);
                        if (!io.FontDefault || !io.Fonts->Build())
                            throw Error::Exception(Error::Code::RENDER, "Failed to build UI font atlas");
                    }
                    io.FontGlobalScale = 1.0f / framebufferScale;

                    applyStyle(contentScale, framebufferScale);
                    if (vulkanInitialized_ && !ImGui_ImplVulkan_CreateFontsTexture())
                        throw Error::Exception(Error::Code::RENDER, "Failed to upload rebuilt UI font texture");
                    contentScale_ = contentScale;
                    framebufferScale_ = framebufferScale;
                    Log::Registry::get("render").info("UI font rebuilt: DPI {}, framebuffer scale {}, atlas {}x{}",
                                                     contentScale, framebufferScale, io.Fonts->TexWidth,
                                                     io.Fonts->TexHeight);
                }

                void initializeVulkan(VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device,
                                      uint32_t queueFamily, VkQueue queue, VkFormat colorFormat, VkFormat depthFormat,
                                      uint32_t imageCount)
                {
                    if (imageCount < 2)
                        throw Error::Exception(Error::Code::RENDER,
                                               fmt::format("The ImGui Vulkan backend requires at least two swapchain "
                                                           "images; received {}",
                                                           imageCount));
                    if (vulkanInitialized_ && instance_ == instance && physicalDevice_ == physicalDevice &&
                        device_ == device && colorFormat_ == colorFormat && depthFormat_ == depthFormat &&
                        imageCount_ == imageCount)
                        return;
                    shutdownVulkan();

                    instance_ = instance;
                    physicalDevice_ = physicalDevice;
                    device_ = device;
                    queueFamily_ = queueFamily;
                    queue_ = queue;
                    colorFormat_ = colorFormat;
                    depthFormat_ = depthFormat;
                    imageCount_ = imageCount;

                    ImGui_ImplVulkan_InitInfo info{};
                    info.ApiVersion = VK_API_VERSION_1_3;
                    info.Instance = instance_;
                    info.PhysicalDevice = physicalDevice_;
                    info.Device = device_;
                    info.QueueFamily = queueFamily_;
                    info.Queue = queue_;
                    // 池与纹理采样器跨交换链重建保留，普通 UI 纹理标识仍可使用。
                    if (!descriptorPool_)
                    {
                        constexpr uint32_t DESCRIPTOR_COUNT = 256;
                        const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, DESCRIPTOR_COUNT};
                        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                        poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
                        poolInfo.maxSets = DESCRIPTOR_COUNT;
                        poolInfo.poolSizeCount = 1;
                        poolInfo.pPoolSizes = &poolSize;
                        if (vkCreateDescriptorPool(device_, &poolInfo, nullptr, &descriptorPool_) != VK_SUCCESS)
                            throw Error::Exception(Error::Code::RENDER, "Cannot create UI descriptor pool");
                        descriptorDevice_ = device_;
                    }
                    info.DescriptorPool = descriptorPool_;
                    info.CheckVkResultFn = [](VkResult result) {
                        if (result < VK_SUCCESS)
                            throw Error::Exception(Error::Code::RENDER, fmt::format("ImGui Vulkan error {}", int(result)));
                    };
                    info.MinImageCount = 2;
                    info.ImageCount = imageCount_;
                    info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
                    info.UseDynamicRendering = true;
                    info.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
                    info.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
                    info.PipelineRenderingCreateInfo.pColorAttachmentFormats = &colorFormat_;
                    info.PipelineRenderingCreateInfo.depthAttachmentFormat = depthFormat_;
                    try
                    {
                        if (!ImGui_ImplVulkan_Init(&info))
                            throw Error::Exception(Error::Code::RENDER, "Failed to initialize ImGui Vulkan backend");
                        vulkanInitialized_ = true;
                        if (!ImGui_ImplVulkan_CreateFontsTexture())
                            throw Error::Exception(Error::Code::RENDER, "Failed to upload ImGui font texture");
                    }
                    catch (...)
                    {
                        vulkanInitialized_ = ImGui::GetIO().BackendRendererUserData != nullptr;
                        shutdownVulkan();
                        throw;
                    }
                    Log::Registry::get("render").debug(
                        "Initialized ImGui Vulkan backend: {} images, color format {}, depth format {}, queue family {}",
                        imageCount_, static_cast<int>(colorFormat_), static_cast<int>(depthFormat_), queueFamily_);
                }

                uint64_t sceneImage(uint32_t slot, VkImageView image, bool fxaa)
                {
                    if (!vulkanInitialized_ || slot >= sceneBindings_.size() || !image)
                        throw Error::Exception(Error::Code::RENDER, "Invalid UI scene image");
                    auto& binding = sceneBindings_[slot][fxaa ? 1u : 0u];
                    if (binding.image != image)
                    {
                        if (binding.set)
                            ImGui_ImplVulkan_RemoveTexture(binding.set);
                        binding = {};
                        binding.set = textureDescriptor(image);
                        binding.image = image;
                    }
                    return reinterpret_cast<uint64_t>(binding.set);
                }

                VkDescriptorSet textureDescriptor(VkImageView image)
                {
                    if (!vulkanInitialized_ || !image)
                        throw Error::Exception(Error::Code::RENDER, "Invalid UI texture image");
                    if (!sceneSampler_)
                    {
                        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
                        info.magFilter = info.minFilter = VK_FILTER_LINEAR;
                        info.addressModeU = info.addressModeV = info.addressModeW =
                            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                        if (vkCreateSampler(device_, &info, nullptr, &sceneSampler_) != VK_SUCCESS)
                            throw Error::Exception(Error::Code::RENDER, "Cannot create UI image sampler");
                    }
                    return ImGui_ImplVulkan_AddTexture(sceneSampler_, image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                }

                void unregisterTexture(VkDescriptorSet set) noexcept
                {
                    if (vulkanInitialized_)
                        ImGui_ImplVulkan_RemoveTexture(set);
                    else
                        vkFreeDescriptorSets(descriptorDevice_, descriptorPool_, 1, &set);
                }

                void releaseSceneImage(uint32_t slot)
                {
                    for (auto& binding : sceneBindings_.at(slot))
                    {
                        if (binding.set)
                            ImGui_ImplVulkan_RemoveTexture(binding.set);
                        binding = {};
                    }
                }

                void shutdownVulkan() noexcept
                {
                    if (vulkanInitialized_)
                    {
                        const VkResult idleResult = vkDeviceWaitIdle(device_);
                        if (idleResult != VK_SUCCESS)
                            Log::Registry::get("render").error("vkDeviceWaitIdle before ImGui shutdown failed: {}",
                                                                 static_cast<int>(idleResult));
                        for (uint32_t slot = 0; slot < sceneBindings_.size(); ++slot)
                            releaseSceneImage(slot);
                        ImGui_ImplVulkan_Shutdown();
                    }
                    vulkanInitialized_ = false;
                    instance_ = VK_NULL_HANDLE;
                    physicalDevice_ = VK_NULL_HANDLE;
                    device_ = VK_NULL_HANDLE;
                    queueFamily_ = VK_QUEUE_FAMILY_IGNORED;
                    queue_ = VK_NULL_HANDLE;
                    colorFormat_ = VK_FORMAT_UNDEFINED;
                    depthFormat_ = VK_FORMAT_UNDEFINED;
                    imageCount_ = 0;
                }

                std::array<std::array<SceneBinding, SCENE_OUTPUT_MODE_COUNT>,
                           Vulkan::VulkanFrameScheduler::FRAME_COUNT>
                    sceneBindings_{};
                VkSampler sceneSampler_ = VK_NULL_HANDLE;
                VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
                VkDevice descriptorDevice_ = VK_NULL_HANDLE;
                Window::Window& window_;
                std::function<void()> styleCallback_;
                std::vector<uint8_t> fontData_;
                std::vector<uint8_t> iconFontData_;
                float contentScale_ = 0;
                float framebufferScale_ = 0;
                VkInstance instance_ = VK_NULL_HANDLE;
                VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
                VkDevice device_ = VK_NULL_HANDLE;
                uint32_t queueFamily_ = VK_QUEUE_FAMILY_IGNORED;
                VkQueue queue_ = VK_NULL_HANDLE;
                VkFormat colorFormat_ = VK_FORMAT_UNDEFINED;
                VkFormat depthFormat_ = VK_FORMAT_UNDEFINED;
                uint32_t imageCount_ = 0;
                bool contextCreated_ = false;
                bool glfwInitialized_ = false;
                bool vulkanInitialized_ = false;
            };

            ImGuiRenderer::ImGuiRenderer(Window::Window& window) : impl_(std::make_unique<Impl>(window)) {}

            ImGuiRenderer::~ImGuiRenderer() = default;

            void ImGuiRenderer::setStyleCallback(std::function<void()> callback)
            {
                impl_->styleCallback_ = std::move(callback);
                if (impl_->contextCreated_ && impl_->contentScale_ > 0.0f && impl_->framebufferScale_ > 0.0f)
                    impl_->applyStyle(impl_->contentScale_, impl_->framebufferScale_);
            }

            void ImGuiRenderer::beginFrame()
            {
                ImGui_ImplGlfw_NewFrame();
                impl_->updateDpi();
                ImGui_ImplVulkan_NewFrame();
                ImGui::NewFrame();
            }

            void ImGuiRenderer::releaseSceneImage(uint32_t slot)
            {
                impl_->releaseSceneImage(slot);
            }

            void ImGuiRenderer::endFrame()
            {
                ImGui::Render();
            }

            void* ImGuiRenderer::drawData() const noexcept
            {
                return ImGui::GetDrawData();
            }

            void ImGuiRenderer::recordDrawData(void* drawData, void* nativeCommandBuffer) const
            {
                if (drawData && nativeCommandBuffer && impl_->vulkanInitialized_)
                {
                    ImGui_ImplVulkan_RenderDrawData(static_cast<ImDrawData*>(drawData),
                                                    static_cast<VkCommandBuffer>(nativeCommandBuffer));
                }
            }
        }  // namespace Integration

        namespace Detail
        {
            void ImGuiVulkanAccess::initializeVulkan(Integration::ImGuiRenderer& imgui, VkInstance instance,
                                                     VkPhysicalDevice physicalDevice, VkDevice device,
                                                     uint32_t queueFamily, VkQueue queue, VkFormat colorFormat,
                                                     VkFormat depthFormat, uint32_t imageCount)
            {
                imgui.impl_->initializeVulkan(instance, physicalDevice, device, queueFamily, queue, colorFormat,
                                              depthFormat, imageCount);
            }

            uint64_t ImGuiVulkanAccess::sceneImage(Integration::ImGuiRenderer& imgui, uint32_t slot, VkImageView image,
                                                   bool fxaa)
            {
                return imgui.impl_->sceneImage(slot, image, fxaa);
            }

            uint64_t ImGuiVulkanAccess::registerTexture(Integration::ImGuiRenderer& imgui, VkImageView image)
            {
                return reinterpret_cast<uint64_t>(imgui.impl_->textureDescriptor(image));
            }

            void ImGuiVulkanAccess::unregisterTexture(Integration::ImGuiRenderer& imgui, uint64_t textureId) noexcept
            {
                imgui.impl_->unregisterTexture(reinterpret_cast<VkDescriptorSet>(textureId));
            }
        }  // namespace Detail
    }      // namespace Render
}  // namespace Incubator
