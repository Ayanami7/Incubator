#include "runtime/render/vulkan/vulkan_scene_target.h"

#include <algorithm>
#include <array>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/render/vulkan/vulkan_debug_utils.h"
#include "runtime/render/vulkan/vulkan_device.h"
#include "runtime/render/vulkan/vulkan_frame_scheduler.h"

namespace Incubator::Render::Vulkan
{
    namespace
    {
        constexpr auto DEPTH_STAGES =
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;

        template <size_t N>
        void writeSamplerSet(VkDevice device, const VulkanDisplayPass& pass, VkDescriptorSet set,
                             const std::array<const VulkanImage*, N>& images)
        {
            std::array<VkDescriptorImageInfo, N> infos{};
            std::array<VkWriteDescriptorSet, N> writes{};
            for (size_t index = 0; index < images.size(); ++index)
            {
                infos[index] = {pass.sampler(), images[index]->view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                writes[index] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, uint32_t(index), 0, 1,
                                 VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &infos[index], nullptr, nullptr};
            }
            vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
        }

        template <typename Params>
        void recordFullscreen(VkCommandBuffer cmd, const VulkanImage& dst, const VulkanDisplayPass& pass,
                              VkDescriptorSet set, VkAttachmentLoadOp loadOp, const Params& params)
        {
            VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            attachment.imageView = dst.view();
            attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.loadOp = loadOp;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
            info.renderArea.extent = dst.extent();
            info.layerCount = 1;
            info.colorAttachmentCount = 1;
            info.pColorAttachments = &attachment;
            vkCmdBeginRendering(cmd, &info);
            const VkViewport viewport{0, 0, float(dst.extent().width), float(dst.extent().height), 0, 1};
            const VkRect2D scissor{{0, 0}, dst.extent()};
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipeline());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipelineLayout(), 0, 1, &set, 0,
                                    nullptr);
            vkCmdPushConstants(cmd, pass.pipelineLayout(), VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params), &params);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRendering(cmd);
        }

        void checkVk(VkResult result, const char* operation)
        {
            if (result != VK_SUCCESS)
            {
                throw Error::Exception(Error::Code::RENDER,
                                       fmt::format("{} failed with VkResult {}", operation, static_cast<int>(result)));
            }
        }

        VkImageMemoryBarrier2 makeImageBarrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout oldLayout,
                                               VkImageLayout newLayout, VkPipelineStageFlags2 srcStage,
                                               VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                                               VkAccessFlags2 dstAccess) noexcept
        {
            VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            barrier.srcStageMask = srcStage;
            barrier.srcAccessMask = srcAccess;
            barrier.dstStageMask = dstStage;
            barrier.dstAccessMask = dstAccess;
            barrier.oldLayout = oldLayout;
            barrier.newLayout = newLayout;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image;
            barrier.subresourceRange = {aspect, 0, 1, 0, 1};
            return barrier;
        }
    }  // namespace

    VulkanDisplayPass::VulkanDisplayPass(const VulkanDevice& device, const VulkanDisplayPassDesc& desc,
                                         const std::vector<uint32_t>& vertexShader,
                                         const std::vector<uint32_t>& fragmentShader)
        : device_(device), sampler_(device, desc.samplerDesc, 1, desc.addressMode)
    {
        VkShaderModule vertexModule = VK_NULL_HANDLE;
        VkShaderModule fragmentModule = VK_NULL_HANDLE;
        try
        {
            if (desc.samplerCount == 0u || desc.samplerCount > 3u)
                throw Error::Exception(Error::Code::RENDER, "VulkanDisplayPass supports 1 to 3 samplers");
            if (desc.samplerCount == 3u)
            {
                constexpr std::array<uint8_t, 4> black{0, 0, 0, 0};
                constexpr std::array<uint8_t, 4> white{255, 255, 255, 255};
                fallbackBloom_ = VulkanImage::uploadRgba8(device_, {1, 1}, VK_FORMAT_R8G8B8A8_UNORM, black,
                                                          VK_IMAGE_USAGE_SAMPLED_BIT);
                fallbackSsao_ = VulkanImage::uploadRgba8(device_, {1, 1}, VK_FORMAT_R8G8B8A8_UNORM, white,
                                                         VK_IMAGE_USAGE_SAMPLED_BIT);
            }

            VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            moduleInfo.codeSize = vertexShader.size() * sizeof(uint32_t);
            moduleInfo.pCode = vertexShader.data();
            checkVk(vkCreateShaderModule(device_.handle(), &moduleInfo, nullptr, &vertexModule),
                    "vkCreateShaderModule(fullscreen.vert)");
            moduleInfo.codeSize = fragmentShader.size() * sizeof(uint32_t);
            moduleInfo.pCode = fragmentShader.data();
            checkVk(vkCreateShaderModule(device_.handle(), &moduleInfo, nullptr, &fragmentModule),
                    "vkCreateShaderModule(fullscreen.frag)");

            const std::array<VkDescriptorSetLayoutBinding, 3> bindings{{
                {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            }};
            VkDescriptorSetLayoutCreateInfo setLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            setLayoutInfo.bindingCount = desc.samplerCount;
            setLayoutInfo.pBindings = bindings.data();
            checkVk(vkCreateDescriptorSetLayout(device_.handle(), &setLayoutInfo, nullptr, &setLayout_),
                    "vkCreateDescriptorSetLayout(fullscreen)");

            const VkPushConstantRange pushRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, desc.pushConstantSize};
            VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            layoutInfo.setLayoutCount = 1;
            layoutInfo.pSetLayouts = &setLayout_;
            if (desc.pushConstantSize > 0)
            {
                layoutInfo.pushConstantRangeCount = 1;
                layoutInfo.pPushConstantRanges = &pushRange;
            }
            checkVk(vkCreatePipelineLayout(device_.handle(), &layoutInfo, nullptr, &pipelineLayout_),
                    "vkCreatePipelineLayout(fullscreen)");

            const std::array<VkPipelineShaderStageCreateInfo, 2> stages = [&] {
                std::array<VkPipelineShaderStageCreateInfo, 2> result{};
                result[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                result[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
                result[0].module = vertexModule;
                result[0].pName = "main";
                result[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                result[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                result[1].module = fragmentModule;
                result[1].pName = "main";
                return result;
            }();

            VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo inputAssembly{
                VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            viewport.viewportCount = 1;
            viewport.scissorCount = 1;
            constexpr std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dynamic.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
            dynamic.pDynamicStates = dynamicStates.data();
            VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            raster.polygonMode = VK_POLYGON_MODE_FILL;
            raster.cullMode = VK_CULL_MODE_NONE;
            raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            raster.lineWidth = 1.0f;
            VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineDepthStencilStateCreateInfo depthStencil{
                VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            VkPipelineColorBlendAttachmentState blendAttachment{};
            blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            if (desc.additiveBlend)
            {
                blendAttachment.blendEnable = VK_TRUE;
                blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
                blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
            }
            VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            blend.attachmentCount = 1;
            blend.pAttachments = &blendAttachment;
            VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachmentFormats = &desc.outputFormat;

            VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            pipelineInfo.pNext = &rendering;
            pipelineInfo.stageCount = static_cast<uint32_t>(stages.size());
            pipelineInfo.pStages = stages.data();
            pipelineInfo.pVertexInputState = &vertexInput;
            pipelineInfo.pInputAssemblyState = &inputAssembly;
            pipelineInfo.pViewportState = &viewport;
            pipelineInfo.pRasterizationState = &raster;
            pipelineInfo.pMultisampleState = &multisample;
            pipelineInfo.pDepthStencilState = &depthStencil;
            pipelineInfo.pColorBlendState = &blend;
            pipelineInfo.pDynamicState = &dynamic;
            pipelineInfo.layout = pipelineLayout_;
            checkVk(vkCreateGraphicsPipelines(device_.handle(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline_),
                    "vkCreateGraphicsPipelines(display)");
        }
        catch (...)
        {
            if (pipeline_ != VK_NULL_HANDLE)
                vkDestroyPipeline(device_.handle(), pipeline_, nullptr);
            if (pipelineLayout_ != VK_NULL_HANDLE)
                vkDestroyPipelineLayout(device_.handle(), pipelineLayout_, nullptr);
            if (setLayout_ != VK_NULL_HANDLE)
                vkDestroyDescriptorSetLayout(device_.handle(), setLayout_, nullptr);
            if (fragmentModule != VK_NULL_HANDLE)
                vkDestroyShaderModule(device_.handle(), fragmentModule, nullptr);
            if (vertexModule != VK_NULL_HANDLE)
                vkDestroyShaderModule(device_.handle(), vertexModule, nullptr);
            throw;
        }
        vkDestroyShaderModule(device_.handle(), fragmentModule, nullptr);
        vkDestroyShaderModule(device_.handle(), vertexModule, nullptr);
    }

    VulkanDisplayPass::~VulkanDisplayPass()
    {
        if (pipeline_ != VK_NULL_HANDLE)
            vkDestroyPipeline(device_.handle(), pipeline_, nullptr);
        if (pipelineLayout_ != VK_NULL_HANDLE)
            vkDestroyPipelineLayout(device_.handle(), pipelineLayout_, nullptr);
        if (setLayout_ != VK_NULL_HANDLE)
            vkDestroyDescriptorSetLayout(device_.handle(), setLayout_, nullptr);
    }

    uint64_t VulkanDisplayPass::fallbackAllocationSize() const noexcept
    {
        uint64_t total = 0;
        if (fallbackBloom_)
            total += fallbackBloom_->allocationSize();
        if (fallbackSsao_)
            total += fallbackSsao_->allocationSize();
        return total;
    }

    VulkanSceneTarget::VulkanSceneTarget(const VulkanDevice& device, VkExtent2D extent, VkFormat depthFormat,
                                         VkFormat colorFormat, bool dualTarget)
        : device_(device)
    {
        if (!extent.width || !extent.height)
            throw Error::Exception(Error::Code::RENDER, "Scene target extent must be positive");
        constexpr VkImageUsageFlags colorUsage =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        hdrColor_ = std::make_shared<VulkanImage>(device, extent, dualTarget ? VK_FORMAT_R16G16B16A16_SFLOAT : colorFormat,
                                                  colorUsage, VK_IMAGE_ASPECT_COLOR_BIT);
        setObjectName(device_, VK_OBJECT_TYPE_IMAGE, debugObjectHandle(hdrColor_->handle()), "SceneTarget.HdrColor");
        if (dualTarget)
        {
            ldrColor_ = std::make_shared<VulkanImage>(device, extent, VK_FORMAT_R8G8B8A8_UNORM, colorUsage,
                                                      VK_IMAGE_ASPECT_COLOR_BIT);
            setObjectName(device_, VK_OBJECT_TYPE_IMAGE, debugObjectHandle(ldrColor_->handle()),
                          "SceneTarget.DisplayLdr");
        }
        const VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                             (dualTarget ? VK_IMAGE_USAGE_SAMPLED_BIT : 0u);
        depth_ = std::make_shared<VulkanImage>(device, extent, depthFormat, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT);
        setObjectName(device_, VK_OBJECT_TYPE_IMAGE, debugObjectHandle(depth_->handle()), "SceneTarget.Depth");
    }

    VulkanSceneTarget::~VulkanSceneTarget()
    {
        if (descriptorPool_ != VK_NULL_HANDLE)
            vkDestroyDescriptorPool(device_.handle(), descriptorPool_, nullptr);
    }

    uint64_t VulkanSceneTarget::allocationSize() const noexcept
    {
        uint64_t total = 0;
        const auto addImage = [&](const std::shared_ptr<VulkanImage>& image) {
            if (image)
                total += image->allocationSize();
        };
        addImage(hdrColor_);
        addImage(ldrColor_);
        addImage(fxaaColor_);
        addImage(outlineMask_);
        addImage(depth_);
        addImage(ssaoRaw_);
        addImage(ssaoBlur_);
        for (const auto& mip : bloomMips_)
            addImage(mip);
        return total;
    }

    void VulkanSceneTarget::ensureFxaaTarget()
    {
        if (!ldrColor_)
            throw Error::Exception(Error::Code::RENDER, "FXAA requires dual HDR/LDR scene target");
        if (fxaaColor_)
            return;
        constexpr VkImageUsageFlags colorUsage =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        fxaaColor_ = std::make_shared<VulkanImage>(device_, ldrColor_->extent(), VK_FORMAT_R8G8B8A8_UNORM, colorUsage,
                                                   VK_IMAGE_ASPECT_COLOR_BIT);
        setObjectName(device_, VK_OBJECT_TYPE_IMAGE, debugObjectHandle(fxaaColor_->handle()), "SceneTarget.FxaaLdr");
    }

    void VulkanSceneTarget::ensureOutlineMaskTarget()
    {
        if (!ldrColor_)
            throw Error::Exception(Error::Code::RENDER, "Selection outline requires dual HDR/LDR scene target");
        if (outlineMask_)
            return;
        constexpr VkImageUsageFlags maskUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        outlineMask_ = std::make_shared<VulkanImage>(device_, ldrColor_->extent(), VK_FORMAT_R8_UNORM, maskUsage,
                                                     VK_IMAGE_ASPECT_COLOR_BIT);
        setObjectName(device_, VK_OBJECT_TYPE_IMAGE, debugObjectHandle(outlineMask_->handle()),
                      "SceneTarget.OutlineMask");
    }

    const VulkanImage& VulkanSceneTarget::color(bool fxaa) const
    {
        if (fxaa)
        {
            if (!fxaaColor_)
                throw Error::Exception(Error::Code::RENDER, "FXAA target image has not been prepared");
            return *fxaaColor_;
        }
        return ldrColor_ ? *ldrColor_ : *hdrColor_;
    }

    void VulkanSceneTarget::ensureDescriptorPool()
    {
        if (descriptorPool_ != VK_NULL_HANDLE)
            return;
        // Display 3、FXAA 1、轮廓 1、Bloom 至多 9、SSAO 3，共计至多 17 个图像描述符。
        const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 20};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = 16;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &poolSize;
        checkVk(vkCreateDescriptorPool(device_.handle(), &poolInfo, nullptr, &descriptorPool_),
                "vkCreateDescriptorPool(sceneTarget)");
    }

    VkDescriptorSet VulkanSceneTarget::allocateSamplerSet(const VulkanDisplayPass& pass)
    {
        ensureDescriptorPool();
        const VkDescriptorSetLayout layout = pass.descriptorSetLayout();
        VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocInfo.descriptorPool = descriptorPool_;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &layout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        checkVk(vkAllocateDescriptorSets(device_.handle(), &allocInfo, &set),
                "vkAllocateDescriptorSets(sceneTarget)");
        return set;
    }

    void VulkanSceneTarget::ensureSingleSamplerSet(const VulkanDisplayPass& pass, VkDescriptorSet& set,
                                                   const VulkanImage& image)
    {
        if (set != VK_NULL_HANDLE)
            return;
        set = allocateSamplerSet(pass);
        writeSamplerSet(device_.handle(), pass, set, std::array{&image});
    }

    void VulkanSceneTarget::ensureDisplaySet(const VulkanDisplayPass& pass, const VulkanImage& bloomImage,
                                             const VulkanImage& aoImage)
    {
        if (boundBloomView_ == bloomImage.view() && boundSsaoView_ == aoImage.view())
            return;
        if (hdrDescriptorSet_ == VK_NULL_HANDLE)
            hdrDescriptorSet_ = allocateSamplerSet(pass);
        writeSamplerSet(device_.handle(), pass, hdrDescriptorSet_,
                        std::array<const VulkanImage*, 3>{hdrColor_.get(), &bloomImage, &aoImage});
        boundBloomView_ = bloomImage.view();
        boundSsaoView_ = aoImage.view();
    }

    void VulkanSceneTarget::ensureSsaoTargets(const VulkanSsaoParams& ssao)
    {
        if (ssaoRaw_)
            return;
        constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        const auto extent = hdrColor_->extent();
        auto raw = std::make_shared<VulkanImage>(device_, extent, VK_FORMAT_R8_UNORM, usage, VK_IMAGE_ASPECT_COLOR_BIT);
        auto blur = std::make_shared<VulkanImage>(device_, extent, VK_FORMAT_R8_UNORM, usage, VK_IMAGE_ASPECT_COLOR_BIT);
        ensureSingleSamplerSet(*ssao.occlusionPass, ssaoSet_, *depth_);
        if (ssaoBlurSet_ == VK_NULL_HANDLE)
            ssaoBlurSet_ = allocateSamplerSet(*ssao.blurPass);
        writeSamplerSet(device_.handle(), *ssao.blurPass, ssaoBlurSet_,
                        std::array<const VulkanImage*, 2>{raw.get(), depth_.get()});
        ssaoRaw_ = std::move(raw);
        ssaoBlur_ = std::move(blur);
        setObjectName(device_, VK_OBJECT_TYPE_IMAGE, debugObjectHandle(ssaoRaw_->handle()), "SceneTarget.SsaoRaw");
        setObjectName(device_, VK_OBJECT_TYPE_IMAGE, debugObjectHandle(ssaoBlur_->handle()), "SceneTarget.SsaoBlur");
        if (ssao.logTargetCreation)
            Log::Registry::get("render.vulkan").debug("Created SSAO targets: {}x{}", extent.width, extent.height);
    }

    void VulkanSceneTarget::recordSsao(VkCommandBuffer cmd, const VulkanSsaoParams& ssao,
                                         ViewportTimestampRecorder* timestamps)
    {
        ScopedCommandLabel ssaoLabel(device_, cmd, "SSAO", ScopedCommandLabel::POSTPROCESS_COLOR);
        ScopedViewportPassTimestamp ssaoTimestamp(timestamps, ViewportTimestampPass::Ssao);
        constexpr auto colorStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        constexpr auto colorWrite = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        constexpr auto shaderStage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        constexpr auto shaderRead = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        const auto toColor = [&](const VulkanImage& image) {
            return makeImageBarrier(image.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                    ssaoInitialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                                     : VK_IMAGE_LAYOUT_UNDEFINED,
                                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    ssaoInitialized_ ? shaderStage : VK_PIPELINE_STAGE_2_NONE,
                                    ssaoInitialized_ ? shaderRead : 0, colorStage, colorWrite);
        };
        const auto toShader = [&](const VulkanImage& image) {
            return makeImageBarrier(image.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, colorStage, colorWrite, shaderStage,
                                    shaderRead);
        };
        const std::array aoBarriers{
            makeImageBarrier(depth_->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, DEPTH_STAGES,
                             VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, shaderStage, shaderRead),
            toColor(*ssaoRaw_), toColor(*ssaoBlur_)};
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = uint32_t(aoBarriers.size());
        dep.pImageMemoryBarriers = aoBarriers.data();
        vkCmdPipelineBarrier2(cmd, &dep);
        recordFullscreen(cmd, *ssaoRaw_, *ssao.occlusionPass, ssaoSet_, VK_ATTACHMENT_LOAD_OP_DONT_CARE, ssao.push);
        auto ready = toShader(*ssaoRaw_);
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &ready;
        vkCmdPipelineBarrier2(cmd, &dep);
        recordFullscreen(cmd, *ssaoBlur_, *ssao.blurPass, ssaoBlurSet_, VK_ATTACHMENT_LOAD_OP_DONT_CARE, ssao.push);
        ready = toShader(*ssaoBlur_);
        vkCmdPipelineBarrier2(cmd, &dep);
        ssaoInitialized_ = true;
    }

    void VulkanSceneTarget::ensureBloomMips(const VulkanBloomParams& bloom)
    {
        if (!bloomMips_.empty())
            return;
        uint32_t w = hdrColor_->extent().width / 2u;
        uint32_t h = hdrColor_->extent().height / 2u;
        constexpr VkImageUsageFlags mipUsage =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        constexpr std::array<const char*, MAX_BLOOM_MIPS> BLOOM_MIP_NAMES{
            "SceneTarget.BloomMip0", "SceneTarget.BloomMip1", "SceneTarget.BloomMip2", "SceneTarget.BloomMip3",
            "SceneTarget.BloomMip4"};
        while (w >= 2u && h >= 2u && bloomMips_.size() < MAX_BLOOM_MIPS)
        {
            auto mip = std::make_shared<VulkanImage>(
                device_, VkExtent2D{w, h}, VK_FORMAT_R16G16B16A16_SFLOAT, mipUsage, VK_IMAGE_ASPECT_COLOR_BIT);
            setObjectName(device_, VK_OBJECT_TYPE_IMAGE, debugObjectHandle(mip->handle()),
                          BLOOM_MIP_NAMES[bloomMips_.size()]);
            bloomMips_.push_back(std::move(mip));
            w /= 2u;
            h /= 2u;
        }
        if (bloomMips_.empty())
            return;
        ensureSingleSamplerSet(*bloom.prefilterPass, bloomPrefilterSet_, *hdrColor_);
        bloomDownSets_.resize(bloomMips_.size() - 1u, VK_NULL_HANDLE);
        bloomUpSets_.resize(bloomMips_.size() - 1u, VK_NULL_HANDLE);
        for (size_t i = 0; i + 1u < bloomMips_.size(); ++i)
        {
            ensureSingleSamplerSet(*bloom.downsamplePass, bloomDownSets_[i], *bloomMips_[i]);
            ensureSingleSamplerSet(*bloom.upsamplePass, bloomUpSets_[i], *bloomMips_[i + 1u]);
        }
    }

    void VulkanSceneTarget::record(VkCommandBuffer cmd, const VkClearColorValue& clear,
                                   const std::function<void(VkCommandBuffer)>& draw)
    {
        ScopedCommandLabel sceneLabel(device_, cmd, "Scene Main", ScopedCommandLabel::SCENE_COLOR);
        const std::array barriers = {
            makeImageBarrier(hdrColor_->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                             initialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             initialized_ ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE,
                             initialized_ ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
                             VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
            makeImageBarrier(depth_->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                             initialized_ ? (VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT)
                                          : VK_PIPELINE_STAGE_2_NONE,
                             initialized_ ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : 0,
                             VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                             VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT)};
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
        dep.pImageMemoryBarriers = barriers.data();
        vkCmdPipelineBarrier2(cmd, &dep);

        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = hdrColor_->view();
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.clearValue.color = clear;
        VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depth.imageView = depth_->view();
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.clearValue.depthStencil = {1, 0};
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea.extent = hdrColor_->extent();
        info.layerCount = 1;
        info.colorAttachmentCount = 1;
        info.pColorAttachments = &color;
        info.pDepthAttachment = &depth;
        vkCmdBeginRendering(cmd, &info);
        VkViewport viewport{0, 0, float(hdrColor_->extent().width), float(hdrColor_->extent().height), 0, 1};
        VkRect2D scissor{{0, 0}, hdrColor_->extent()};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        draw(cmd);
        vkCmdEndRendering(cmd);

        const auto toRead = makeImageBarrier(
            hdrColor_->handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &toRead;
        vkCmdPipelineBarrier2(cmd, &dep);
        initialized_ = true;
    }

    void VulkanSceneTarget::record(VkCommandBuffer cmd, const VulkanDisplayPass& displayPass,
                                   const VulkanDisplayParams& displayParams,
                                   const std::function<void(VkCommandBuffer)>& drawScene,
                                   const VulkanDisplayPass* fxaaPass, const VulkanBloomParams& bloom,
                                   const VulkanDisplayPass* outlineCompositePass,
                                   const std::function<void(VkCommandBuffer)>& drawOutlineMask,
                                   const VulkanOutlineParams& outlineParams, const VulkanSsaoParams& ssao,
                                   ViewportTimestampRecorder* timestamps)
    {
        if (!ldrColor_)
            throw Error::Exception(Error::Code::RENDER, "Display pass requires dual HDR/LDR scene target");
        const bool tryBloom = bloom.enabled && bloom.intensity > 0.0f && bloom.prefilterPass && bloom.downsamplePass &&
                              bloom.upsamplePass;
        if (tryBloom)
            ensureBloomMips(bloom);
        const bool doBloom = tryBloom && !bloomMips_.empty();
        const bool doSsao = ssao.occlusionPass && ssao.blurPass;
        if (doSsao)
            ensureSsaoTargets(ssao);
        ensureDisplaySet(displayPass, doBloom ? *bloomMips_[0] : displayPass.fallbackBloom(),
                         doSsao ? *ssaoBlur_ : displayPass.fallbackSsao());
        if (!doSsao && ssaoRaw_)
        {
            ssaoRaw_.reset();
            ssaoBlur_.reset();
            ssaoInitialized_ = false;
        }
        if (fxaaPass)
        {
            ensureFxaaTarget();
            ensureSingleSamplerSet(*fxaaPass, ldrDescriptorSet_, *ldrColor_);
        }
        const bool doOutline = outlineCompositePass != nullptr && static_cast<bool>(drawOutlineMask);
        if (doOutline)
        {
            ensureOutlineMaskTarget();
            ensureSingleSamplerSet(*outlineCompositePass, outlineMaskDescriptorSet_, *outlineMask_);
        }

        // 1. 线性 HDR 主场景 Pass：alpha 清零用于标记未覆盖背景。
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        VkViewport viewport{0, 0, float(hdrColor_->extent().width), float(hdrColor_->extent().height), 0, 1};
        VkRect2D scissor{{0, 0}, hdrColor_->extent()};
        {
            ScopedCommandLabel sceneLabel(device_, cmd, "Scene Main", ScopedCommandLabel::SCENE_COLOR);
            ScopedViewportPassTimestamp sceneTimestamp(timestamps, ViewportTimestampPass::SceneMain);
            const std::array hdrBarriers = {
                makeImageBarrier(hdrColor_->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                 initialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 initialized_ ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE,
                                 initialized_ ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
                makeImageBarrier(depth_->handle(), VK_IMAGE_ASPECT_DEPTH_BIT,
                                 depthSampled_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                 (initialized_ ? DEPTH_STAGES : VK_PIPELINE_STAGE_2_NONE) |
                                     (depthSampled_ ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                                                    : VK_PIPELINE_STAGE_2_NONE),
                                 (initialized_ ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : 0) |
                                     (depthSampled_ ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0),
                                 DEPTH_STAGES,
                                 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT)};
            dep.imageMemoryBarrierCount = static_cast<uint32_t>(hdrBarriers.size());
            dep.pImageMemoryBarriers = hdrBarriers.data();
            vkCmdPipelineBarrier2(cmd, &dep);

            VkRenderingAttachmentInfo hdrAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            hdrAttachment.imageView = hdrColor_->view();
            hdrAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            hdrAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            hdrAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            hdrAttachment.clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
            VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            depthAttachment.imageView = depth_->view();
            depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depthAttachment.storeOp = doSsao ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depthAttachment.clearValue.depthStencil = {1, 0};
            VkRenderingInfo hdrInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
            hdrInfo.renderArea.extent = hdrColor_->extent();
            hdrInfo.layerCount = 1;
            hdrInfo.colorAttachmentCount = 1;
            hdrInfo.pColorAttachments = &hdrAttachment;
            hdrInfo.pDepthAttachment = &depthAttachment;
            vkCmdBeginRendering(cmd, &hdrInfo);
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            drawScene(cmd);
            vkCmdEndRendering(cmd);
        }
        if (doSsao)
            recordSsao(cmd, ssao, timestamps);
        depthSampled_ = doSsao;

        // 2. HDR 主场景写入 -> 片元采样；若启用 Bloom 则先转第 0 级目标并执行降/升采样链。
        const auto hdrToShader = makeImageBarrier(
            hdrColor_->handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        if (doBloom)
        {
            ScopedCommandLabel bloomLabel(device_, cmd, "Bloom", ScopedCommandLabel::POSTPROCESS_COLOR);
            ScopedViewportPassTimestamp bloomTimestamp(timestamps, ViewportTimestampPass::Bloom);
            const std::array prefilterBarriers = {
                hdrToShader,
                makeImageBarrier(bloomMips_[0]->handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)};
            dep.imageMemoryBarrierCount = static_cast<uint32_t>(prefilterBarriers.size());
            dep.pImageMemoryBarriers = prefilterBarriers.data();
            vkCmdPipelineBarrier2(cmd, &dep);

            const std::array prefilterParams{
                bloom.threshold, bloom.threshold * 0.5f + 1e-5f,
                1.0f / float(hdrColor_->extent().width), 1.0f / float(hdrColor_->extent().height)};
            recordFullscreen(cmd, *bloomMips_[0], *bloom.prefilterPass, bloomPrefilterSet_,
                             VK_ATTACHMENT_LOAD_OP_DONT_CARE, prefilterParams);

            for (size_t i = 1; i < bloomMips_.size(); ++i)
            {
                const auto& prev = *bloomMips_[i - 1u];
                const auto& cur = *bloomMips_[i];
                const std::array downBarriers = {
                    makeImageBarrier(prev.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                    makeImageBarrier(cur.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)};
                dep.imageMemoryBarrierCount = static_cast<uint32_t>(downBarriers.size());
                dep.pImageMemoryBarriers = downBarriers.data();
                vkCmdPipelineBarrier2(cmd, &dep);

                const std::array downParams{1.0f / float(prev.extent().width), 1.0f / float(prev.extent().height),
                                            float(cur.extent().width), float(cur.extent().height)};
                recordFullscreen(cmd, cur, *bloom.downsamplePass, bloomDownSets_[i - 1u], VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                 downParams);
            }

            for (size_t i = bloomMips_.size() - 1u; i >= 1u; --i)
            {
                const auto& src = *bloomMips_[i];
                const auto& dst = *bloomMips_[i - 1u];
                const std::array upBarriers = {
                    makeImageBarrier(src.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                    makeImageBarrier(dst.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)};
                dep.imageMemoryBarrierCount = static_cast<uint32_t>(upBarriers.size());
                dep.pImageMemoryBarriers = upBarriers.data();
                vkCmdPipelineBarrier2(cmd, &dep);

                const std::array upParams{1.0f / float(src.extent().width), 1.0f / float(src.extent().height),
                                          float(dst.extent().width), float(dst.extent().height)};
                recordFullscreen(cmd, dst, *bloom.upsamplePass, bloomUpSets_[i - 1u], VK_ATTACHMENT_LOAD_OP_LOAD, upParams);
            }
        }

        {
            ScopedCommandLabel displayLabel(device_, cmd, "Display", ScopedCommandLabel::POSTPROCESS_COLOR);
            ScopedViewportPassTimestamp displayTimestamp(timestamps, ViewportTimestampPass::Display);
            const std::array displayBarriers = {
                doBloom ? makeImageBarrier(bloomMips_[0]->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                           VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
                        : hdrToShader,
                makeImageBarrier(ldrColor_->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                 initialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 initialized_ ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE,
                                 initialized_ ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)};
            dep.imageMemoryBarrierCount = static_cast<uint32_t>(displayBarriers.size());
            dep.pImageMemoryBarriers = displayBarriers.data();
            vkCmdPipelineBarrier2(cmd, &dep);

            VkRenderingAttachmentInfo ldrAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            ldrAttachment.imageView = ldrColor_->view();
            ldrAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ldrAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            ldrAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo ldrInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ldrInfo.renderArea.extent = ldrColor_->extent();
            ldrInfo.layerCount = 1;
            ldrInfo.colorAttachmentCount = 1;
            ldrInfo.pColorAttachments = &ldrAttachment;
            vkCmdBeginRendering(cmd, &ldrInfo);
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, displayPass.pipeline());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, displayPass.pipelineLayout(), 0, 1,
                                    &hdrDescriptorSet_, 0, nullptr);
            auto finalDisplayParams = displayParams;
            finalDisplayParams.ssaoEnabled = doSsao ? 1u : 0u;
            vkCmdPushConstants(cmd, displayPass.pipelineLayout(), VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(VulkanDisplayParams), &finalDisplayParams);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRendering(cmd);
        }

        if (fxaaPass)
        {
            ScopedCommandLabel fxaaLabel(device_, cmd, "FXAA", ScopedCommandLabel::POSTPROCESS_COLOR);
            ScopedViewportPassTimestamp fxaaTimestamp(timestamps, ViewportTimestampPass::Fxaa);
            // 3. 显示 Pass 写入 -> FXAA 片元采样；同时将 FXAA 目标转换为色彩附件。
            const std::array fxaaBarriers = {
                makeImageBarrier(ldrColor_->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                 VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                makeImageBarrier(fxaaColor_->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                 fxaaInitialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                                  : VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 fxaaInitialized_ ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE,
                                 fxaaInitialized_ ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)};
            dep.imageMemoryBarrierCount = static_cast<uint32_t>(fxaaBarriers.size());
            dep.pImageMemoryBarriers = fxaaBarriers.data();
            vkCmdPipelineBarrier2(cmd, &dep);

            VkRenderingAttachmentInfo fxaaAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            fxaaAttachment.imageView = fxaaColor_->view();
            fxaaAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            fxaaAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            fxaaAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo fxaaInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
            fxaaInfo.renderArea.extent = fxaaColor_->extent();
            fxaaInfo.layerCount = 1;
            fxaaInfo.colorAttachmentCount = 1;
            fxaaInfo.pColorAttachments = &fxaaAttachment;
            vkCmdBeginRendering(cmd, &fxaaInfo);
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fxaaPass->pipeline());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fxaaPass->pipelineLayout(), 0, 1,
                                    &ldrDescriptorSet_, 0, nullptr);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRendering(cmd);
            fxaaInitialized_ = true;
        }

        const VulkanImage& finalTarget = fxaaPass ? *fxaaColor_ : *ldrColor_;
        if (doOutline)
        {
            ScopedCommandLabel outlineLabel(device_, cmd, "Selection Outline", ScopedCommandLabel::POSTPROCESS_COLOR);
            ScopedViewportPassTimestamp outlineTimestamp(timestamps, ViewportTimestampPass::Outline);
            // 选中实体轮廓掩码 Pass（R8_UNORM），不依赖深度测试以在遮挡时保持轮廓可见。
            const auto maskToWrite = makeImageBarrier(
                outlineMask_->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                outlineInitialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                outlineInitialized_ ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE,
                outlineInitialized_ ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            dep.imageMemoryBarrierCount = 1;
            dep.pImageMemoryBarriers = &maskToWrite;
            vkCmdPipelineBarrier2(cmd, &dep);

            VkRenderingAttachmentInfo maskAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            maskAttachment.imageView = outlineMask_->view();
            maskAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            maskAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            maskAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            maskAttachment.clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
            VkRenderingInfo maskInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
            maskInfo.renderArea.extent = outlineMask_->extent();
            maskInfo.layerCount = 1;
            maskInfo.colorAttachmentCount = 1;
            maskInfo.pColorAttachments = &maskAttachment;
            vkCmdBeginRendering(cmd, &maskInfo);
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            drawOutlineMask(cmd);
            vkCmdEndRendering(cmd);

            // 轮廓掩码写入 -> 轮廓合成采样；同时确保最终 LDR 附件写入在 LOAD_OP_LOAD 前可见。
            const std::array outlineBarriers = {
                makeImageBarrier(outlineMask_->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                 VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                makeImageBarrier(finalTarget.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)};
            dep.imageMemoryBarrierCount = static_cast<uint32_t>(outlineBarriers.size());
            dep.pImageMemoryBarriers = outlineBarriers.data();
            vkCmdPipelineBarrier2(cmd, &dep);

            VkRenderingAttachmentInfo compositeAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            compositeAttachment.imageView = finalTarget.view();
            compositeAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            compositeAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            compositeAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo compositeInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
            compositeInfo.renderArea.extent = finalTarget.extent();
            compositeInfo.layerCount = 1;
            compositeInfo.colorAttachmentCount = 1;
            compositeInfo.pColorAttachments = &compositeAttachment;
            vkCmdBeginRendering(cmd, &compositeInfo);
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, outlineCompositePass->pipeline());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, outlineCompositePass->pipelineLayout(), 0, 1,
                                    &outlineMaskDescriptorSet_, 0, nullptr);
            vkCmdPushConstants(cmd, outlineCompositePass->pipelineLayout(), VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(VulkanOutlineParams), &outlineParams);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRendering(cmd);
            outlineInitialized_ = true;
        }

        // 最终输出附件写入 -> ImGui 片元采样。
        const auto finalToShader = makeImageBarrier(
            finalTarget.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &finalToShader;
        vkCmdPipelineBarrier2(cmd, &dep);
        initialized_ = true;
    }
}  // namespace Incubator::Render::Vulkan
