#include "runtime/render/detail/renderer_impl.h"

#include <bit>

#include "runtime/render/vulkan/vulkan_debug_utils.h"

namespace Incubator::Render
{
    namespace
    {
        using Vulkan::VulkanDevice;
        using Vulkan::VulkanDisplayPass;
        using Vulkan::VulkanImage;

        constexpr VkFormat ENVIRONMENT_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkImageUsageFlags OUTPUT_USAGE = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        constexpr VkImageUsageFlags SOURCE_USAGE =
            OUTPUT_USAGE | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        constexpr uint32_t CUBE_FACES = 6;
        constexpr uint32_t SOURCE_SIZE = 256;
        constexpr uint32_t PREFILTER_MIPS = 8;

        struct IblPushConstants
        {
            uint32_t face;
            float faceSize;
            float roughness;
        };
        static_assert(sizeof(IblPushConstants) == 12);

        void checkVk(VkResult result, const char* operation)
        {
            if (result != VK_SUCCESS)
                throw Error::Exception(Error::Code::RENDER, fmt::format("{} failed ({})", operation, int(result)));
        }

        // 单次提交期间保留逐面附件视图和两个采样描述符，等待完成后统一释放。
        struct EnvironmentAttachments
        {
            explicit EnvironmentAttachments(VkDevice device) : device(device)
            {
                views.reserve(CUBE_FACES * (2 + PREFILTER_MIPS));
                const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
                VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                info.maxSets = 2;
                info.poolSizeCount = 1;
                info.pPoolSizes = &size;
                checkVk(vkCreateDescriptorPool(device, &info, nullptr, &pool), "vkCreateDescriptorPool(IBL)");
            }

            ~EnvironmentAttachments()
            {
                vkDestroyDescriptorPool(device, pool, nullptr);
                for (auto view : views)
                    vkDestroyImageView(device, view, nullptr);
            }

            VkImageView addView(const VulkanImage& image, uint32_t mip, uint32_t face)
            {
                VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                info.image = image.handle();
                info.viewType = VK_IMAGE_VIEW_TYPE_2D;
                info.format = image.format();
                info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, face, 1};
                VkImageView view = VK_NULL_HANDLE;
                checkVk(vkCreateImageView(device, &info, nullptr, &view), "vkCreateImageView(IBL face)");
                views.push_back(view);
                return view;
            }

            VkDescriptorSet bindImage(const VulkanDisplayPass& pass, const VulkanImage& image, VkSampler sampler) const
            {
                const auto layout = pass.descriptorSetLayout();
                VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                alloc.descriptorPool = pool;
                alloc.descriptorSetCount = 1;
                alloc.pSetLayouts = &layout;
                VkDescriptorSet set = VK_NULL_HANDLE;
                checkVk(vkAllocateDescriptorSets(device, &alloc, &set), "vkAllocateDescriptorSets(IBL)");
                const VkDescriptorImageInfo imageInfo{sampler, image.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                write.dstSet = set;
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.pImageInfo = &imageInfo;
                vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
                return set;
            }

            VkDevice device;
            VkDescriptorPool pool = VK_NULL_HANDLE;
            std::vector<VkImageView> views;
        };

        struct ImageAccess
        {
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
            VkPipelineStageFlags2 stage = VK_PIPELINE_STAGE_2_NONE;
            VkAccessFlags2 access = VK_ACCESS_2_NONE;
        };

        constexpr ImageAccess COLOR_WRITE{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT};
        constexpr ImageAccess BLIT_READ{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT,
                                         VK_ACCESS_2_TRANSFER_READ_BIT};
        constexpr ImageAccess BLIT_WRITE{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT,
                                          VK_ACCESS_2_TRANSFER_WRITE_BIT};
        constexpr ImageAccess SAMPLE_READ{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};

        void transition(VkCommandBuffer cmd, const VulkanImage& image, uint32_t mip, uint32_t count,
                        ImageAccess from, ImageAccess to)
        {
            VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            barrier.srcStageMask = from.stage;
            barrier.srcAccessMask = from.access;
            barrier.dstStageMask = to.stage;
            barrier.dstAccessMask = to.access;
            barrier.oldLayout = from.layout;
            barrier.newLayout = to.layout;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image.handle();
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, count, 0, CUBE_FACES};
            VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers = &barrier;
            vkCmdPipelineBarrier2(cmd, &dependency);
        }

        void recordCubemap(VkCommandBuffer cmd, EnvironmentAttachments& attachments, const VulkanDisplayPass& pass,
                           VkDescriptorSet set, const VulkanImage& image, uint32_t levels = 1)
        {
            transition(cmd, image, 0, levels, {}, COLOR_WRITE);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipeline());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipelineLayout(), 0, 1, &set, 0, nullptr);
            for (uint32_t mip = 0; mip < levels; ++mip)
            {
                const uint32_t size = image.extent().width >> mip;
                const VkViewport viewport{0, 0, float(size), float(size), 0, 1};
                const VkRect2D scissor{{0, 0}, {size, size}};
                vkCmdSetViewport(cmd, 0, 1, &viewport);
                vkCmdSetScissor(cmd, 0, 1, &scissor);
                const float roughness = float(mip) / float(std::max(1u, levels - 1u));
                for (uint32_t face = 0; face < CUBE_FACES; ++face)
                {
                    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                    attachment.imageView = attachments.addView(image, mip, face);
                    attachment.imageLayout = COLOR_WRITE.layout;
                    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
                    info.renderArea = scissor;
                    info.layerCount = 1;
                    info.colorAttachmentCount = 1;
                    info.pColorAttachments = &attachment;
                    const IblPushConstants params{face, float(size), roughness};
                    vkCmdBeginRendering(cmd, &info);
                    vkCmdPushConstants(cmd, pass.pipelineLayout(), VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params),
                                       &params);
                    vkCmdDraw(cmd, 3, 1, 0, 0);
                    vkCmdEndRendering(cmd);
                }
            }
        }

        void recordSourceMips(VkCommandBuffer cmd, const VulkanImage& source)
        {
            ImageAccess lastWrite = COLOR_WRITE;
            for (uint32_t mip = 1; mip < source.mipLevels(); ++mip)
            {
                transition(cmd, source, mip - 1, 1, lastWrite, BLIT_READ);
                transition(cmd, source, mip, 1, {}, BLIT_WRITE);
                const auto srcSize = static_cast<int32_t>(source.extent().width >> (mip - 1));
                const auto dstSize = srcSize / 2;
                VkImageBlit blit{};
                blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, CUBE_FACES};
                blit.srcOffsets[1] = {srcSize, srcSize, 1};
                blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, CUBE_FACES};
                blit.dstOffsets[1] = {dstSize, dstSize, 1};
                vkCmdBlitImage(cmd, source.handle(), BLIT_READ.layout, source.handle(), BLIT_WRITE.layout,
                               1, &blit, VK_FILTER_LINEAR);
                transition(cmd, source, mip - 1, 1, BLIT_READ, SAMPLE_READ);
                lastWrite = BLIT_WRITE;
            }
            transition(cmd, source, source.mipLevels() - 1, 1, lastWrite, SAMPLE_READ);
        }

        uint32_t sourceMipLevels(const VulkanDevice& device)
        {
            VkFormatProperties format{};
            vkGetPhysicalDeviceFormatProperties(device.physicalDevice(), ENVIRONMENT_FORMAT, &format);
            constexpr auto required = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                      VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            if ((format.optimalTilingFeatures & required) != required)
                return 1;

            VkImageFormatProperties image{};
            checkVk(vkGetPhysicalDeviceImageFormatProperties(device.physicalDevice(), ENVIRONMENT_FORMAT,
                        VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, SOURCE_USAGE,
                        VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, &image), "vkGetPhysicalDeviceImageFormatProperties(IBL)");
            return std::min(static_cast<uint32_t>(std::bit_width(SOURCE_SIZE)), image.maxMipLevels);
        }
    }  // namespace

    void Renderer::Impl::prepareEnvironmentPrecomputeResources(const Resource::ShaderResource& equirectToCubeFrag,
                                                               const Resource::ShaderResource& irradianceFrag,
                                                               const Resource::ShaderResource& prefilterFrag)
    {
        if (displayVertexShader_.empty())
            throw Error::Exception(Error::Code::RENDER, "Prepare display resources before IBL precomputation");
        if (environmentPasses_.front())
            throw Error::Exception(Error::Code::RENDER, "IBL precomputation resources are already prepared");
        if (equirectToCubeFrag.words().empty() || irradianceFrag.words().empty() || prefilterFrag.words().empty())
            throw Error::Exception(Error::Code::RENDER, "IBL precomputation shaders must contain SPIR-V words");
        Vulkan::VulkanDisplayPassDesc desc;
        desc.outputFormat = ENVIRONMENT_FORMAT;
        desc.samplerDesc = {TextureFilter::Linear, TextureFilter::Linear, MipFilter::BaseLevel};
        desc.pushConstantSize = sizeof(IblPushConstants);
        environmentPasses_ = {
            std::make_unique<VulkanDisplayPass>(device_, desc, displayVertexShader_, equirectToCubeFrag.words()),
            std::make_unique<VulkanDisplayPass>(device_, desc, displayVertexShader_, irradianceFrag.words()),
            std::make_unique<VulkanDisplayPass>(device_, desc, displayVertexShader_, prefilterFrag.words()),
        };
    }

    IblEnvironment Renderer::Impl::buildIblFromEquirectangular(const std::shared_ptr<GpuResources::Impl>& resources,
                                                               const Texture& equirectHdr)
    {
        if (!environmentPasses_.front())
            throw Error::Exception(Error::Code::RENDER, "Prepare IBL precomputation shaders first");
        const auto input = equirectHdr.impl_.lock();
        if (!input || input->owner != &device_ || !input->isFloat || input->isCubemap)
            throw Error::Exception(Error::Code::RENDER, "IBL precomputation requires a live RGBA16F 2D texture");

        const auto makeCube = [&](uint32_t size, uint32_t mips, VkImageUsageFlags usage) {
            return std::make_shared<VulkanImage>(device_, VkExtent2D{size, size}, ENVIRONMENT_FORMAT, usage,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, mips, CUBE_FACES,
                                                 VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, VK_IMAGE_VIEW_TYPE_CUBE);
        };
        const auto source = makeCube(SOURCE_SIZE, sourceMipLevels(device_), SOURCE_USAGE);
        const auto irradiance = makeCube(32, 1, OUTPUT_USAGE);
        const auto prefiltered = makeCube(128, PREFILTER_MIPS, OUTPUT_USAGE);
        Vulkan::setObjectName(device_, VK_OBJECT_TYPE_IMAGE, Vulkan::debugObjectHandle(source->handle()),
                              "Ibl.EquirectSource");
        Vulkan::setObjectName(device_, VK_OBJECT_TYPE_IMAGE, Vulkan::debugObjectHandle(irradiance->handle()),
                              "Ibl.Irradiance");
        Vulkan::setObjectName(device_, VK_OBJECT_TYPE_IMAGE, Vulkan::debugObjectHandle(prefiltered->handle()),
                              "Ibl.Prefiltered");
        const auto& [convertPass, irradiancePass, prefilterPass] = environmentPasses_;
        const Vulkan::VulkanSampler cubeSampler(device_, {TextureFilter::Linear, TextureFilter::Linear, MipFilter::Linear},
                                                source->mipLevels(), VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        EnvironmentAttachments attachments(device_.handle());
        const auto inputSet = attachments.bindImage(*convertPass, *input->image, convertPass->sampler());
        // 辐照度和预过滤管线共享相同的采样描述符布局。
        const auto cubeSet = attachments.bindImage(*irradiancePass, *source, cubeSampler.handle());
        device_.executeImmediate([&](VkCommandBuffer cmd) {
            Vulkan::ScopedCommandLabel iblLabel(device_, cmd, "IBL Precompute",
                                                Vulkan::ScopedCommandLabel::PRECOMPUTE_COLOR);
            recordCubemap(cmd, attachments, *convertPass, inputSet, *source);
            recordSourceMips(cmd, *source);
            recordCubemap(cmd, attachments, *irradiancePass, cubeSet, *irradiance);
            recordCubemap(cmd, attachments, *prefilterPass, cubeSet, *prefiltered, PREFILTER_MIPS);
            transition(cmd, *irradiance, 0, 1, COLOR_WRITE, SAMPLE_READ);
            transition(cmd, *prefiltered, 0, PREFILTER_MIPS, COLOR_WRITE, SAMPLE_READ);
        });

        const auto makeTexture = [&](const std::shared_ptr<VulkanImage>& image) {
            auto texture = std::make_shared<Texture::Impl>(device_, image);
            texture->isFloat = true;
            texture->isCubemap = true;
            return texture;
        };
        const auto diffuse = makeTexture(irradiance);
        const auto specular = makeTexture(prefiltered);
        std::erase_if(textures_, [](const auto& entry) { return entry.object.expired(); });
        textures_.reserve(textures_.size() + 2);
        resources->objects.reserve(resources->objects.size() + 2);
        for (const auto& texture : {diffuse, specular})
        {
            textures_.push_back({texture, nullptr});
            resources->objects.push_back(texture);
        }
        return {Texture(diffuse), Texture(specular)};
    }

    void Renderer::prepareEnvironmentPrecomputeResources(const Resource::ShaderResource& equirectToCubeFrag,
                                                         const Resource::ShaderResource& irradianceFrag,
                                                         const Resource::ShaderResource& prefilterFrag)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareEnvironmentPrecomputeResources(equirectToCubeFrag, irradianceFrag, prefilterFrag);
    }

    IblEnvironment Renderer::buildIblFromEquirectangular(GpuResources& resources, const Texture& equirectHdr)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->buildIblFromEquirectangular(impl_->checkResources(resources), equirectHdr);
    }
}  // namespace Incubator::Render
