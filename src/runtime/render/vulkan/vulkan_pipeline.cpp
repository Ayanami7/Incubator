#include "runtime/render/vulkan/vulkan_pipeline.h"

#include <array>
#include <cstddef>
#include <glm/mat4x4.hpp>
#include <iterator>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/render/mesh.h"
#include "runtime/render/vulkan/vulkan_command_list.h"
#include "runtime/render/vulkan/vulkan_device.h"

namespace Incubator
{
    namespace Render
    {
        namespace Vulkan
        {
            namespace
            {
                void checkVk(VkResult result, const char* operation)
                {
                    if (result != VK_SUCCESS)
                    {
                        throw Error::Exception(Error::Code::RENDER, fmt::format("{} failed with VkResult {}", operation,
                                                                                static_cast<int>(result)));
                    }
                }
            }  // namespace

            VulkanPipeline::VulkanPipeline(const VulkanDevice& device, VkFormat colorFormat, VkFormat depthFormat,
                                           VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout materialLayout,
                                           const std::vector<uint32_t>& vertexShader,
                                           const std::vector<uint32_t>& fragmentShader, bool linearHdrOutput,
                                           VkCullModeFlags cullMode, bool alphaBlend, VkPolygonMode polygonMode)
                : device_(device), colorFormat_(colorFormat), depthFormat_(depthFormat)
            {
                initPipeline(frameLayout, materialLayout, vertexShader, fragmentShader, linearHdrOutput, cullMode,
                             alphaBlend, false, false, VK_COMPARE_OP_LESS, !alphaBlend, polygonMode);
            }

            VulkanPipeline::VulkanPipeline(const VulkanDevice& device, VkFormat colorFormat, VkFormat depthFormat,
                                           VkDescriptorSetLayout frameLayout, const std::vector<uint32_t>& vertexShader,
                                           const std::vector<uint32_t>& fragmentShader, VkCompareOp depthCompareOp,
                                           bool depthWriteEnable, VkCullModeFlags cullMode)
                : device_(device), colorFormat_(colorFormat), depthFormat_(depthFormat)
            {
                initPipeline(frameLayout, VK_NULL_HANDLE, vertexShader, fragmentShader, true, cullMode, false, true,
                             false, depthCompareOp, depthWriteEnable);
            }

            VulkanPipeline::VulkanPipeline(const VulkanDevice& device, VkFormat colorFormat, VkFormat depthFormat,
                                           VkDescriptorSetLayout frameLayout, const std::vector<uint32_t>& vertexShader,
                                           const std::vector<uint32_t>& fragmentShader)
                : device_(device), colorFormat_(colorFormat), depthFormat_(depthFormat)
            {
                initPipeline(frameLayout, VK_NULL_HANDLE, vertexShader, fragmentShader, true, VK_CULL_MODE_NONE, true,
                             false, true, VK_COMPARE_OP_LESS_OR_EQUAL, false);
            }

            void VulkanPipeline::initPipeline(VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout materialLayout,
                                              const std::vector<uint32_t>& vertexShader,
                                              const std::vector<uint32_t>& fragmentShader, bool linearHdrOutput,
                                              VkCullModeFlags cullMode, bool alphaBlend, bool vertexless,
                                              bool debugLines, VkCompareOp depthCompareOp, bool depthWriteEnable,
                                              VkPolygonMode polygonMode)
            {
                const bool depthOnly = colorFormat_ == VK_FORMAT_UNDEFINED;
                const bool hasFragment = !fragmentShader.empty();
                VkShaderModule vertexModule = VK_NULL_HANDLE;
                VkShaderModule fragmentModule = VK_NULL_HANDLE;
                try
                {
                    VkShaderModuleCreateInfo moduleInfo{};
                    moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
                    moduleInfo.codeSize = vertexShader.size() * sizeof(uint32_t);
                    moduleInfo.pCode = vertexShader.data();
                    checkVk(vkCreateShaderModule(device_.handle(), &moduleInfo, nullptr, &vertexModule),
                            "vkCreateShaderModule(vertex)");
                    if (hasFragment)
                    {
                        moduleInfo.codeSize = fragmentShader.size() * sizeof(uint32_t);
                        moduleInfo.pCode = fragmentShader.data();
                        checkVk(vkCreateShaderModule(device_.handle(), &moduleInfo, nullptr, &fragmentModule),
                                "vkCreateShaderModule(fragment)");
                    }

                    VkPipelineLayoutCreateInfo layoutInfo{};
                    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
                    const std::array layouts{frameLayout, materialLayout};
                    layoutInfo.setLayoutCount = materialLayout == VK_NULL_HANDLE ? 1u : uint32_t(layouts.size());
                    layoutInfo.pSetLayouts = layouts.data();
                    const bool hasDynamicFrontFace = !vertexless && !debugLines;
                    const bool hasShadowPushConstants = hasDynamicFrontFace && depthOnly;
                    const VkPushConstantRange shadowPushRange{
                        VK_SHADER_STAGE_VERTEX_BIT, 0, uint32_t(sizeof(VulkanShadowPushConstants))};
                    layoutInfo.pushConstantRangeCount = hasShadowPushConstants ? 1u : 0u;
                    layoutInfo.pPushConstantRanges = hasShadowPushConstants ? &shadowPushRange : nullptr;
                    checkVk(vkCreatePipelineLayout(device_.handle(), &layoutInfo, nullptr, &layout_),
                            "vkCreatePipelineLayout");

                    const VkBool32 hdrSpecialization = linearHdrOutput ? VK_TRUE : VK_FALSE;
                    const VkSpecializationMapEntry specializationEntry{0, 0, sizeof(VkBool32)};
                    const VkSpecializationInfo specializationInfo{1, &specializationEntry, sizeof(VkBool32),
                                                                  &hdrSpecialization};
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
                        result[1].pSpecializationInfo =
                            (depthOnly || !hasDynamicFrontFace) ? nullptr : &specializationInfo;
                        return result;
                    }();

                    VkPipelineVertexInputStateCreateInfo vertexInput{};
                    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
                    const VkVertexInputBindingDescription vertexBinding{0, sizeof(MeshVertex),
                                                                        VK_VERTEX_INPUT_RATE_VERTEX};
                    constexpr VkVertexInputAttributeDescription vertexAttributes[] = {
                        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(MeshVertex, position)},
                        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(MeshVertex, uv)},
                        {2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(MeshVertex, normal)},
                        {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshVertex, tangent)}};
                    const VkVertexInputBindingDescription debugBinding{0, sizeof(VulkanDebugLineVertex),
                                                                       VK_VERTEX_INPUT_RATE_VERTEX};
                    constexpr VkVertexInputAttributeDescription debugAttributes[] = {
                        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(VulkanDebugLineVertex, position)},
                        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(VulkanDebugLineVertex, color)}};
                    if (debugLines)
                    {
                        vertexInput.vertexBindingDescriptionCount = 1;
                        vertexInput.pVertexBindingDescriptions = &debugBinding;
                        vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(std::size(debugAttributes));
                        vertexInput.pVertexAttributeDescriptions = debugAttributes;
                    }
                    else if (!vertexless)
                    {
                        vertexInput.vertexBindingDescriptionCount = 1;
                        vertexInput.pVertexBindingDescriptions = &vertexBinding;
                        vertexInput.vertexAttributeDescriptionCount =
                            depthOnly ? (hasFragment ? 2u : 1u) : static_cast<uint32_t>(std::size(vertexAttributes));
                        vertexInput.pVertexAttributeDescriptions = vertexAttributes;
                    }
                    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
                    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
                    inputAssembly.topology =
                        debugLines ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                    VkPipelineViewportStateCreateInfo viewport{};
                    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
                    viewport.viewportCount = 1;
                    viewport.scissorCount = 1;
                    constexpr VkDynamicState dynamicStates[] = {
                        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_FRONT_FACE};
                    VkPipelineDynamicStateCreateInfo dynamic{};
                    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
                    dynamic.dynamicStateCount =
                        hasDynamicFrontFace ? static_cast<uint32_t>(std::size(dynamicStates)) : 2u;
                    dynamic.pDynamicStates = dynamicStates;
                    VkPipelineRasterizationStateCreateInfo rasterization{};
                    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
                    rasterization.polygonMode = polygonMode;
                    rasterization.cullMode = cullMode;
                    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
                    rasterization.lineWidth = 1.0f;
                    VkPipelineMultisampleStateCreateInfo multisample{};
                    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
                    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
                    const bool hasDepth = depthFormat_ != VK_FORMAT_UNDEFINED;
                    VkPipelineDepthStencilStateCreateInfo depthStencil{};
                    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
                    depthStencil.depthTestEnable = hasDepth ? VK_TRUE : VK_FALSE;
                    depthStencil.depthWriteEnable =
                        (!hasDepth || (!depthOnly && (!depthWriteEnable || alphaBlend))) ? VK_FALSE : VK_TRUE;
                    depthStencil.depthCompareOp = depthCompareOp;
                    VkPipelineColorBlendAttachmentState blendAttachment{};
                    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                    if (!depthOnly && alphaBlend)
                    {
                        blendAttachment.blendEnable = VK_TRUE;
                        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                        blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
                        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                        blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
                    }
                    VkPipelineColorBlendStateCreateInfo blend{};
                    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
                    blend.attachmentCount = depthOnly ? 0u : 1u;
                    blend.pAttachments = &blendAttachment;
                    VkPipelineRenderingCreateInfo rendering{};
                    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
                    rendering.colorAttachmentCount = depthOnly ? 0u : 1u;
                    rendering.pColorAttachmentFormats = &colorFormat_;
                    rendering.depthAttachmentFormat = depthFormat_;

                    VkGraphicsPipelineCreateInfo pipelineInfo{};
                    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                    pipelineInfo.pNext = &rendering;
                    pipelineInfo.stageCount = hasFragment ? static_cast<uint32_t>(stages.size()) : 1u;
                    pipelineInfo.pStages = stages.data();
                    pipelineInfo.pVertexInputState = &vertexInput;
                    pipelineInfo.pInputAssemblyState = &inputAssembly;
                    pipelineInfo.pViewportState = &viewport;
                    pipelineInfo.pRasterizationState = &rasterization;
                    pipelineInfo.pMultisampleState = &multisample;
                    pipelineInfo.pDepthStencilState = &depthStencil;
                    pipelineInfo.pColorBlendState = &blend;
                    pipelineInfo.pDynamicState = &dynamic;
                    pipelineInfo.layout = layout_;
                    checkVk(vkCreateGraphicsPipelines(device_.handle(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                                      &pipeline_),
                            "vkCreateGraphicsPipelines");
                    if (!vertexless)
                    {
                        Log::Registry::get("render.vulkan")
                            .debug(
                                "Created graphics pipeline: color format {}, depth format {}, "
                                "vertex SPIR-V {} bytes, fragment SPIR-V {} bytes",
                                static_cast<int>(colorFormat_), static_cast<int>(depthFormat_),
                                vertexShader.size() * sizeof(uint32_t), fragmentShader.size() * sizeof(uint32_t));
                    }
                }
                catch (...)
                {
                    if (pipeline_ != VK_NULL_HANDLE)
                        vkDestroyPipeline(device_.handle(), pipeline_, nullptr);
                    if (layout_ != VK_NULL_HANDLE)
                        vkDestroyPipelineLayout(device_.handle(), layout_, nullptr);
                    if (fragmentModule != VK_NULL_HANDLE)
                        vkDestroyShaderModule(device_.handle(), fragmentModule, nullptr);
                    if (vertexModule != VK_NULL_HANDLE)
                        vkDestroyShaderModule(device_.handle(), vertexModule, nullptr);
                    throw;
                }
                vkDestroyShaderModule(device_.handle(), fragmentModule, nullptr);
                vkDestroyShaderModule(device_.handle(), vertexModule, nullptr);
            }

            VulkanPipeline::~VulkanPipeline()
            {
                if (pipeline_ != VK_NULL_HANDLE)
                    vkDestroyPipeline(device_.handle(), pipeline_, nullptr);
                if (layout_ != VK_NULL_HANDLE)
                    vkDestroyPipelineLayout(device_.handle(), layout_, nullptr);
            }

            VkPipeline VulkanPipeline::handle() const noexcept
            {
                return pipeline_;
            }

            VkPipelineLayout VulkanPipeline::layout() const noexcept
            {
                return layout_;
            }

            VkFormat VulkanPipeline::colorFormat() const noexcept
            {
                return colorFormat_;
            }
        }  // namespace Vulkan
    }  // namespace Render
}  // namespace Incubator
