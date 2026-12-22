#include "runtime/render/detail/renderer_impl.h"

#include "runtime/core/math/frustum.h"
#include "runtime/render/vulkan/vulkan_debug_utils.h"

namespace Incubator::Render
{
    Renderer::Impl::Impl(Window::Window& window, RendererValidationMode validationMode)
        : window_(window),
          instance_(requiredRendererInstanceExtensions(), toVulkanValidationMode(validationMode)),
          surface_(instance_, window_),
          device_(instance_, surface_)
    {
        depthFormat_ = device_.findDepthFormat();
        constexpr std::array<const char*, Vulkan::VulkanFrameScheduler::FRAME_COUNT> UBO_NAMES{
            "FrameData.Ubo[0]", "FrameData.Ubo[1]"};
        constexpr std::array<const char*, Vulkan::VulkanFrameScheduler::FRAME_COUNT> SSBO_NAMES{
            "ObjectData.Ssbo[0]", "ObjectData.Ssbo[1]"};
        for (size_t index = 0; index < uniformBuffers_.size(); ++index)
        {
            uniformBuffers_[index] = std::make_shared<Vulkan::VulkanBuffer>(
                device_, sizeof(Vulkan::VulkanFrameUniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            Vulkan::setObjectName(device_, VK_OBJECT_TYPE_BUFFER,
                                  Vulkan::debugObjectHandle(uniformBuffers_[index]->handle()), UBO_NAMES[index]);
            instanceBuffers_[index] = std::make_shared<Vulkan::VulkanBuffer>(
                device_, INITIAL_INSTANCE_CAPACITY * sizeof(Vulkan::VulkanObjectData),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            Vulkan::setObjectName(device_, VK_OBJECT_TYPE_BUFFER,
                                  Vulkan::debugObjectHandle(instanceBuffers_[index]->handle()), SSBO_NAMES[index]);
        }
        scheduler_ = std::make_unique<Vulkan::VulkanFrameScheduler>(device_);
        imguiRenderer_ = std::make_unique<Integration::ImGuiRenderer>(window_);
        int width = 0;
        int height = 0;
        window_.getFramebufferSize(width, height);
        if (width > 0 && height > 0)
            rebuild(width, height, "initialization");
    }

    Renderer::Impl::~Impl()
    {
        // 先沿原有关闭路径完成 GPU 工作，再撤销外部组；设备和材质布局此时仍有效。
        scheduler_.reset();
        uiTextures_.clear();
        imguiRenderer_.reset();
        for (auto& entry : resourceGroups_)
            if (auto group = entry.lock())
            {
                group->objects.clear();
                group->owner = nullptr;
            }
    }

    bool Renderer::Impl::prepareFrame()
    {
        int width = 0;
        int height = 0;
        window_.getFramebufferSize(width, height);
        if (width <= 0 || height <= 0 || window_.isIconified())
            return false;

        const bool sizeChanged = requestedWidth_ != width || requestedHeight_ != height;
        const char* rebuildReason = !swapchain_     ? "initialization"
                                    : needsRebuild_ ? "status recovery"
                                                    : "framebuffer size changed";
        if ((!swapchain_ || needsRebuild_ || sizeChanged) && !rebuild(width, height, rebuildReason))
            return false;
        return swapchain_ && swapchain_->handle() != VK_NULL_HANDLE;
    }

    std::optional<FrameExtent> Renderer::Impl::beginUiFrame()
    {
        if (!prepareFrame())
            return std::nullopt;
        imguiRenderer_->beginFrame();
        // 上一轮 UI 绘制数据已失效，提交过的绑定由相应帧槽继续持有。
        std::erase_if(uiTextures_, [](const auto& entry) { return entry.second->retired; });
        const auto extent = swapchain_->extent();
        return FrameExtent{extent.width, extent.height};
    }

    void Renderer::Impl::uploadInstanceBuffer(std::shared_ptr<Vulkan::VulkanBuffer>& slot,
                                              Vulkan::VulkanBindingSet* bindings, uint32_t frameIndex,
                                              std::span<const Vulkan::VulkanObjectData> objects, const char* debugName)
    {
        if (objects.empty())
            return;
        const size_t currentCapacity = slot ? size_t(slot->size() / sizeof(Vulkan::VulkanObjectData)) : 0u;
        if (!slot || objects.size() > currentCapacity)
        {
            size_t nextCapacity = std::max<size_t>(INITIAL_INSTANCE_CAPACITY, currentCapacity);
            while (nextCapacity < objects.size())
            {
                if (nextCapacity > std::numeric_limits<size_t>::max() / 2u)
                    throw Error::Exception(Error::Code::RENDER, "Instance buffer capacity overflow");
                nextCapacity *= 2u;
            }
            if (nextCapacity > std::numeric_limits<VkDeviceSize>::max() / sizeof(Vulkan::VulkanObjectData))
                throw Error::Exception(Error::Code::RENDER, "Instance buffer byte size overflow");
            auto grown = std::make_shared<Vulkan::VulkanBuffer>(
                device_, static_cast<VkDeviceSize>(nextCapacity) * sizeof(Vulkan::VulkanObjectData),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if (debugName)
            {
                Vulkan::setObjectName(device_, VK_OBJECT_TYPE_BUFFER, Vulkan::debugObjectHandle(grown->handle()),
                                      debugName);
            }
            slot = std::move(grown);
            if (bindings)
                bindings->setInstanceBuffer(frameIndex, *slot);
        }
        slot->write(0, std::as_bytes(objects));
    }

    std::vector<Vulkan::VulkanDrawItem> Renderer::Impl::resolveDraws(const FrameInput& input,
                                                     std::vector<std::shared_ptr<void>>& inFlightResources,
                                                     const ScenePipelines& pipelines)
    {
        std::vector<Vulkan::VulkanDrawItem> draws;
        draws.reserve(input.draws.size());
        inFlightResources.reserve(input.draws.size() * 2 + 1);
        // 投影可能直接采用裁剪空间坐标。使用 XY 定向补偿不同的 Y 轴约定。
        const bool invertProjectionWinding = glm::determinant(glm::dmat2(input.camera.projection)) > 0.0;
        for (const auto& draw : input.draws)
        {
            auto gpuMesh = draw.mesh.impl_.lock();
            if (!gpuMesh || gpuMesh->owner != &device_)
                throw Error::Exception(Error::Code::RENDER, "Mesh is invalid or belongs to another Renderer");
            auto gpuMaterial = draw.material.impl_.lock();
            if (!gpuMaterial || gpuMaterial->owner != &device_)
                throw Error::Exception(Error::Code::RENDER,
                                       "Material is invalid or belongs to another Renderer");
            const auto object = objectData(draw.model);
            const auto frontFace = invertProjectionWinding != (object.tangentParams.x < 0.0f)
                                       ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
            const bool isBlend = gpuMaterial->description.alphaMode == AlphaMode::Blend;
            const auto& pair = isBlend ? pipelines.blend : pipelines.solid;
            draws.push_back({gpuMesh->vertexBuffer->handle(), gpuMesh->indexBuffer->handle(),
                             gpuMesh->indexCount, gpuMaterial->binding.descriptorSet(),
                             object, pair[gpuMaterial->description.doubleSided].get(), frontFace, isBlend});
            inFlightResources.push_back(std::move(gpuMesh));
            inFlightResources.push_back(std::move(gpuMaterial));
        }
        return draws;
    }

    std::vector<Vulkan::VulkanShadowDrawItem> Renderer::Impl::resolveShadowDraws(const FrameInput& input,
                                                                 std::vector<std::shared_ptr<void>>& resources)
    {
        std::vector<Vulkan::VulkanShadowDrawItem> draws;
        draws.reserve(input.shadowDraws.size());
        for (const auto& draw : input.shadowDraws)
        {
            // 未指定材质的旧调用方仍可提交双面实心投射物。
            auto material = draw.material.impl_.lock();
            if ((!material && !draw.material.isUnset()) || (material && material->owner != &device_))
                throw Error::Exception(Error::Code::RENDER,
                                       "Shadow material is invalid or belongs to another Renderer");
            if (material && material->description.alphaMode == AlphaMode::Blend)
                continue;
            auto mesh = draw.mesh.impl_.lock();
            if (!mesh || mesh->owner != &device_)
                throw Error::Exception(Error::Code::RENDER,
                                       "Shadow mesh is invalid or belongs to another Renderer");
            const bool masked = material && material->description.alphaMode == AlphaMode::Mask;
            if (masked && shadowMaskVertexShader_.empty())
                throw Error::Exception(Error::Code::RENDER, "Prepare shadow mask shaders before drawing masks");
            const bool doubleSided = !material || material->description.doubleSided;
            const auto frontFace = glm::determinant(glm::dmat3(draw.model)) < 0.0
                                       ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
            const std::optional<Math::Aabb> worldBounds =
                mesh->localBounds ? mesh->localBounds->transformed(draw.model) : std::nullopt;
            draws.push_back({mesh->vertexBuffer->handle(), mesh->indexBuffer->handle(), mesh->indexCount,
                             draw.model, masked ? material->binding.descriptorSet() : VK_NULL_HANDLE,
                             doubleSided, frontFace, 0u, worldBounds});
            resources.push_back(std::move(mesh));
            if (material)
                resources.push_back(std::move(material));
        }
        return draws;
    }

    Renderer::Impl::ShadowPassStats Renderer::Impl::recordShadowPass(
        VkCommandBuffer cmd, Vulkan::VulkanShadowTarget& target, VkDescriptorSet frameSet,
        std::span<const Vulkan::VulkanShadowDrawItem> draws, const Vulkan::VulkanShadowPipelines& pipelines,
        uint32_t baseIndex, std::span<const glm::mat4> layerViewProjections)
    {
        ShadowPassStats stats{};
        std::vector<Vulkan::VulkanShadowDrawItem> culledDraws;
        culledDraws.reserve(draws.size());
        target.record(cmd, [&](VkCommandBuffer depth, uint32_t layer) {
            std::span<const Vulkan::VulkanShadowDrawItem> layerDraws = draws;
            if (layer < layerViewProjections.size())
            {
                const Math::Frustum frustum(layerViewProjections[layer]);
                culledDraws.clear();
                for (const auto& draw : draws)
                {
                    if (!draw.worldBounds || frustum.intersects(*draw.worldBounds))
                        culledDraws.push_back(draw);
                }
                layerDraws = culledDraws;
            }
            stats.instanceCount += static_cast<uint32_t>(layerDraws.size());
            stats.drawCallCount +=
                Vulkan::VulkanCommandList::drawShadow(depth, frameSet, layerDraws, pipelines, baseIndex + layer);
        });
        return stats;
    }

    uint32_t Renderer::Impl::recordHdrSceneDraws(VkCommandBuffer cmd, VkDescriptorSet frameSet,
                                                 const std::vector<Vulkan::VulkanDrawItem>& draws, bool drawSkybox)
    {
        if (!drawSkybox)
        {
            return draws.empty() ? 0u
                                 : Vulkan::VulkanCommandList::drawIndexed(cmd, *hdrPipelines_.solid[0], frameSet, draws);
        }
        const auto recordSkybox = [&]() {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skyboxPipeline_->handle());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skyboxPipeline_->layout(), 0, 1,
                                    &frameSet, 0, nullptr);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        };
        const auto isSolid = [](const auto& item) { return !item.alphaBlend; };
        const auto firstBlend = std::find_if_not(draws.begin(), draws.end(), isSolid);
        if (firstBlend == draws.end())
        {
            const uint32_t drawCalls =
                draws.empty() ? 0u
                              : Vulkan::VulkanCommandList::drawIndexed(cmd, *hdrPipelines_.solid[0], frameSet, draws);
            recordSkybox();
            return drawCalls;
        }
        // 生产路径已通过 sortSceneDraws 将不透明/镂空排在半透明之前，满足分区时直接零拷贝切分两段录制。
        if (std::is_partitioned(firstBlend, draws.end(), isSolid))
        {
            const auto solidCount = static_cast<size_t>(std::distance(draws.begin(), firstBlend));
            const std::span<const Vulkan::VulkanDrawItem> allDraws(draws);
            const auto solidDraws = allDraws.first(solidCount);
            const auto blendDraws = allDraws.subspan(solidCount);
            uint32_t drawCalls = 0u;
            if (!solidDraws.empty())
                drawCalls += Vulkan::VulkanCommandList::drawIndexed(cmd, *hdrPipelines_.solid[0], frameSet, solidDraws);
            recordSkybox();
            if (!blendDraws.empty())
                drawCalls += Vulkan::VulkanCommandList::drawIndexed(cmd, *hdrPipelines_.solid[0], frameSet, blendDraws);
            return drawCalls;
        }
        std::vector<Vulkan::VulkanDrawItem> solidDraws;
        std::vector<Vulkan::VulkanDrawItem> blendDraws;
        solidDraws.reserve(draws.size());
        blendDraws.reserve(draws.size());
        for (const auto& item : draws)
        {
            if (item.alphaBlend)
                blendDraws.push_back(item);
            else
                solidDraws.push_back(item);
        }
        uint32_t drawCalls = 0u;
        if (!solidDraws.empty())
            drawCalls += Vulkan::VulkanCommandList::drawIndexed(cmd, *hdrPipelines_.solid[0], frameSet, solidDraws);
        recordSkybox();
        if (!blendDraws.empty())
            drawCalls += Vulkan::VulkanCommandList::drawIndexed(cmd, *hdrPipelines_.solid[0], frameSet, blendDraws);
        return drawCalls;
    }

    std::vector<Vulkan::VulkanDebugLineVertex> Renderer::Impl::buildDebugLineVertices(
        std::span<const DebugLine> lines)
    {
        std::vector<Vulkan::VulkanDebugLineVertex> vertices;
        vertices.reserve(lines.size() * 2u);
        const auto finiteVec3 = [](const glm::vec3& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        for (const auto& line : lines)
        {
            if (!finiteVec3(line.start) || !finiteVec3(line.end) || !finiteVec3(line.color) ||
                line.color.r < 0.0f || line.color.g < 0.0f || line.color.b < 0.0f ||
                !std::isfinite(line.alpha) || line.alpha < 0.0f || line.alpha > 1.0f)
                throw Error::Exception(Error::Code::RENDER,
                                       "DebugLine endpoints must be finite, color nonnegative, and alpha in [0, 1]");
            const glm::vec4 rgba(line.color, line.alpha);
            vertices.push_back({line.start, rgba});
            vertices.push_back({line.end, rgba});
        }
        return vertices;
    }

    std::shared_ptr<Vulkan::VulkanBuffer> Renderer::Impl::ensureDebugLineBuffer(
        std::shared_ptr<Vulkan::VulkanBuffer>& slot, std::span<const Vulkan::VulkanDebugLineVertex> vertices)
    {
        if (vertices.empty())
            return {};
        const VkDeviceSize requiredBytes = vertices.size() * sizeof(Vulkan::VulkanDebugLineVertex);
        if (!slot || slot->size() < requiredBytes)
        {
            const VkDeviceSize capacity = std::max<VkDeviceSize>(requiredBytes, 4096u);
            slot = std::make_shared<Vulkan::VulkanBuffer>(
                device_, capacity, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }
        slot->write(0, std::as_bytes(vertices));
        return slot;
    }

    void Renderer::Impl::recordDebugLines(VkCommandBuffer cmd, VkDescriptorSet frameSet, const Vulkan::VulkanBuffer& buffer,
                          uint32_t vertexCount)
    {
        if (!debugLinePipeline_ || vertexCount == 0u)
            return;
        const VkBuffer vb = buffer.handle();
        const VkDeviceSize offset = 0;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, debugLinePipeline_->handle());
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, debugLinePipeline_->layout(), 0, 1,
                                &frameSet, 0, nullptr);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &offset);
        vkCmdDraw(cmd, vertexCount, 1, 0, 0);
    }

    void Renderer::Impl::drawFrame(const FrameInput& input, const std::array<float, 4>& clearColor,
                   const std::function<void(void*)>& recordUi)
    {
        if (input.iblEnabled && !iblIrradiance_)
            throw Error::Exception(Error::Code::RENDER, "Prepare IBL resources before enabling IBL");
        const auto frame = Vulkan::makeFrameUniform(input, iblMaxPrefilteredLod_);
        if (input.shadow || frame.spotShadowParams.y > 0.0f)
            throw Error::Exception(Error::Code::RENDER,
                                   "Shadows require drawSceneTarget; drawFrame does not support shadows");
        std::vector<std::shared_ptr<void>> inFlightResources;
        if (recordUi)
        {
            int width, height;
            window_.getFramebufferSize(width, height);
            // UI 数据中的描述符只属于当前后端，重建延后到下一轮 UI 开始前。
            if (needsRebuild_ || width != requestedWidth_ || height != requestedHeight_)
                return;
        }
        if (!prepareFrame())
            return;
        const auto extent = swapchain_->extent();
        if (input.extent != FrameExtent{extent.width, extent.height})
            return;
        const auto& pipelines = selectScenePipelines(input, false);
        auto draws = resolveDraws(input, inFlightResources, pipelines);
        Vulkan::sortSceneDraws(draws);
        std::vector<Vulkan::VulkanObjectData> instanceData;
        instanceData.reserve(draws.size());
        for (size_t i = 0; i < draws.size(); ++i)
        {
            draws[i].instanceOffset = static_cast<uint32_t>(i);
            instanceData.push_back(draws[i].object);
        }
        if (recordUi)
            retainUiTextures(inFlightResources);

        const uint32_t frameIndex = scheduler_->currentFrameIndex();
        constexpr std::array<const char*, Vulkan::VulkanFrameScheduler::FRAME_COUNT> SSBO_NAMES{
            "ObjectData.Ssbo[0]", "ObjectData.Ssbo[1]"};
        scheduler_->waitForCurrentFrame();
        uniformBuffers_[frameIndex]->write(0, std::as_bytes(std::span(&frame, 1)));
        uploadInstanceBuffer(instanceBuffers_[frameIndex], bindingSet_.get(), frameIndex, instanceData,
                             SSBO_NAMES[frameIndex]);
        if (bindingSet_)
        {
            bindingSet_->setShadowImage(frameIndex);
            bindingSet_->setSpotShadowImage(frameIndex);
        }

        VkClearColorValue color{};
        color.float32[0] = clearColor[0];
        color.float32[1] = clearColor[1];
        color.float32[2] = clearColor[2];
        color.float32[3] = clearColor[3];
        inFlightResources.push_back(uniformBuffers_[frameIndex]);
        inFlightResources.push_back(instanceBuffers_[frameIndex]);
        if (!scheduler_->renderAndPresent(
                *swapchain_, color,
                [&](VkCommandBuffer commandBuffer) {
                    if (!draws.empty())
                        Vulkan::VulkanCommandList::drawIndexed(commandBuffer, *pipelines.solid[0],
                                                               bindingSet_->descriptorSet(frameIndex), draws);
                    if (recordUi)
                    {
                        Vulkan::ScopedCommandLabel uiLabel(device_, commandBuffer, "ImGui Composite",
                                                           Vulkan::ScopedCommandLabel::UI_COLOR);
                        recordUi(static_cast<void*>(commandBuffer));
                    }
                },
                inFlightResources))
            needsRebuild_ = true;
    }

    SceneOutput Renderer::Impl::prepareSceneTarget(FrameExtent extent, bool fxaa)
    {
        SceneOutput output;
        if (!extent.width || !extent.height)
            return output;
        scheduler_->waitForCurrentFrame();
        const auto frameIndex = scheduler_->currentFrameIndex();
        auto& slot = sceneTargets_[frameIndex];
        if (!slot || slot->target->color().extent().width != extent.width ||
            slot->target->color().extent().height != extent.height)
        {
            const bool firstCreation = !slot;
            auto next = std::make_shared<SceneOutput::Impl>();
            next->owner = &device_;
            next->target = std::make_unique<Vulkan::VulkanSceneTarget>(
                device_, VkExtent2D{extent.width, extent.height}, depthFormat_,
                VK_FORMAT_R16G16B16A16_SFLOAT, true);
            imguiRenderer_->releaseSceneImage(frameIndex);
            slot = std::move(next);
            if (firstCreation)
                Log::Registry::get("render").debug(
                    "Scene target created: slot {}, {}x{}, color format {}, depth format {}",
                    frameIndex, extent.width, extent.height, static_cast<int>(slot->target->color().format()),
                    static_cast<int>(depthFormat_));
        }
        if (fxaa)
            slot->target->ensureFxaaTarget();
        output.impl_ = slot;
        output.extent_ = extent;
        output.fxaaEnabled_ = fxaa;
        return output;
    }

    uint64_t Renderer::Impl::sceneImage(const SceneOutput& output)
    {
        const auto target = output.impl_.lock();
        const auto slot = scheduler_->currentFrameIndex();
        if (!target || target->owner != &device_ || target != sceneTargets_[slot])
            throw Error::Exception(Error::Code::RENDER, "Invalid current scene output");
        return Detail::ImGuiVulkanAccess::sceneImage(*imguiRenderer_, slot,
                                                     target->target->color(output.fxaaEnabled()).view(),
                                                     output.fxaaEnabled());
    }

    void Renderer::Impl::drawSceneTarget(const SceneOutput& output, const FrameInput& input,
                                         const std::array<float, 4>& clearColor, const std::function<void(void*)>& ui)
    {
        auto target = output.impl_.lock();
        const auto index = scheduler_->currentFrameIndex();
        if (!target || target->owner != &device_ || target != sceneTargets_[index] ||
            output.extent() != input.extent)
            throw Error::Exception(Error::Code::RENDER, "Invalid current scene output");
        if (!displayPass_)
            throw Error::Exception(Error::Code::RENDER, "Prepare display shaders before drawSceneTarget");
        if (output.fxaaEnabled() && !fxaaPass_)
            throw Error::Exception(Error::Code::RENDER, "Prepare FXAA resources before drawSceneTarget with FXAA");
        if (input.display.toneMapping != ToneMappingMode::Off &&
            input.display.toneMapping != ToneMappingMode::Reinhard &&
            input.display.toneMapping != ToneMappingMode::AcesFilmic)
            throw Error::Exception(Error::Code::RENDER, "Invalid tone mapping mode");
        if (!std::isfinite(input.display.exposureEv) ||
            input.display.exposureEv < DisplaySettings::MIN_EXPOSURE_EV ||
            input.display.exposureEv > DisplaySettings::MAX_EXPOSURE_EV)
            throw Error::Exception(Error::Code::RENDER, "Exposure EV is out of range");
        if (!input.display.valid())
            throw Error::Exception(Error::Code::RENDER, "Bloom or SSAO display settings are out of range");
        if (input.iblEnabled && !iblIrradiance_)
            throw Error::Exception(Error::Code::RENDER, "Prepare IBL resources before enabling IBL");
        const auto frame = Vulkan::makeFrameUniform(input, iblMaxPrefilteredLod_);
        std::vector<std::shared_ptr<void>> resources;
        if (!input.draws.empty() || !input.debugLines.empty())
        {
            if (!bindingSet_)
                throw Error::Exception(Error::Code::RENDER, "Prepare scene shaders first");
            if (!input.draws.empty())
                ensureHdrPipelines();
        }
        if (!input.debugLines.empty() && !debugLinePipeline_)
            throw Error::Exception(Error::Code::RENDER,
                                   "Prepare debug line resources before submitting debug lines");
        if (!input.outlineDraws.empty() && (!outlineMaskPipeline_ || !outlineCompositePass_))
            throw Error::Exception(Error::Code::RENDER,
                                   "Prepare outline resources before submitting outline draws");
        auto draws = resolveDraws(input, resources, selectScenePipelines(input, true));
        std::vector<Vulkan::VulkanDrawItem> outlineDraws;
        if (!input.outlineDraws.empty())
        {
            outlineDraws.reserve(input.outlineDraws.size());
            for (const auto& draw : input.outlineDraws)
            {
                auto gpuMesh = draw.mesh.impl_.lock();
                if (!gpuMesh || gpuMesh->owner != &device_)
                    throw Error::Exception(Error::Code::RENDER, "Outline mesh is invalid or belongs to another Renderer");
                auto gpuMaterial = draw.material.impl_.lock();
                if (!gpuMaterial || gpuMaterial->owner != &device_)
                    throw Error::Exception(Error::Code::RENDER,
                                           "Outline material is invalid or belongs to another Renderer");
                outlineDraws.push_back({gpuMesh->vertexBuffer->handle(), gpuMesh->indexBuffer->handle(),
                                        gpuMesh->indexCount, gpuMaterial->binding.descriptorSet(),
                                        objectData(draw.model), outlineMaskPipeline_.get(),
                                        VK_FRONT_FACE_COUNTER_CLOCKWISE, false});
                resources.push_back(std::move(gpuMesh));
                resources.push_back(std::move(gpuMaterial));
            }
        }
        const auto debugVertices = buildDebugLineVertices(input.debugLines);
        const bool drawSkybox =
            input.display.skyboxEnabled && iblIrradiance_ != nullptr && skyboxPipeline_ != nullptr;
        const bool doBloom = input.display.bloomEnabled && input.display.bloomIntensity > 0.0f &&
                             bloomPrefilterPass_ != nullptr && bloomDownsamplePass_ != nullptr &&
                             bloomUpsamplePass_ != nullptr;
        std::vector<Vulkan::VulkanShadowDrawItem> shadowDraws;
        const auto spotCount = static_cast<uint32_t>(frame.spotShadowParams.y);
        if (input.shadow || spotCount != 0)
        {
            if (shadowVertexShader_.empty())
                throw Error::Exception(Error::Code::RENDER, "Prepare shadow vertex shader before enabling shadows");
            shadowDraws = resolveShadowDraws(input, resources);
        }
        int width, height;
        window_.getFramebufferSize(width, height);
        // UI 命令已生成；尺寸变化时丢弃本帧，下轮开始前再重建后端及绑定。
        if (needsRebuild_ || width != requestedWidth_ || height != requestedHeight_)
            return;
        Vulkan::sortSceneDraws(draws);
        Vulkan::sortSceneDraws(outlineDraws);
        Vulkan::sortShadowDraws(shadowDraws);
        std::vector<Vulkan::VulkanObjectData> instanceData;
        instanceData.reserve(draws.size() + outlineDraws.size() + shadowDraws.size());
        for (auto& draw : draws)
        {
            draw.instanceOffset = static_cast<uint32_t>(instanceData.size());
            instanceData.push_back(draw.object);
        }
        for (auto& draw : outlineDraws)
        {
            draw.instanceOffset = static_cast<uint32_t>(instanceData.size());
            instanceData.push_back(draw.object);
        }
        for (auto& draw : shadowDraws)
        {
            draw.instanceOffset = static_cast<uint32_t>(instanceData.size());
            instanceData.push_back(Vulkan::VulkanObjectData{draw.model, {}, {}});
        }
        constexpr std::array<const char*, Vulkan::VulkanFrameScheduler::FRAME_COUNT> SSBO_NAMES{
            "ObjectData.Ssbo[0]", "ObjectData.Ssbo[1]"};
        scheduler_->waitForCurrentFrame();
        if (bindingSet_)
        {
            uniformBuffers_[index]->write(0, std::as_bytes(std::span(&frame, 1)));
            uploadInstanceBuffer(instanceBuffers_[index], bindingSet_.get(), index, instanceData, SSBO_NAMES[index]);
        }
        auto debugBuffer = ensureDebugLineBuffer(debugLineBuffers_[index], debugVertices);
        if (debugBuffer)
            resources.push_back(debugBuffer);
        const auto prepareTarget = [&](auto& slot, uint32_t resolution, uint32_t layers, const char* debugName) {
            if (!slot || slot->resolution() != resolution || slot->layerCount() != layers)
                slot = std::make_shared<Vulkan::VulkanShadowTarget>(device_, resolution, layers, debugName);
            resources.push_back(slot);
            return slot.get();
        };
        auto* shadow = input.shadow
                           ? prepareTarget(shadowTargets_[index], input.shadow->resolution, input.shadow->cascadeCount,
                                           "ShadowTarget.DirectionalDepth")
                           : nullptr;
        auto* spotShadow = spotCount ? prepareTarget(spotShadowTargets_[index], input.spotShadowResolution, spotCount,
                                                     "ShadowTarget.SpotDepthArray")
                                     : nullptr;
        const auto shadowPipelines = shadow ? prepareShadowPipelines(shadowDraws, shadow->image().format())
                                            : Vulkan::VulkanShadowPipelines{};
        const auto spotPipelines = spotShadow ? prepareShadowPipelines(shadowDraws, spotShadow->image().format())
                                              : Vulkan::VulkanShadowPipelines{};
        if (bindingSet_)
        {
            bindingSet_->setShadowImage(index, shadow ? &shadow->image() : nullptr);
            bindingSet_->setSpotShadowImage(index, spotShadow ? &spotShadow->image() : nullptr);
        }
        resources.push_back(target);
        resources.push_back(uniformBuffers_[index]);
        resources.push_back(instanceBuffers_[index]);
        if (ui)
            retainUiTextures(resources);
        VkClearColorValue clear{};
        std::copy(clearColor.begin(), clearColor.end(), clear.float32);
        const Vulkan::VulkanDisplayParams displayParams{
            clearColor,
            static_cast<uint32_t>(input.display.toneMapping),
            std::exp2(input.display.exposureEv),
            doBloom ? input.display.bloomIntensity : 0.0f,
            0u};
        const Vulkan::VulkanBloomParams bloomParams{
            doBloom,
            input.display.bloomThreshold,
            input.display.bloomIntensity,
            bloomPrefilterPass_.get(),
            bloomDownsamplePass_.get(),
            bloomUpsamplePass_.get()};
        Vulkan::VulkanSsaoParams ssao;
        if (input.display.ssaoEnabled && input.display.ssaoIntensity > 0.0f && ssaoPass_)
        {
            const auto rows = glm::transpose(input.camera.projection);
            ssao = {ssaoPass_.get(), ssaoBlurPass_.get(),
                    {glm::inverse(input.camera.projection), rows[0], rows[1], rows[3],
                     {input.display.ssaoRadius, input.display.ssaoBias, input.display.ssaoIntensity, 0.0f}},
                    !ssaoTargetLogged_[index]};
        }
        const Vulkan::VulkanOutlineParams outlineParams{
            input.outlineColor,
            1.0f / float(std::max(1u, input.extent.width)),
            1.0f / float(std::max(1u, input.extent.height)),
            2.0f,
            0.0f};
        const bool doOutline = !outlineDraws.empty() && bindingSet_ && outlineCompositePass_;
        Vulkan::ViewportSampleInput sampleInput{static_cast<uint32_t>(draws.size()), 0u, 0u, 0u};
        if (!scheduler_->renderAndPresent(
                *swapchain_, clear,
                [&](VkCommandBuffer cmd) {
                    if (ui)
                    {
                        Vulkan::ScopedCommandLabel uiLabel(device_, cmd, "ImGui Composite",
                                                           Vulkan::ScopedCommandLabel::UI_COLOR);
                        ui(static_cast<void*>(cmd));
                    }
                },
                resources,
                [&](VkCommandBuffer cmd, Vulkan::ViewportTimestampRecorder* timestamps) {
                    if (shadow)
                    {
                        Vulkan::ScopedCommandLabel shadowLabel(device_, cmd, "Shadow (Directional)",
                                                               Vulkan::ScopedCommandLabel::SHADOW_COLOR);
                        Vulkan::ScopedViewportPassTimestamp shadowTimestamp(
                            timestamps, Vulkan::ViewportTimestampPass::DirectionalShadow);
                        const auto layerProjections =
                            std::span<const glm::mat4>(frame.cascadeViewProjections).first(shadow->layerCount());
                        const auto passStats = recordShadowPass(cmd, *shadow, bindingSet_->descriptorSet(index),
                                                                shadowDraws, shadowPipelines, 0, layerProjections);
                        sampleInput.shadowDrawCount += passStats.instanceCount;
                        sampleInput.shadowDrawCallCount += passStats.drawCallCount;
                    }
                    if (spotShadow)
                    {
                        Vulkan::ScopedCommandLabel spotLabel(device_, cmd, "Shadow (Spot)",
                                                             Vulkan::ScopedCommandLabel::SHADOW_COLOR);
                        Vulkan::ScopedViewportPassTimestamp spotTimestamp(
                            timestamps, Vulkan::ViewportTimestampPass::SpotShadow);
                        const auto layerProjections =
                            std::span<const glm::mat4>(frame.spotShadowViewProjections).first(spotCount);
                        const auto passStats =
                            recordShadowPass(cmd, *spotShadow, bindingSet_->descriptorSet(index), shadowDraws,
                                             spotPipelines, MAX_SHADOW_CASCADES, layerProjections);
                        sampleInput.shadowDrawCount += passStats.instanceCount;
                        sampleInput.shadowDrawCallCount += passStats.drawCallCount;
                    }
                    std::function<void(VkCommandBuffer)> drawOutlineMask;
                    if (doOutline)
                    {
                        drawOutlineMask = [&](VkCommandBuffer maskCmd) {
                            Vulkan::VulkanCommandList::drawIndexed(maskCmd, *outlineMaskPipeline_,
                                                                   bindingSet_->descriptorSet(index), outlineDraws);
                        };
                    }
                    target->target->record(cmd, *displayPass_, displayParams,
                                           [&](VkCommandBuffer scene) {
                                               if (bindingSet_)
                                               {
                                                   sampleInput.sceneDrawCallCount += recordHdrSceneDraws(
                                                       scene, bindingSet_->descriptorSet(index), draws, drawSkybox);
                                                   if (debugBuffer)
                                                       recordDebugLines(
                                                           scene, bindingSet_->descriptorSet(index),
                                                           *debugBuffer,
                                                           static_cast<uint32_t>(debugVertices.size()));
                                               }
                                           },
                                           output.fxaaEnabled() ? fxaaPass_.get() : nullptr, bloomParams,
                                           doOutline ? outlineCompositePass_.get() : nullptr, drawOutlineMask,
                                           outlineParams, ssao, timestamps);
                    if (ssao.occlusionPass && ssao.blurPass)
                        ssaoTargetLogged_[index] = true;
                },
                &sampleInput))
        {
            needsRebuild_ = true;
            return;
        }
        lastSubmittedOutput_ = target;
        lastSubmittedFxaa_ = output.fxaaEnabled();
    }

    ViewportStats Renderer::Impl::lastViewportStats() const noexcept
    {
        ViewportStats stats;
        stats.gpuTimestampAvailable = scheduler_->supportsTimestamps();
        if (const auto& sample = scheduler_->lastCompletedViewportSample())
        {
            stats.hasCompletedSample = true;
            stats.gpuTimeMs = sample->gpuTimeMs;
            stats.passTimings = sample->passTimings;
            stats.sceneDrawCount = sample->sceneDrawCount;
            stats.sceneDrawCallCount = sample->sceneDrawCallCount;
            stats.shadowDrawCount = sample->shadowDrawCount;
            stats.shadowDrawCallCount = sample->shadowDrawCallCount;
        }
        return stats;
    }

    GpuMemoryStats Renderer::Impl::memoryStats() const
    {
        GpuMemoryStats stats;
        for (const auto& entry : meshes_)
        {
            if (const auto mesh = entry.object.lock())
            {
                ++stats.meshCount;
                if (mesh->vertexBuffer)
                    stats.meshBytes += mesh->vertexBuffer->allocationSize();
                if (mesh->indexBuffer)
                    stats.meshBytes += mesh->indexBuffer->allocationSize();
            }
        }
        for (const auto& entry : textures_)
        {
            if (const auto texture = entry.object.lock())
            {
                ++stats.textureCount;
                if (texture->image)
                    stats.textureBytes += texture->image->allocationSize();
            }
        }
        for (const auto& target : sceneTargets_)
        {
            if (target && target->target)
                stats.renderTargetBytes += target->target->allocationSize();
        }
        if (lastSubmittedOutput_ && lastSubmittedOutput_->target && lastSubmittedOutput_ != sceneTargets_[0] &&
            lastSubmittedOutput_ != sceneTargets_[1])
        {
            stats.renderTargetBytes += lastSubmittedOutput_->target->allocationSize();
        }
        for (const auto& shadow : shadowTargets_)
        {
            if (shadow)
                stats.renderTargetBytes += shadow->allocationSize();
        }
        for (const auto& spotShadow : spotShadowTargets_)
        {
            if (spotShadow)
                stats.renderTargetBytes += spotShadow->allocationSize();
        }
        if (scheduler_)
            stats.renderTargetBytes += scheduler_->depthAttachmentsAllocationSize();

        for (const auto& ubo : uniformBuffers_)
        {
            if (ubo)
                stats.uniformAndMiscBytes += ubo->allocationSize();
        }
        for (const auto& ssbo : instanceBuffers_)
        {
            if (ssbo)
                stats.uniformAndMiscBytes += ssbo->allocationSize();
        }
        for (const auto& debugBuffer : debugLineBuffers_)
        {
            if (debugBuffer)
                stats.uniformAndMiscBytes += debugBuffer->allocationSize();
        }
        if (thumbnailUniform_)
            stats.uniformAndMiscBytes += thumbnailUniform_->allocationSize();
        if (thumbnailInstanceBuffer_)
            stats.uniformAndMiscBytes += thumbnailInstanceBuffer_->allocationSize();
        for (const auto& entry : materials_)
        {
            if (const auto material = entry.object.lock())
                stats.uniformAndMiscBytes += material->binding.uniformAllocationSize();
        }
        if (bindingSet_)
            stats.uniformAndMiscBytes += bindingSet_->fallbackAllocationSize();
        if (displayPass_)
            stats.uniformAndMiscBytes += displayPass_->fallbackAllocationSize();

        stats.totalAllocatedBytes =
            stats.meshBytes + stats.textureBytes + stats.renderTargetBytes + stats.uniformAndMiscBytes;
        if (const auto budget = device_.queryDeviceLocalMemoryBudget())
        {
            stats.deviceUsageBytes = budget->usageBytes;
            stats.deviceBudgetBytes = budget->budgetBytes;
        }
        return stats;
    }

    uint64_t Renderer::Impl::completedViewportSampleCount() const noexcept
    {
        return scheduler_->completedViewportSampleCount();
    }

    Integration::ImGuiRenderer& Renderer::Impl::imgui()
    {
        return *imguiRenderer_;
    }

    bool Renderer::Impl::rebuild(int width, int height, const char* reason)
    {
        scheduler_->waitForFrames();
        scheduler_->waitForPresentation();
        const VkFormat previousFormat = swapchain_ ? swapchain_->format() : VK_FORMAT_UNDEFINED;
        bool recreated = false;
        if (swapchain_)
        {
            recreated = swapchain_->recreate(width, height);
        }
        else
        {
            swapchain_ = std::make_unique<Vulkan::VulkanSwapchain>(device_, surface_, width, height);
            recreated = swapchain_->handle() != VK_NULL_HANDLE;
        }
        if (!recreated || swapchain_->handle() == VK_NULL_HANDLE)
        {
            needsRebuild_ = true;
            return false;
        }

        if (swapchain_->handle() != VK_NULL_HANDLE)
        {
            scheduler_->initializeSwapchainImages(swapchain_->imageCount(), swapchain_->extent(), depthFormat_);
            if (bindingSet_ && (!scenePipelines_.solid[0] || previousFormat != swapchain_->format()))
            {
                scenePipelines_ = makeScenePipelines(
                    swapchain_->format(), depthFormat_, bindingSet_->layout(),
                    bindingSet_->materialLayout(), vertexShader_, fragmentShader_);
                sceneWireframePipelines_ = {};
            }
            Detail::ImGuiVulkanAccess::initializeVulkan(*imguiRenderer_, instance_.handle(), device_.physicalDevice(),
                                                        device_.handle(), device_.queueFamilies().graphics,
                                                        device_.graphicsQueue(), swapchain_->format(), depthFormat_,
                                                        swapchain_->imageCount());
        }
        requestedWidth_ = width;
        requestedHeight_ = height;
        needsRebuild_ = false;
        Log::Registry::get("render").info(
            "Swapchain {}: {}x{}, format {}, colorSpace {}, {} images, present mode FIFO", reason,
            swapchain_->extent().width, swapchain_->extent().height, static_cast<int>(swapchain_->format()),
            static_cast<int>(swapchain_->colorSpace()), swapchain_->imageCount());
        return true;
    }

    bool GpuResources::valid() const noexcept
    {
        return impl_ && impl_->owner;
    }

    Renderer::Renderer(Window::Window& window, RendererValidationMode validationMode)
        : impl_(std::make_unique<Impl>(window, validationMode))
    {}

    Renderer::~Renderer() = default;

    Renderer::Renderer(Renderer&&) noexcept = default;

    Renderer& Renderer::operator=(Renderer&&) noexcept = default;


    std::optional<FrameExtent> Renderer::beginUiFrame()
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->beginUiFrame();
    }

    void Renderer::drawFrame(const FrameInput& input, const std::array<float, 4>& clearColor,
                             const std::function<void(void*)>& recordUi)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->drawFrame(input, clearColor, recordUi);
    }

    void Renderer::setUiStyleCallback(std::function<void()> callback)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->imgui().setStyleCallback(std::move(callback));
    }

    Integration::ImGuiRenderer& Renderer::imgui()
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->imgui();
    }

    SceneOutput Renderer::prepareSceneTarget(FrameExtent extent, bool fxaa)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->prepareSceneTarget(extent, fxaa);
    }

    void Renderer::drawSceneTarget(const SceneOutput& output, const FrameInput& input,
                                   const std::array<float, 4>& color, const std::function<void(void*)>& ui)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        impl_->drawSceneTarget(output, input, color, ui);
    }

    uint64_t Renderer::sceneImage(const SceneOutput& output)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->sceneImage(output);
    }

    uint64_t Renderer::registerUiTexture(const Texture& texture)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->registerUiTexture(texture);
    }

    void Renderer::unregisterUiTexture(uint64_t textureId) noexcept
    {
        if (impl_)
            impl_->unregisterUiTexture(textureId);
    }

    std::optional<Texture> Renderer::renderThumbnail(GpuResources& resources, const FrameInput& input,
                                                      const std::array<float, 4>& clearColor, FrameExtent extent)
    {
        if (!impl_)
            throw Error::Exception(Error::Code::RENDER, "Renderer has been moved from");
        return impl_->renderThumbnail(impl_->checkResources(resources), input, clearColor, extent);
    }

    ViewportStats Renderer::lastViewportStats() const noexcept
    {
        if (!impl_)
            return {};
        return impl_->lastViewportStats();
    }

    GpuMemoryStats Renderer::memoryStats() const
    {
        if (!impl_)
            return {};
        return impl_->memoryStats();
    }

    bool Renderer::wireframeSupported() const noexcept
    {
        return impl_ && impl_->wireframeSupported();
    }
}  // namespace Incubator::Render
