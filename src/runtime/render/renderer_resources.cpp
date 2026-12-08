#include "runtime/render/detail/renderer_impl.h"

#include "runtime/render/vulkan/vulkan_debug_utils.h"

namespace Incubator::Render
{
    uint64_t Renderer::Impl::registerUiTexture(const Texture& texture)
    {
        auto source = texture.impl_.lock();
        if (!source || source->owner != &device_ || source->isCubemap)
            throw Error::Exception(Error::Code::RENDER, "UI texture must be a live 2D texture from this Renderer");
        auto binding = std::make_shared<UiTextureBinding>();
        binding->backend = imguiRenderer_.get();
        binding->texture = std::move(source);
        const auto id = Detail::ImGuiVulkanAccess::registerTexture(*binding->backend, binding->texture->image->view());
        binding->id = id;
        uiTextures_.emplace(id, std::move(binding));
        return id;
    }

    void Renderer::Impl::unregisterUiTexture(uint64_t textureId) noexcept
    {
        if (const auto it = uiTextures_.find(textureId); it != uiTextures_.end())
            it->second->retired = true;
    }

    void Renderer::Impl::retainUiTextures(std::vector<std::shared_ptr<void>>& resources) const
    {
        for (const auto& entry : uiTextures_)
            resources.push_back(entry.second);
    }

    std::optional<Texture> Renderer::Impl::renderThumbnail(const std::shared_ptr<GpuResources::Impl>& resources,
                                                            const FrameInput& input,
                                                            const std::array<float, 4>& clearColor, FrameExtent extent)
    {
        if (!extent.width || !extent.height)
            return std::nullopt;
        if (!bindingSet_ || !displayPass_ || !input.display.valid())
            throw Error::Exception(Error::Code::RENDER, "Thumbnail requires scene shaders and valid display settings");

        auto thumbnail = input;
        thumbnail.extent = extent;
        thumbnail.shadow.reset();
        thumbnail.iblEnabled = false;
        for (auto& light : thumbnail.lighting.localLights)
            light.castShadow = false;
        const auto frame = Vulkan::makeFrameUniform(thumbnail);
        ensureHdrPipelines();
        std::vector<std::shared_ptr<void>> retained;
        auto draws = resolveDraws(thumbnail, retained, hdrPipelines_);
        Vulkan::sortSceneDraws(draws);
        std::vector<Vulkan::VulkanObjectData> instanceData;
        instanceData.reserve(draws.size());
        for (size_t i = 0; i < draws.size(); ++i)
        {
            draws[i].instanceOffset = static_cast<uint32_t>(i);
            instanceData.push_back(draws[i].object);
        }
        if (!thumbnailBindings_)
        {
            const std::array buffers{std::make_shared<Vulkan::VulkanBuffer>(
                device_, sizeof(frame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
            thumbnailInstanceBuffer_ = std::make_shared<Vulkan::VulkanBuffer>(
                device_, INITIAL_INSTANCE_CAPACITY * sizeof(Vulkan::VulkanObjectData),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            Vulkan::setObjectName(device_, VK_OBJECT_TYPE_BUFFER,
                                  Vulkan::debugObjectHandle(thumbnailInstanceBuffer_->handle()),
                                  "ObjectData.ThumbnailSsbo");
            const std::array instances{thumbnailInstanceBuffer_};
            thumbnailBindings_ = std::make_unique<Vulkan::VulkanBindingSet>(device_, buffers, instances);
            thumbnailUniform_ = buffers[0];
        }
        thumbnailUniform_->write(0, std::as_bytes(std::span(&frame, 1)));
        uploadInstanceBuffer(thumbnailInstanceBuffer_, thumbnailBindings_.get(), 0u, instanceData,
                             "ObjectData.ThumbnailSsbo");
        Vulkan::VulkanSceneTarget target(device_, {extent.width, extent.height}, depthFormat_,
                                         VK_FORMAT_R8G8B8A8_UNORM, true);
        const Vulkan::VulkanDisplayParams display{clearColor, static_cast<uint32_t>(input.display.toneMapping),
                                                  std::exp2(input.display.exposureEv), 0, 0};
        device_.executeImmediate([&](VkCommandBuffer commands) {
            target.record(commands, *displayPass_, display, [&](VkCommandBuffer scene) {
                recordHdrSceneDraws(scene, thumbnailBindings_->descriptorSet(0), draws, false);
            });
        });
        auto image = std::make_shared<Texture::Impl>(device_, target.takeDisplayColor());
        std::erase_if(textures_, [](const auto& entry) { return entry.object.expired(); });
        textures_.push_back({image, nullptr});
        resources->objects.push_back(image);
        return Texture(image);
    }

    GpuResources Renderer::Impl::createResources()
    {
        auto group = std::make_shared<GpuResources::Impl>();
        group->owner = &device_;
        std::erase_if(resourceGroups_, [](const auto& value) { return value.expired(); });
        resourceGroups_.push_back(group);
        return GpuResources(std::move(group));
    }

    const std::shared_ptr<GpuResources::Impl>& Renderer::Impl::checkResources(const GpuResources& resources) const
    {
        if (!resources.impl_ || resources.impl_->owner != &device_)
            throw Error::Exception(Error::Code::RENDER,
                                   "GPU resources are invalid or belong to another Renderer");
        return resources.impl_;
    }

    Mesh Renderer::Impl::createMesh(std::span<const MeshVertex> vertices, std::span<const uint32_t> indices,
                    const std::shared_ptr<GpuResources::Impl>& resources)
    {
        if (vertices.empty() || indices.empty() || indices.size() % 3 != 0 ||
            indices.size() > std::numeric_limits<uint32_t>::max())
            throw Error::Exception(Error::Code::RENDER,
                                   "Mesh requires vertices and complete indexed triangles");
        for (const auto index : indices)
            if (index >= vertices.size())
                throw Error::Exception(Error::Code::RENDER, "Mesh index is outside the vertex array");
        std::vector<MeshVertex> uploadVertices(vertices.begin(), vertices.end());
        for (auto& vertex : uploadVertices)
        {
            for (const float value : vertex.normal)
                if (!std::isfinite(value))
                    throw Error::Exception(Error::Code::RENDER, "Mesh normal must be finite");
            // 上传前以双精度长度归一化，避免有限的大法线在 GPU 矩阵乘法中溢出；零法线保持原样。
            const double length =
                std::hypot(double(vertex.normal[0]), double(vertex.normal[1]), double(vertex.normal[2]));
            if (length > 0)
                for (auto& value : vertex.normal)
                    value = static_cast<float>(value / length);

            for (const float value : vertex.tangent)
                if (!std::isfinite(value))
                    throw Error::Exception(Error::Code::RENDER, "Mesh tangent must be finite");
            const double tangentLength =
                std::hypot(double(vertex.tangent[0]), double(vertex.tangent[1]), double(vertex.tangent[2]));
            if (tangentLength > 0.0 && vertex.tangent[3] != 0.0f)
            {
                for (size_t i = 0; i < 3; ++i)
                    vertex.tangent[i] = static_cast<float>(vertex.tangent[i] / tangentLength);
                vertex.tangent[3] = vertex.tangent[3] < 0.0f ? -1.0f : 1.0f;
            }
            else
            {
                for (float& value : vertex.tangent)
                    value = 0.0f;
            }
        }
        std::optional<Math::Aabb> localBounds;
        bool finitePositions = true;
        for (const uint32_t idx : indices)
        {
            const auto& pos = uploadVertices[idx].position;
            if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]))
            {
                finitePositions = false;
                break;
            }
            const glm::vec3 point(pos[0], pos[1], pos[2]);
            if (localBounds)
                localBounds->include(point);
            else
                localBounds = Math::Aabb{point, point};
        }
        if (!finitePositions)
            localBounds.reset();
        auto mesh = std::make_shared<Mesh::Impl>(device_, uploadVertices, indices, localBounds);
        std::erase_if(meshes_, [](const auto& entry) { return entry.object.expired(); });
        meshes_.push_back({mesh, resources ? nullptr : mesh});
        if (resources)
            resources->objects.push_back(mesh);
        Log::Registry::get("render").debug("Uploaded mesh: {} vertices ({} bytes), {} indices ({} bytes)",
                                           vertices.size(), vertices.size_bytes(), indices.size(),
                                           indices.size_bytes());
        return Mesh(mesh);
    }

    Texture Renderer::Impl::createTexture(const Resource::TextureResource& texture, TextureMipMode mipMode,
                          TextureColorSpace colorSpace,
                          const std::shared_ptr<GpuResources::Impl>& resources)
    {
        auto gpuTexture = std::make_shared<Texture::Impl>(device_, texture, mipMode, colorSpace);
        std::erase_if(textures_, [](const auto& entry) { return entry.object.expired(); });
        textures_.push_back({gpuTexture, resources ? nullptr : gpuTexture});
        if (resources)
            resources->objects.push_back(gpuTexture);
        return Texture(gpuTexture);
    }

    Texture Renderer::Impl::createTexture(const Resource::FloatTextureResource& texture,
                          const std::shared_ptr<GpuResources::Impl>& resources)
    {
        auto gpuTexture = std::make_shared<Texture::Impl>(device_, texture);
        std::erase_if(textures_, [](const auto& entry) { return entry.object.expired(); });
        textures_.push_back({gpuTexture, resources ? nullptr : gpuTexture});
        if (resources)
            resources->objects.push_back(gpuTexture);
        return Texture(gpuTexture);
    }

    Renderer::Impl::PipelinePair Renderer::Impl::makePipelines(VkFormat color, VkFormat depth, VkDescriptorSetLayout frameLayout,
                               VkDescriptorSetLayout materialLayout, const std::vector<uint32_t>& vertex,
                               const std::vector<uint32_t>& fragment, bool hdr, bool alphaBlend, VkPolygonMode polygonMode)
    {
        return {std::make_unique<Vulkan::VulkanPipeline>(
                    device_, color, depth, frameLayout, materialLayout, vertex, fragment, hdr,
                    VK_CULL_MODE_BACK_BIT, alphaBlend, polygonMode),
                std::make_unique<Vulkan::VulkanPipeline>(
                    device_, color, depth, frameLayout, materialLayout, vertex, fragment, hdr,
                    VK_CULL_MODE_NONE, alphaBlend, polygonMode)};
    }

    Renderer::Impl::ScenePipelines Renderer::Impl::makeScenePipelines(VkFormat color, VkFormat depth, VkDescriptorSetLayout frameLayout,
                                      VkDescriptorSetLayout materialLayout, const std::vector<uint32_t>& vertex,
                                      const std::vector<uint32_t>& fragment, bool hdr, VkPolygonMode polygonMode)
    {
        return {makePipelines(color, depth, frameLayout, materialLayout, vertex, fragment, hdr, false, polygonMode),
                makePipelines(color, depth, frameLayout, materialLayout, vertex, fragment, hdr, true, polygonMode)};
    }

    const Renderer::Impl::ScenePipelines& Renderer::Impl::selectScenePipelines(const FrameInput& input, bool hdr)
    {
        const auto& solid = hdr ? hdrPipelines_ : scenePipelines_;
        if (!input.wireframe || !device_.wireframeSupported() || input.draws.empty() || !bindingSet_)
            return solid;

        auto& wireframe = hdr ? hdrWireframePipelines_ : sceneWireframePipelines_;
        if (!wireframe.solid[0])
            wireframe = makeScenePipelines(hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : swapchain_->format(), depthFormat_,
                                            bindingSet_->layout(), bindingSet_->materialLayout(), vertexShader_,
                                            fragmentShader_, hdr, VK_POLYGON_MODE_LINE);
        return wireframe;
    }

    void Renderer::Impl::ensureHdrPipelines()
    {
        if (!hdrPipelines_.solid[0])
            hdrPipelines_ = makeScenePipelines(VK_FORMAT_R16G16B16A16_SFLOAT, depthFormat_, bindingSet_->layout(),
                                               bindingSet_->materialLayout(), vertexShader_, fragmentShader_,
                                               true);
    }

    void Renderer::Impl::prepareSceneResources(const Resource::ShaderResource& vertexShader,
                               const Resource::ShaderResource& fragmentShader)
    {
        if (bindingSet_)
            throw Error::Exception(Error::Code::RENDER, "Scene resources are already prepared");
        if (vertexShader.words().empty() || fragmentShader.words().empty())
            throw Error::Exception(Error::Code::RENDER, "Scene shaders must contain SPIR-V words");

        auto vertexWords = vertexShader.words();
        auto fragmentWords = fragmentShader.words();
        auto bindingSet = std::make_unique<Vulkan::VulkanBindingSet>(device_, uniformBuffers_, instanceBuffers_);
        ScenePipelines pipelines;
        if (swapchain_ && swapchain_->handle() != VK_NULL_HANDLE)
            pipelines = makeScenePipelines(
                swapchain_->format(), depthFormat_, bindingSet->layout(), bindingSet->materialLayout(),
                vertexWords, fragmentWords);

        vertexShader_ = std::move(vertexWords);
        fragmentShader_ = std::move(fragmentWords);
        bindingSet_ = std::move(bindingSet);
        scenePipelines_ = std::move(pipelines);
    }

    void Renderer::Impl::prepareShadowResources(const Resource::ShaderResource& vertexShader,
                                const Resource::ShaderResource* maskVertex,
                                const Resource::ShaderResource* maskFragment)
    {
        if (!bindingSet_)
            throw Error::Exception(Error::Code::RENDER, "Prepare scene resources before shadow resources");
        if (!shadowVertexShader_.empty())
            throw Error::Exception(Error::Code::RENDER, "Shadow resources are already prepared");
        if (vertexShader.words().empty())
            throw Error::Exception(Error::Code::RENDER, "Shadow vertex shader must contain SPIR-V words");
        if (maskVertex && (maskVertex->words().empty() || maskFragment->words().empty()))
            throw Error::Exception(Error::Code::RENDER, "Shadow mask shaders must contain SPIR-V words");
        auto opaque = vertexShader.words();
        auto vertex = maskVertex ? maskVertex->words() : std::vector<uint32_t>{};
        auto fragment = maskFragment ? maskFragment->words() : std::vector<uint32_t>{};
        shadowVertexShader_ = std::move(opaque);
        shadowMaskVertexShader_ = std::move(vertex);
        shadowMaskFragmentShader_ = std::move(fragment);
    }

    void Renderer::Impl::prepareDisplayResources(const Resource::ShaderResource& vertexShader,
                                 const Resource::ShaderResource& fragmentShader)
    {
        if (displayPass_)
            throw Error::Exception(Error::Code::RENDER, "Display resources are already prepared");
        if (vertexShader.words().empty() || fragmentShader.words().empty())
            throw Error::Exception(Error::Code::RENDER, "Display shaders must contain SPIR-V words");
        auto vertexWords = vertexShader.words();
        displayPass_ = std::make_unique<Vulkan::VulkanDisplayPass>(
            device_,
            Vulkan::VulkanDisplayPassDesc{
                .outputFormat = VK_FORMAT_R8G8B8A8_UNORM,
                .samplerDesc = {TextureFilter::Linear, TextureFilter::Linear, MipFilter::BaseLevel},
                .addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                .pushConstantSize = uint32_t(sizeof(Vulkan::VulkanDisplayParams)),
                .samplerCount = 3u,
            },
            vertexWords, fragmentShader.words());
        displayVertexShader_ = std::move(vertexWords);
    }

    void Renderer::Impl::prepareSsaoResources(const Resource::ShaderResource& ssaoFrag,
                                               const Resource::ShaderResource& blurFrag)
    {
        if (!displayPass_ || displayVertexShader_.empty())
            throw Error::Exception(Error::Code::RENDER, "Prepare display resources before SSAO resources");
        if (ssaoPass_)
            throw Error::Exception(Error::Code::RENDER, "SSAO resources are already prepared");
        if (ssaoFrag.words().empty() || blurFrag.words().empty())
            throw Error::Exception(Error::Code::RENDER, "SSAO shaders must contain SPIR-V words");
        Vulkan::VulkanDisplayPassDesc desc{
            .outputFormat = VK_FORMAT_R8_UNORM,
            .addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .pushConstantSize = sizeof(Vulkan::VulkanSsaoPush),
        };
        auto ao = std::make_unique<Vulkan::VulkanDisplayPass>(device_, desc, displayVertexShader_, ssaoFrag.words());
        desc.samplerCount = 2;
        ssaoBlurPass_ = std::make_unique<Vulkan::VulkanDisplayPass>(device_, desc, displayVertexShader_, blurFrag.words());
        ssaoPass_ = std::move(ao);
    }

    void Renderer::Impl::prepareFxaaResources(const Resource::ShaderResource& fragmentShader)
    {
        if (!displayPass_ || displayVertexShader_.empty())
            throw Error::Exception(Error::Code::RENDER, "Prepare display resources before FXAA resources");
        if (fxaaPass_)
            throw Error::Exception(Error::Code::RENDER, "FXAA resources are already prepared");
        if (fragmentShader.words().empty())
            throw Error::Exception(Error::Code::RENDER, "FXAA fragment shader must contain SPIR-V words");
        fxaaPass_ = std::make_unique<Vulkan::VulkanDisplayPass>(
            device_,
            Vulkan::VulkanDisplayPassDesc{
                .outputFormat = VK_FORMAT_R8G8B8A8_UNORM,
                .samplerDesc = {TextureFilter::Linear, TextureFilter::Linear, MipFilter::BaseLevel},
                .addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                .pushConstantSize = 0,
            },
            displayVertexShader_, fragmentShader.words());
    }

    void Renderer::Impl::prepareSkyboxResources(const Resource::ShaderResource& vertexShader,
                                const Resource::ShaderResource& fragmentShader)
    {
        if (!bindingSet_)
            throw Error::Exception(Error::Code::RENDER, "Prepare scene resources before skybox resources");
        if (skyboxPipeline_)
            throw Error::Exception(Error::Code::RENDER, "Skybox resources are already prepared");
        if (vertexShader.words().empty() || fragmentShader.words().empty())
            throw Error::Exception(Error::Code::RENDER, "Skybox shaders must contain SPIR-V words");
        skyboxPipeline_ = std::make_unique<Vulkan::VulkanPipeline>(
            device_, VK_FORMAT_R16G16B16A16_SFLOAT, depthFormat_, bindingSet_->layout(), vertexShader.words(),
            fragmentShader.words(), VK_COMPARE_OP_LESS_OR_EQUAL, false, VK_CULL_MODE_NONE);
    }

    void Renderer::Impl::prepareBloomResources(const Resource::ShaderResource& prefilterShader,
                               const Resource::ShaderResource& downsampleShader,
                               const Resource::ShaderResource& upsampleShader)
    {
        if (!displayPass_ || displayVertexShader_.empty())
            throw Error::Exception(Error::Code::RENDER, "Prepare display resources before bloom resources");
        if (bloomPrefilterPass_)
            throw Error::Exception(Error::Code::RENDER, "Bloom resources are already prepared");
        if (prefilterShader.words().empty() || downsampleShader.words().empty() || upsampleShader.words().empty())
            throw Error::Exception(Error::Code::RENDER, "Bloom shaders must contain SPIR-V words");
        const SamplerDesc linearSampler{TextureFilter::Linear, TextureFilter::Linear, MipFilter::BaseLevel};
        const Vulkan::VulkanDisplayPassDesc hdrPassDesc{
            .outputFormat = VK_FORMAT_R16G16B16A16_SFLOAT,
            .samplerDesc = linearSampler,
            .addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .pushConstantSize = 16u,
            .samplerCount = 1u,
            .additiveBlend = false,
        };
        auto upsampleDesc = hdrPassDesc;
        upsampleDesc.additiveBlend = true;
        auto prefilter = std::make_unique<Vulkan::VulkanDisplayPass>(
            device_, hdrPassDesc, displayVertexShader_, prefilterShader.words());
        auto downsample = std::make_unique<Vulkan::VulkanDisplayPass>(
            device_, hdrPassDesc, displayVertexShader_, downsampleShader.words());
        auto upsample = std::make_unique<Vulkan::VulkanDisplayPass>(
            device_, upsampleDesc, displayVertexShader_, upsampleShader.words());
        bloomPrefilterPass_ = std::move(prefilter);
        bloomDownsamplePass_ = std::move(downsample);
        bloomUpsamplePass_ = std::move(upsample);
    }

    void Renderer::Impl::prepareDebugLineResources(const Resource::ShaderResource& vertexShader,
                                   const Resource::ShaderResource& fragmentShader)
    {
        if (!bindingSet_)
            throw Error::Exception(Error::Code::RENDER, "Prepare scene resources before debug line resources");
        if (debugLinePipeline_)
            throw Error::Exception(Error::Code::RENDER, "Debug line resources are already prepared");
        if (vertexShader.words().empty() || fragmentShader.words().empty())
            throw Error::Exception(Error::Code::RENDER, "Debug line shaders must contain SPIR-V words");
        debugLinePipeline_ = std::make_unique<Vulkan::VulkanPipeline>(
            device_, VK_FORMAT_R16G16B16A16_SFLOAT, depthFormat_, bindingSet_->layout(),
            vertexShader.words(), fragmentShader.words());
    }

    void Renderer::Impl::prepareOutlineResources(const Resource::ShaderResource& maskFragmentShader,
                                                 const Resource::ShaderResource& compositeFragmentShader)
    {
        if (!bindingSet_ || vertexShader_.empty())
            throw Error::Exception(Error::Code::RENDER, "Prepare scene resources before outline resources");
        if (!displayPass_ || displayVertexShader_.empty())
            throw Error::Exception(Error::Code::RENDER, "Prepare display resources before outline resources");
        if (outlineMaskPipeline_ || outlineCompositePass_)
            throw Error::Exception(Error::Code::RENDER, "Outline resources are already prepared");
        if (maskFragmentShader.words().empty() || compositeFragmentShader.words().empty())
            throw Error::Exception(Error::Code::RENDER, "Outline shaders must contain SPIR-V words");
        auto maskPipeline = std::make_unique<Vulkan::VulkanPipeline>(
            device_, VK_FORMAT_R8_UNORM, VK_FORMAT_UNDEFINED, bindingSet_->layout(), bindingSet_->materialLayout(),
            vertexShader_, maskFragmentShader.words(), false, VK_CULL_MODE_NONE, false);
        Vulkan::VulkanDisplayPassDesc compositeDesc{};
        compositeDesc.outputFormat = VK_FORMAT_R8G8B8A8_UNORM;
        compositeDesc.samplerDesc = {TextureFilter::Nearest, TextureFilter::Nearest, MipFilter::Nearest};
        compositeDesc.addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        compositeDesc.pushConstantSize = sizeof(Vulkan::VulkanOutlineParams);
        compositeDesc.samplerCount = 1u;
        compositeDesc.additiveBlend = false;
        auto compositePass = std::make_unique<Vulkan::VulkanDisplayPass>(
            device_, compositeDesc, displayVertexShader_, compositeFragmentShader.words());
        outlineMaskPipeline_ = std::move(maskPipeline);
        outlineCompositePass_ = std::move(compositePass);
    }

    void Renderer::Impl::prepareIblResources(const Texture& irradiance, const Texture& prefiltered, const Texture& brdfLut)
    {
        if (!bindingSet_)
            throw Error::Exception(Error::Code::RENDER, "Prepare scene resources before IBL resources");
        const auto resolveFloatTexture = [&](const Texture& handle, bool expectCubemap, const char* name) {
            auto resolved = handle.impl_.lock();
            if (!resolved || resolved->owner != &device_)
                throw Error::Exception(
                    Error::Code::RENDER,
                    fmt::format("IBL {} texture is invalid or belongs to another Renderer", name));
            if (!resolved->isFloat)
                throw Error::Exception(
                    Error::Code::RENDER,
                    fmt::format("IBL {} texture must use linear RGBA16F float format", name));
            if (resolved->isCubemap != expectCubemap)
                throw Error::Exception(
                    Error::Code::RENDER,
                    fmt::format("IBL {} texture dimensionality mismatch", name));
            return resolved;
        };
        auto irr = resolveFloatTexture(irradiance, true, "irradiance");
        auto pre = resolveFloatTexture(prefiltered, true, "prefiltered");
        auto lut = resolveFloatTexture(brdfLut, false, "BRDF LUT");

        scheduler_->waitForFrames();
        Vulkan::setObjectName(device_, VK_OBJECT_TYPE_IMAGE, Vulkan::debugObjectHandle(irr->image->handle()),
                              "Ibl.Irradiance");
        Vulkan::setObjectName(device_, VK_OBJECT_TYPE_IMAGE, Vulkan::debugObjectHandle(pre->image->handle()),
                              "Ibl.Prefiltered");
        Vulkan::setObjectName(device_, VK_OBJECT_TYPE_IMAGE, Vulkan::debugObjectHandle(lut->image->handle()),
                              "Ibl.BrdfLut");
        bindingSet_->setIblImages(irr->image.get(), pre->image.get(), lut->image.get());
        iblMaxPrefilteredLod_ = static_cast<float>(pre->image->mipLevels() - 1u);
        iblIrradiance_ = std::move(irr);
        iblPrefiltered_ = std::move(pre);
        iblBrdfLut_ = std::move(lut);
    }

    Material Renderer::Impl::createMaterial(const MaterialDesc& desc, const std::shared_ptr<GpuResources::Impl>& resources)
    {
        if (!bindingSet_)
            throw Error::Exception(Error::Code::RENDER, "Prepare scene shaders before creating materials");
        auto texture = desc.texture.impl_.lock();
        if (!texture || texture->owner != &device_)
            throw Error::Exception(Error::Code::RENDER, "Texture is invalid or belongs to another Renderer");
        if (texture->isFloat || texture->isCubemap)
            throw Error::Exception(Error::Code::RENDER, "Material base color texture must be a 2D RGBA8 texture");
        if (texture->colorSpace != TextureColorSpace::Srgb)
            throw Error::Exception(Error::Code::RENDER, "Material base color texture must use Srgb color space");

        const auto resolveOptionalTexture = [&](const Texture& handle, TextureColorSpace colorSpace,
                                                std::string_view name) {
            std::shared_ptr<Texture::Impl> resolved;
            if (!handle.isUnset())
            {
                resolved = handle.impl_.lock();
                if (!resolved || resolved->owner != &device_)
                    throw Error::Exception(
                        Error::Code::RENDER,
                        fmt::format("{} texture is invalid or belongs to another Renderer", name));
                if (resolved->isFloat || resolved->isCubemap)
                    throw Error::Exception(
                        Error::Code::RENDER,
                        fmt::format("{} texture must be a 2D RGBA8 texture", name));
                if (resolved->colorSpace != colorSpace)
                    throw Error::Exception(
                        Error::Code::RENDER,
                        fmt::format("{} texture must use {} color space", name,
                                    colorSpace == TextureColorSpace::Srgb ? "Srgb" : "Linear"));
            }
            return resolved;
        };
        auto normalTexture = resolveOptionalTexture(desc.normalTexture, TextureColorSpace::Linear, "Normal");
        auto mrTexture = resolveOptionalTexture(desc.metallicRoughnessTexture, TextureColorSpace::Linear,
                                                "Metallic-roughness");
        auto emissiveTexture = resolveOptionalTexture(desc.emissiveTexture, TextureColorSpace::Srgb, "Emissive");

        for (const auto value : desc.color)
            if (!std::isfinite(value) || value < 0.0f || value > 1.0f)
                throw Error::Exception(Error::Code::RENDER,
                                       "Material color must be finite linear RGB in [0, 1]");
        if (!std::isfinite(desc.normalScale) || desc.normalScale < 0.0f)
            throw Error::Exception(Error::Code::RENDER,
                                   "Material normal scale must be finite and nonnegative");
        if (!std::isfinite(desc.metallic) || desc.metallic < 0.0f || desc.metallic > 1.0f)
            throw Error::Exception(Error::Code::RENDER, "Material metallic factor must be finite in [0, 1]");
        if (!std::isfinite(desc.roughness) || desc.roughness < 0.0f || desc.roughness > 1.0f)
            throw Error::Exception(Error::Code::RENDER, "Material roughness factor must be finite in [0, 1]");
        if (desc.alphaMode != AlphaMode::Opaque && desc.alphaMode != AlphaMode::Mask &&
            desc.alphaMode != AlphaMode::Blend)
            throw Error::Exception(Error::Code::RENDER, "Material alphaMode is invalid");
        if (!std::isfinite(desc.alphaCutoff) || desc.alphaCutoff < 0.0f)
            throw Error::Exception(Error::Code::RENDER, "Material alphaCutoff must be finite and nonnegative");
        if (!std::isfinite(desc.baseAlpha) || desc.baseAlpha < 0.0f || desc.baseAlpha > 1.0f)
            throw Error::Exception(Error::Code::RENDER, "Material baseAlpha must be finite in [0, 1]");
        for (const auto value : desc.emissiveFactor)
            if (!std::isfinite(value) || value < 0.0f || value > 1.0f)
                throw Error::Exception(Error::Code::RENDER, "Material emissiveFactor must be finite in [0, 1]");
        if (desc.shading != ShadingMode::Unlit && desc.shading != ShadingMode::Lambert &&
            desc.shading != ShadingMode::Pbr)
            throw Error::Exception(Error::Code::RENDER, "Material shading mode is invalid");
        if ((desc.roughnessMode != MaterialParameterMode::TextureFactor &&
             desc.roughnessMode != MaterialParameterMode::FixedValue) ||
            (desc.metallicMode != MaterialParameterMode::TextureFactor &&
             desc.metallicMode != MaterialParameterMode::FixedValue))
            throw Error::Exception(Error::Code::RENDER, "Material parameter mode is invalid");

        const auto checkLinearFiltering = [&](const Vulkan::VulkanImage& image) {
            if (desc.sampler.minFilter == TextureFilter::Linear ||
                desc.sampler.magFilter == TextureFilter::Linear ||
                (desc.sampler.mipFilter == MipFilter::Linear && image.mipLevels() > 1))
            {
                VkFormatProperties properties{};
                vkGetPhysicalDeviceFormatProperties(device_.physicalDevice(), image.format(), &properties);
                if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
                    throw Error::Exception(Error::Code::RENDER,
                                           "Texture format does not support linear filtering");
            }
        };
        checkLinearFiltering(*texture->image);
        checkLinearFiltering(normalTexture ? *normalTexture->image : bindingSet_->normalFallback());
        checkLinearFiltering(mrTexture ? *mrTexture->image : bindingSet_->metallicRoughnessFallback());
        if (emissiveTexture)
            checkLinearFiltering(*emissiveTexture->image);

        auto material = std::make_shared<Material::Impl>(device_, std::move(texture), std::move(normalTexture),
                                                         std::move(mrTexture), std::move(emissiveTexture),
                                                         *bindingSet_, desc);
        std::erase_if(materials_, [](const auto& entry) { return entry.object.expired(); });
        materials_.push_back({material, resources ? nullptr : material});
        if (resources)
            resources->objects.push_back(material);
        Log::Registry::get("render").debug("Created material: linear RGB ({}, {}, {})", desc.color[0],
                                           desc.color[1], desc.color[2]);
        return Material(material);
    }

    Vulkan::VulkanShadowPipelines Renderer::Impl::prepareShadowPipelines(
        std::span<const Vulkan::VulkanShadowDrawItem> draws, VkFormat depthFormat)
    {
        Vulkan::VulkanShadowPipelines result{};
        const std::vector<uint32_t> noFragment;
        for (const auto& draw : draws)
        {
            const bool masked = draw.materialSet != VK_NULL_HANDLE;
            if (result[masked][0])
                continue;
            auto& pipelines = shadowPipelines_[depthFormat][masked];
            if (!pipelines[0])
                pipelines = makePipelines(
                    VK_FORMAT_UNDEFINED, depthFormat, bindingSet_->layout(),
                    masked ? bindingSet_->materialLayout() : VK_NULL_HANDLE,
                    masked ? shadowMaskVertexShader_ : shadowVertexShader_,
                    masked ? shadowMaskFragmentShader_ : noFragment);
            result[masked] = {pipelines[0].get(), pipelines[1].get()};
        }
        return result;
    }

    GpuResources Renderer::createResources()
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createResources();
    }

    Mesh Renderer::createMesh(GpuResources& resources, std::span<const MeshVertex> vertices,
                              std::span<const uint32_t> indices)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createMesh(vertices, indices, impl_->checkResources(resources));
    }

    Texture Renderer::createTexture(GpuResources& resources, const Resource::TextureResource& texture,
                                    TextureMipMode mipMode, TextureColorSpace colorSpace)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createTexture(texture, mipMode, colorSpace, impl_->checkResources(resources));
    }

    Texture Renderer::createTexture(const Resource::FloatTextureResource& texture)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createTexture(texture);
    }

    Texture Renderer::createTexture(GpuResources& resources, const Resource::FloatTextureResource& texture)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createTexture(texture, impl_->checkResources(resources));
    }

    Material Renderer::createMaterial(GpuResources& resources, const MaterialDesc& desc)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createMaterial(desc, impl_->checkResources(resources));
    }

    Mesh Renderer::createMesh(std::span<const MeshVertex> vertices, std::span<const uint32_t> indices)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createMesh(vertices, indices);
    }

    Texture Renderer::createTexture(const Resource::TextureResource& texture, TextureMipMode mipMode,
                                    TextureColorSpace colorSpace)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createTexture(texture, mipMode, colorSpace);
    }

    void Renderer::prepareSceneResources(const Resource::ShaderResource& vertexShader,
                                         const Resource::ShaderResource& fragmentShader)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareSceneResources(vertexShader, fragmentShader);
    }

    void Renderer::prepareShadowResources(const Resource::ShaderResource& vertexShader)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareShadowResources(vertexShader);
    }

    void Renderer::prepareShadowResources(const Resource::ShaderResource& vertexShader,
                                          const Resource::ShaderResource& maskVertex,
                                          const Resource::ShaderResource& maskFragment)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareShadowResources(vertexShader, &maskVertex, &maskFragment);
    }

    void Renderer::prepareDisplayResources(const Resource::ShaderResource& vertexShader,
                                           const Resource::ShaderResource& fragmentShader)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareDisplayResources(vertexShader, fragmentShader);
    }

    void Renderer::prepareSsaoResources(const Resource::ShaderResource& ssaoFrag, const Resource::ShaderResource& blurFrag)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareSsaoResources(ssaoFrag, blurFrag);
    }

    void Renderer::prepareFxaaResources(const Resource::ShaderResource& fragmentShader)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareFxaaResources(fragmentShader);
    }

    void Renderer::prepareSkyboxResources(const Resource::ShaderResource& vertexShader,
                                          const Resource::ShaderResource& fragmentShader)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareSkyboxResources(vertexShader, fragmentShader);
    }

    void Renderer::prepareBloomResources(const Resource::ShaderResource& prefilterShader,
                                         const Resource::ShaderResource& downsampleShader,
                                         const Resource::ShaderResource& upsampleShader)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareBloomResources(prefilterShader, downsampleShader, upsampleShader);
    }

    void Renderer::prepareDebugLineResources(const Resource::ShaderResource& vertexShader,
                                             const Resource::ShaderResource& fragmentShader)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareDebugLineResources(vertexShader, fragmentShader);
    }

    void Renderer::prepareOutlineResources(const Resource::ShaderResource& maskFragmentShader,
                                           const Resource::ShaderResource& compositeFragmentShader)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareOutlineResources(maskFragmentShader, compositeFragmentShader);
    }

    void Renderer::prepareIblResources(const Texture& irradiance, const Texture& prefiltered,
                                       const Texture& brdfLut)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->prepareIblResources(irradiance, prefiltered, brdfLut);
    }

    Material Renderer::createMaterial(const MaterialDesc& desc)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->createMaterial(desc);
    }
}  // namespace Incubator::Render
