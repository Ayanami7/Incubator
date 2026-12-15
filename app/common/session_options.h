#pragma once

#include <array>
#include <string>

#include "runtime/platform/window/window.h"
#include "runtime/render/renderer.h"

namespace Incubator::App
{
    /// @brief 窗口会话创建参数，不包含场景内容或交互状态。
    struct SessionOptions
    {
        Window::WindowDesc window = [] {
            Window::WindowDesc desc;
            desc.width = 1920;
            desc.height = 1080;
            return desc;
        }();
        Render::RendererValidationMode validation = Render::RendererValidationMode::Disabled;
        std::string vertexShader = "shaders/forward.vert.spv";
        std::string fragmentShader = "shaders/forward.frag.spv";
        std::string displayVertexShader = "shaders/display.vert.spv";
        std::string displayFragmentShader = "shaders/display.frag.spv";
        std::string fxaaFragmentShader = "shaders/fxaa.frag.spv";
        std::string shadowVertexShader = "shaders/shadow.vert.spv";
        std::string shadowMaskVertexShader = "shaders/shadow_mask.vert.spv";
        std::string shadowMaskFragmentShader = "shaders/shadow_mask.frag.spv";
        std::string skyboxVertexShader = "shaders/skybox.vert.spv";
        std::string skyboxFragmentShader = "shaders/skybox.frag.spv";
        std::string bloomPrefilterShader = "shaders/bloom_prefilter.frag.spv";
        std::string bloomDownsampleShader = "shaders/bloom_downsample.frag.spv";
        std::string bloomUpsampleShader = "shaders/bloom_upsample.frag.spv";
        std::string debugLineVertexShader = "shaders/debug_line.vert.spv";
        std::string debugLineFragmentShader = "shaders/debug_line.frag.spv";
        std::string outlineMaskFragmentShader = "shaders/outline_mask.frag.spv";
        std::string outlineCompositeFragmentShader = "shaders/outline_composite.frag.spv";
        std::string iblIrradiance = "ibl/studio_irradiance.ktx";
        std::string iblPrefiltered = "ibl/studio_prefiltered.ktx";
        std::string iblBrdfLut = "ibl/studio_brdf_lut.ktx";
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1};
        std::string ssaoFragmentShader = "shaders/ssao.frag.spv";
        std::string ssaoBlurFragmentShader = "shaders/ssao_blur.frag.spv";
        std::string iblEquirectFragmentShader = "shaders/ibl_equirect_to_cube.frag.spv";
        std::string iblIrradianceFragmentShader = "shaders/ibl_irradiance.frag.spv";
        std::string iblPrefilterFragmentShader = "shaders/ibl_prefilter.frag.spv";
        /// @brief 引擎内置只读资产目录（Shader、默认 IBL 等），UTF-8 路径。
        std::string engineAssetRoot = "assets";
        /// @brief 当前打开项目的资产目录（模型、纹理、自定义 HDRI 等），UTF-8 路径。
        std::string projectAssetRoot = "assets";
    };
}  // namespace Incubator::App
