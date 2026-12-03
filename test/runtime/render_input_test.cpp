#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <span>

#include "runtime/core/error/error.h"
#include "runtime/render/vulkan/vulkan_binding_set.h"
#include "runtime/render/vulkan/vulkan_debug_utils.h"
#include "runtime/render/vulkan/vulkan_device.h"
#include "runtime/render/vulkan/vulkan_frame_scheduler.h"
#include "runtime/render/vulkan/vulkan_image.h"
#include "runtime/render/vulkan/vulkan_shadow_target.h"
#include "runtime/render/vulkan/vulkan_swapchain.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Render;
    using namespace Incubator::Render::Vulkan;

    TEST(RenderFrameInputTest, SsaoDisplaySettingsDefaultAndRejectOutOfRangeValues)
    {
        const DisplaySettings defaults;
        EXPECT_FALSE(defaults.ssaoEnabled);
        EXPECT_FLOAT_EQ(defaults.ssaoRadius, 0.5f);
        EXPECT_FLOAT_EQ(defaults.ssaoBias, 0.025f);
        EXPECT_FLOAT_EQ(defaults.ssaoIntensity, 1.0f);
        ASSERT_TRUE(defaults.valid());

        const auto checkRange = [&](float DisplaySettings::*field, float minimum, float maximum) {
            auto display = defaults;
            display.ssaoEnabled = true;
            for (const float value : {minimum, maximum})
            {
                display.*field = value;
                EXPECT_TRUE(display.valid()) << value;
            }
            for (const float value : {std::nextafter(minimum, -1.0f), std::nextafter(maximum, maximum + 1.0f),
                                      std::numeric_limits<float>::quiet_NaN(),
                                      std::numeric_limits<float>::infinity(),
                                      -std::numeric_limits<float>::infinity()})
            {
                display.*field = value;
                EXPECT_FALSE(display.valid()) << value;
            }
        };
        checkRange(&DisplaySettings::ssaoRadius, 0.05f, 5.0f);
        checkRange(&DisplaySettings::ssaoBias, 0.0f, 0.5f);
        checkRange(&DisplaySettings::ssaoIntensity, 0.0f, 4.0f);
    }

    TEST(RenderFrameInputTest, SpotShadowProjectionMapsConeAndZeroToOneDepth)
    {
        LocalLight spot;
        spot.type = LocalLightType::Spot;
        spot.position = {1, 2, 3};
        spot.direction = {0, -2, 0};
        spot.range = 10.0f;
        const auto matrix = makeSpotShadowViewProjection(spot);
        const auto project = [&](const glm::vec3& relative) {
            const auto clip = matrix * glm::vec4(spot.position + relative, 1.0f);
            return glm::vec3(clip) / clip.w;
        };
        const auto nearPoint = project({0, -0.1f, 0});
        EXPECT_NEAR(nearPoint.x, 0.0f, 1e-5f);
        EXPECT_NEAR(nearPoint.y, 0.0f, 1e-5f);
        EXPECT_NEAR(nearPoint.z, 0.0f, 1e-5f);
        EXPECT_NEAR(project({0, -spot.range, 0}).z, 1.0f, 1e-5f);
        EXPECT_NEAR(project({0, -2.0f, 2.0f * std::tan(spot.outerConeAngle)}).y, -1.0f, 1e-5f);
    }

    TEST(RenderFrameInputTest, SpotShadowSlotsAreIndependentAndOnlyFirstFourEligibleLightsArePacked)
    {
        FrameInput input{{64, 64}, {glm::mat4(1), glm::mat4(1)}, {}};
        EXPECT_EQ(input.spotShadowResolution, 512u);
        EXPECT_FLOAT_EQ(input.spotShadowDepthBias, 0.001f);
        EXPECT_FLOAT_EQ(input.spotShadowNormalBias, 0.02f);
        input.spotShadowResolution = 256u;
        input.spotShadowDepthBias = 0.004f;
        input.spotShadowNormalBias = 0.03f;
        LocalLight point;
        point.castShadow = true;
        auto spot = point;
        spot.type = LocalLightType::Spot;
        auto disabled = spot;
        disabled.enabled = false;
        auto withoutShadow = spot;
        withoutShadow.castShadow = false;
        auto zeroIntensity = spot;
        zeroIntensity.intensity = 0.0f;
        input.lighting.localLights = {point, disabled, withoutShadow, zeroIntensity};
        EXPECT_FALSE(hasActiveSpotShadow(input.lighting));
        EXPECT_EQ(makeFrameUniform(input).spotShadowParams, glm::vec4(0.0f));
        for (uint32_t i = 0; i <= MAX_SPOT_SHADOWS; ++i)
        {
            spot.position.x = static_cast<float>(i);
            input.lighting.localLights.push_back(spot);
        }
        EXPECT_TRUE(hasActiveSpotShadow(input.lighting));
        const auto packed = makeFrameUniform(input);
        EXPECT_EQ(packed.shadowParams, glm::vec4(0.0f));
        EXPECT_EQ(packed.spotShadowParams, glm::vec4(0.004f, 4.0f, 0.03f, 256.0f));
        ASSERT_EQ(packed.localLightMeta.x, 7u);
        EXPECT_FLOAT_EQ(packed.localLights[0].coneParams.z, -1.0f);
        EXPECT_FLOAT_EQ(packed.localLights[1].coneParams.z, -1.0f);
        for (uint32_t i = 0; i < MAX_SPOT_SHADOWS; ++i)
        {
            EXPECT_FLOAT_EQ(packed.localLights[i + 2].coneParams.z, static_cast<float>(i));
            EXPECT_EQ(packed.spotShadowViewProjections[i], makeSpotShadowViewProjection(input.lighting.localLights[i + 4]));
        }
        EXPECT_FLOAT_EQ(packed.localLights[6].coneParams.z, -1.0f);
        EXPECT_FLOAT_EQ(packed.localLights[7].coneParams.z, -1.0f);
        input.spotShadowResolution = 4096u;
        EXPECT_THROW(makeFrameUniform(input), Error::Exception);
        input.spotShadowResolution = 2048u;
        EXPECT_NO_THROW(makeFrameUniform(input));
        input.spotShadowNormalBias = std::numeric_limits<float>::infinity();
        EXPECT_THROW(makeFrameUniform(input), Error::Exception);
    }

    TEST(RenderFrameInputTest, CascadeBlendRatioValidatesAndPacksIntoFrameUniform)
    {
        ShadowSettings settings;
        EXPECT_FLOAT_EQ(settings.cascadeBlendRatio, 0.0f);
        EXPECT_FLOAT_EQ(ShadowFrame{}.cascadeBlendRatio, 0.0f);
        settings.enabled = true;
        settings.cascadeCount = 2;
        FrameInput input{{64, 64}, {glm::mat4(1), glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 9.0f)}, {}};
        const auto direction = input.lighting.direction;
        const Math::Aabb bounds{{-1, -1, -4}, {1, 1, -1}};
        const auto fixed = [&] { return makeShadowFrame(settings, direction); };
        const auto fitted = [&] { return makeShadowFrameForBounds(settings, direction, bounds); };
        const auto cascaded = [&] { return makeCascadedShadowFrame(settings, direction, input.camera, 1.0f, 9.0f); };
        const auto expectConfig = [](const auto& call) {
            try
            {
                (void)call();
                ADD_FAILURE() << "Invalid cascade blend ratio accepted";
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::CONFIG);
            }
        };
        for (const float ratio : {0.0f, 0.2f, 0.5f})
        {
            settings.cascadeBlendRatio = ratio;
            for (const auto& frame : {fixed(), fitted(), cascaded()})
            {
                ASSERT_TRUE(frame);
                EXPECT_FLOAT_EQ(frame->cascadeBlendRatio, ratio);
                input.shadow = frame;
                EXPECT_FLOAT_EQ(makeFrameUniform(input).shadowMeta.z, ratio);
            }
        }
        for (const float ratio : {-0.01f, 0.51f, std::numeric_limits<float>::quiet_NaN(),
                                  std::numeric_limits<float>::infinity()})
        {
            settings.cascadeBlendRatio = ratio;
            expectConfig(fixed);
            expectConfig(fitted);
            expectConfig(cascaded);
            input.shadow->cascadeBlendRatio = ratio;
            expectConfig([&] { return makeFrameUniform(input); });
        }
    }

    TEST(RenderFrameInputTest, CascadeFitCoversPreviousTransitionBandWithUnchangedSplits)
    {
        ShadowSettings settings;
        settings.enabled = true;
        settings.cascadeCount = 2;
        settings.cascadeSplitLambda = 0.0f;
        const CameraMatrices camera{glm::mat4(1), glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 9.0f)};
        const glm::vec3 direction{1, 0, 0};
        const auto hard = makeCascadedShadowFrame(settings, direction, camera, 1.0f, 9.0f);
        settings.cascadeBlendRatio = 0.5f;
        const auto blended = makeCascadedShadowFrame(settings, direction, camera, 1.0f, 9.0f);
        ASSERT_TRUE(hard && blended);
        EXPECT_EQ(hard->cascadeSplits, blended->cascadeSplits);
        EXPECT_EQ(hard->cascadeViewProjections[0], blended->cascadeViewProjections[0]);

        const float start = blended->cascadeSplits[0] * (1.0f - settings.cascadeBlendRatio);
        EXPECT_GT(std::abs((hard->cascadeViewProjections[1] * glm::vec4(0, 0, -start, 1)).x), 1.0f);
        for (float x : {-1.0f, 1.0f})
            for (float y : {-1.0f, 1.0f})
            {
                const auto clip = blended->cascadeViewProjections[1] * glm::vec4(x, y, -start, 1);
                EXPECT_LE(std::abs(clip.x), clip.w);
                EXPECT_LE(std::abs(clip.y), clip.w);
                EXPECT_GE(clip.z, 0.0f);
                EXPECT_LE(clip.z, clip.w);
            }
    }

    TEST(RenderFrameInputTest, FrameUniformPacksOwnedLightingAndUnitPropagationDirection)
    {
        FrameInput input{{800, 600}, {glm::mat4(1), glm::mat4(2)}, {}};
        const auto defaults = makeFrameUniform(input);
        EXPECT_EQ(defaults.lightDirectionIntensity, glm::vec4(0, 0, -1, 1));
        EXPECT_EQ(defaults.lightColorAmbient, glm::vec4(1, 1, 1, 0.1f));
        EXPECT_EQ(defaults.cascadeViewProjections[0], glm::mat4(1));
        EXPECT_EQ(defaults.shadowParams, glm::vec4(0));
        input.shadow = ShadowFrame{glm::mat4(2), 0.002f};
        const auto shadow = makeFrameUniform(input);
        EXPECT_EQ(shadow.cascadeViewProjections[0], glm::mat4(2));
        EXPECT_EQ(shadow.shadowParams, glm::vec4(0.002f, 1, 0, 1));
        EXPECT_EQ(shadow.shadowMeta, glm::vec4(60.0f, 1024.0f, 0.0f, 0.0f));
        input.shadow->viewProjection[0][0] = std::numeric_limits<float>::infinity();
        EXPECT_THROW(makeFrameUniform(input), Error::Exception);
        input.shadow->viewProjection = glm::mat4(1);
        input.shadow->depthBias = -1;
        EXPECT_THROW(makeFrameUniform(input), Error::Exception);
        input.shadow.reset();
        input.lighting = {{3, 0, -4}, {0.25f, 0.5f, 1}, 2, 0.3f};
        const auto packed = makeFrameUniform(input);
        EXPECT_EQ(packed.view, input.camera.view);
        EXPECT_EQ(packed.projection, input.camera.projection);
        EXPECT_NEAR(packed.lightDirectionIntensity.x, 0.6f, 0.00001f);
        EXPECT_EQ(packed.lightDirectionIntensity.y, 0);
        EXPECT_NEAR(packed.lightDirectionIntensity.z, -0.8f, 0.00001f);
        EXPECT_EQ(packed.lightDirectionIntensity.w, 2);
        EXPECT_EQ(packed.lightColorAmbient, glm::vec4(0.25f, 0.5f, 1, 0.3f));
        EXPECT_EQ(input.lighting.direction, glm::vec3(3, 0, -4));
        input.lighting = {};
        EXPECT_EQ(packed.lightDirectionIntensity.w, 2);
        for (const float scale : {0.001f, std::numeric_limits<float>::max()})
        {
            input.lighting.direction = {scale, 0, -scale};
            const auto scaled = makeFrameUniform(input);
            EXPECT_NEAR(glm::length(glm::vec3(scaled.lightDirectionIntensity)), 1, 0.00001f);
            EXPECT_NEAR(scaled.lightDirectionIntensity.x, std::sqrt(0.5f), 0.00001f);
            EXPECT_NEAR(scaled.lightDirectionIntensity.z, -std::sqrt(0.5f), 0.00001f);
        }
        input.lighting.direction = glm::vec3(0);
        EXPECT_THROW(makeFrameUniform(input), Error::Exception);
    }

    TEST(RenderFrameInputTest, FrameUniformPacksActiveLocalLightsAndSkipsDisabledOrZeroIntensity)
    {
        FrameInput input{{800, 600}, {glm::mat4(1), glm::mat4(1)}, {}};
        LocalLight activePoint;
        activePoint.type = LocalLightType::Point;
        activePoint.position = {1.0f, 2.0f, 3.0f};
        activePoint.color = {0.8f, 0.4f, 0.2f};
        activePoint.intensity = 6.0f;
        activePoint.range = 14.0f;

        LocalLight disabledSpot = activePoint;
        disabledSpot.type = LocalLightType::Spot;
        disabledSpot.enabled = false;

        LocalLight zeroIntensityPoint = activePoint;
        zeroIntensityPoint.intensity = 0.0f;

        LocalLight activeSpot;
        activeSpot.type = LocalLightType::Spot;
        activeSpot.position = {-4.0f, 5.0f, 0.0f};
        activeSpot.direction = {0.0f, -3.0f, -4.0f};
        activeSpot.color = {0.2f, 0.6f, 1.0f};
        activeSpot.intensity = 10.0f;
        activeSpot.range = 20.0f;
        activeSpot.innerConeAngle = 0.2f;
        activeSpot.outerConeAngle = 0.7f;

        input.lighting.localLights = {activePoint, disabledSpot, zeroIntensityPoint, activeSpot};
        const auto ubo = makeFrameUniform(input);
        EXPECT_EQ(ubo.localLightMeta.x, 2u);
        EXPECT_EQ(ubo.localLights[0].positionRange, glm::vec4(1.0f, 2.0f, 3.0f, 14.0f));
        EXPECT_EQ(ubo.localLights[0].colorIntensity, glm::vec4(0.8f, 0.4f, 0.2f, 6.0f));
        EXPECT_FLOAT_EQ(ubo.localLights[0].directionType.w, 0.0f);

        EXPECT_EQ(ubo.localLights[1].positionRange, glm::vec4(-4.0f, 5.0f, 0.0f, 20.0f));
        EXPECT_EQ(ubo.localLights[1].colorIntensity, glm::vec4(0.2f, 0.6f, 1.0f, 10.0f));
        EXPECT_NEAR(ubo.localLights[1].directionType.x, 0.0f, 1e-5f);
        EXPECT_NEAR(ubo.localLights[1].directionType.y, -0.6f, 1e-5f);
        EXPECT_NEAR(ubo.localLights[1].directionType.z, -0.8f, 1e-5f);
        EXPECT_FLOAT_EQ(ubo.localLights[1].directionType.w, 1.0f);
        EXPECT_NEAR(ubo.localLights[1].coneParams.x, std::cos(0.2f), 1e-5f);
        EXPECT_NEAR(ubo.localLights[1].coneParams.y, std::cos(0.7f), 1e-5f);

        input.lighting.localLights.assign(MAX_LOCAL_LIGHTS + 1u, activePoint);
        EXPECT_THROW(makeFrameUniform(input), Error::Exception);
    }

    TEST(RenderFrameInputTest, FrameUniformDerivesCameraWorldPositionAndFallsBackOnSingularView)
    {
        const glm::vec3 eye(3.0f, -2.0f, 5.0f);
        const glm::mat4 view = glm::lookAtRH(eye, glm::vec3(1.0f, 0.5f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        const auto valid = makeFrameUniform({{800, 600}, {view, glm::mat4(1)}, {}});
        EXPECT_NEAR(valid.cameraPosition.x, eye.x, 1e-4f);
        EXPECT_NEAR(valid.cameraPosition.y, eye.y, 1e-4f);
        EXPECT_NEAR(valid.cameraPosition.z, eye.z, 1e-4f);
        EXPECT_FLOAT_EQ(valid.cameraPosition.w, 0.0f);

        const auto singular = makeFrameUniform({{800, 600}, {glm::mat4(0.0f), glm::mat4(1)}, {}});
        EXPECT_EQ(singular.cameraPosition, glm::vec4(0.0f));
    }

    TEST(RenderFrameInputTest, ShadowFormatRequiresSampledDepthAttachmentAndFixedImageSupport)
    {
        VkFormatProperties format{};
        format.optimalTilingFeatures = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                       VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
        VkImageFormatProperties image{{1024, 1024, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, 1024 * 1024 * 4};
        EXPECT_NO_THROW(VulkanShadowTarget::validateSupport(VK_FORMAT_D32_SFLOAT, format, image));
        EXPECT_NO_THROW(VulkanShadowTarget::validateSupport(VK_FORMAT_D16_UNORM, format, image));
        for (const auto feature : {VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT,
                                   VK_FORMAT_FEATURE_TRANSFER_SRC_BIT})
        {
            auto unsupported = format;
            unsupported.optimalTilingFeatures &= ~feature;
            try
            {
                VulkanShadowTarget::validateSupport(VK_FORMAT_D32_SFLOAT, unsupported, image);
                FAIL() << "Unsupported shadow format was accepted";
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::RENDER);
            }
        }
        image.maxExtent.width = 512;
        EXPECT_THROW(VulkanShadowTarget::validateSupport(VK_FORMAT_D32_SFLOAT, format, image), Error::Exception);
        image.maxExtent.width = 1024;
        image.sampleCounts = VK_SAMPLE_COUNT_4_BIT;
        EXPECT_THROW(VulkanShadowTarget::validateSupport(VK_FORMAT_D32_SFLOAT, format, image), Error::Exception);
        image.sampleCounts = VK_SAMPLE_COUNT_1_BIT;
        image.maxResourceSize = 1;
        EXPECT_THROW(VulkanShadowTarget::validateSupport(VK_FORMAT_D32_SFLOAT, format, image), Error::Exception);

        // 验证多级联与自定义分辨率支持校验
        VkImageFormatProperties csmImage{{2048, 2048, 1}, 1, 3, VK_SAMPLE_COUNT_1_BIT, 2048ull * 2048 * 3 * 4};
        EXPECT_NO_THROW(VulkanShadowTarget::validateSupport(VK_FORMAT_D32_SFLOAT, format, csmImage, 2048u, 3u));
        csmImage.maxArrayLayers = 2;
        EXPECT_THROW(VulkanShadowTarget::validateSupport(VK_FORMAT_D32_SFLOAT, format, csmImage, 2048u, 3u),
                     Error::Exception);
    }

    TEST(RenderColorTest, SurfaceSelectionHasStablePriorityAndExplicitFallback)
    {
        const VkSurfaceFormatKHR bgra{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        const VkSurfaceFormatKHR rgba{VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        const std::array formats = {rgba, bgra};
        EXPECT_EQ(VulkanSwapchain::chooseSurfaceFormat(formats).format, bgra.format);
        EXPECT_EQ(VulkanSwapchain::chooseSurfaceFormat(std::span(&rgba, 1)).format, rgba.format);
        const VkSurfaceFormatKHR any{VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        EXPECT_EQ(VulkanSwapchain::chooseSurfaceFormat(std::span(&any, 1)).format, bgra.format);
    }

    TEST(RenderColorTest, SurfaceSelectionRejectsSrgbAttachmentsHdrAndEmptyLists)
    {
        for (const VkSurfaceFormatKHR candidate :
             {VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
              VkSurfaceFormatKHR{VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT},
              VkSurfaceFormatKHR{VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_HDR10_ST2084_EXT}})
        {
            try
            {
                VulkanSwapchain::chooseSurfaceFormat(std::span(&candidate, 1));
                FAIL() << "Unsupported surface was accepted";
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::RENDER);
                EXPECT_NE(error.message().find(fmt::format("format {}", static_cast<int>(candidate.format))),
                          std::string::npos);
                EXPECT_NE(error.message().find(fmt::format("colorSpace {}", static_cast<int>(candidate.colorSpace))),
                          std::string::npos);
            }
        }
        EXPECT_THROW(VulkanSwapchain::chooseSurfaceFormat({}), Error::Exception);
    }

    TEST(RenderColorTest, ImageSupportRejectsControlledLimitsBeforeAnyAllocation)
    {
        VkPhysicalDeviceLimits limits{};
        limits.maxImageDimension2D = 4;
        VkFormatProperties format{};
        format.optimalTilingFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        VkImageFormatProperties image{};
        image.maxExtent = {4, 4, 1};
        image.maxMipLevels = image.maxArrayLayers = 1;
        image.sampleCounts = VK_SAMPLE_COUNT_1_BIT;
        image.maxResourceSize = 64;
        EXPECT_NO_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, format, image));
        EXPECT_THROW(VulkanImage::validateRgba8Support({5, 1}, limits, format, image), Error::Exception);
        EXPECT_THROW(VulkanImage::validateRgba8Support({1, 5}, limits, format, image), Error::Exception);
        EXPECT_THROW(VulkanImage::validateRgba8Support({0, 1}, limits, format, image), Error::Exception);
        for (auto feature : {VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, VK_FORMAT_FEATURE_TRANSFER_DST_BIT})
        {
            auto unavailable = format;
            unavailable.optimalTilingFeatures &= ~feature;
            EXPECT_THROW(VulkanImage::validateRgba8Support({2, 1}, limits, unavailable, image), Error::Exception);
        }
        for (int kind = 0; kind < 7; ++kind)
        {
            auto unavailable = image;
            if (kind == 0)
                unavailable.maxExtent.width = 1;
            if (kind == 1)
                unavailable.maxExtent.height = 0;
            if (kind == 2)
                unavailable.maxExtent.depth = 0;
            if (kind == 3)
                unavailable.maxMipLevels = 0;
            if (kind == 4)
                unavailable.maxArrayLayers = 0;
            if (kind == 5)
                unavailable.sampleCounts = 0;
            if (kind == 6)
                unavailable.maxResourceSize = 7;
            EXPECT_THROW(VulkanImage::validateRgba8Support({2, 1}, limits, format, unavailable), Error::Exception);
        }
    }

    TEST(RenderColorTest, MipSupportRequiresOnlyUsedFeaturesAndCountsAllLevels)
    {
        VkPhysicalDeviceLimits limits{};
        limits.maxImageDimension2D = 16;
        VkFormatProperties format{};
        format.optimalTilingFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
                                       VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                       VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                       VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        VkImageFormatProperties image{};
        image.maxExtent = {16, 16, 1};
        image.maxMipLevels = 5;
        image.maxArrayLayers = 1;
        image.sampleCounts = VK_SAMPLE_COUNT_1_BIT;
        image.maxResourceSize = 84;  // 4×4、2×2 和 1×1 的 RGBA8 mip 共 84 字节，而不只是 64 字节的 CPU 载荷。
        EXPECT_NO_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, format, image, 3));
        for (auto feature : {VK_FORMAT_FEATURE_TRANSFER_SRC_BIT, VK_FORMAT_FEATURE_BLIT_SRC_BIT,
                             VK_FORMAT_FEATURE_BLIT_DST_BIT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT})
        {
            auto unavailable = format;
            unavailable.optimalTilingFeatures &= ~feature;
            EXPECT_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, unavailable, image, 3), Error::Exception);
            EXPECT_NO_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, unavailable, image));
            EXPECT_NO_THROW(VulkanImage::validateRgba8Support({1, 1}, limits, unavailable, image, 1));
        }
        auto unavailable = image;
        unavailable.maxMipLevels = 2;
        EXPECT_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, format, unavailable, 3), Error::Exception);
        EXPECT_NO_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, format, unavailable));
        unavailable = image;
        unavailable.maxResourceSize = 83;
        EXPECT_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, format, unavailable, 3), Error::Exception);
        EXPECT_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, format, image, 0), Error::Exception);
        EXPECT_THROW(VulkanImage::validateRgba8Support({4, 4}, limits, format, image, 4), Error::Exception);
    }

    TEST(VulkanDeviceSelectionTest, PrefersDiscreteOverIntegratedVirtualCpuAndFallsBackToSingleIntegratedGpu)
    {
        EXPECT_EQ(selectBestPhysicalDevice({}), std::nullopt);

        const std::array singleIntegrated = {
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_API_VERSION_1_3, true, false, true},
        };
        EXPECT_EQ(selectBestPhysicalDevice(singleIntegrated), 0u);

        const std::array mixed = {
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_CPU, VK_MAKE_API_VERSION(0, 1, 4, 0), true, true, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_MAKE_API_VERSION(0, 1, 4, 0), true, true, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU, VK_MAKE_API_VERSION(0, 1, 4, 0), true, true, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, VK_API_VERSION_1_3, false, false, false},
        };
        EXPECT_EQ(selectBestPhysicalDevice(mixed), 3u);

        const std::array noDiscrete = {
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_OTHER, VK_MAKE_API_VERSION(0, 1, 4, 0), true, true, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_CPU, VK_MAKE_API_VERSION(0, 1, 4, 0), true, true, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU, VK_MAKE_API_VERSION(0, 1, 4, 0), true, true, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_API_VERSION_1_3, false, false, false},
        };
        EXPECT_EQ(selectBestPhysicalDevice(noDiscrete), 3u);
    }

    TEST(VulkanDeviceSelectionTest, BreaksSameTypeTiesByUnifiedQueueMaintenance1TimestampsApiVersionAndOrder)
    {
        const std::array queueTie = {
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_MAKE_API_VERSION(0, 1, 4, 0), false, true, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_API_VERSION_1_3, true, false, false},
        };
        EXPECT_EQ(selectBestPhysicalDevice(queueTie), 1u);

        const std::array maintenanceTie = {
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_MAKE_API_VERSION(0, 1, 4, 0), true, false, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_API_VERSION_1_3, true, true, false},
        };
        EXPECT_EQ(selectBestPhysicalDevice(maintenanceTie), 1u);

        const std::array timestampTie = {
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_MAKE_API_VERSION(0, 1, 4, 0), true, false, false},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_API_VERSION_1_3, true, false, true},
        };
        EXPECT_EQ(selectBestPhysicalDevice(timestampTie), 1u);

        const std::array apiTie = {
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_API_VERSION_1_3, true, false, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_MAKE_API_VERSION(0, 1, 4, 0), true, false, true},
        };
        EXPECT_EQ(selectBestPhysicalDevice(apiTie), 1u);

        const std::array identical = {
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_API_VERSION_1_3, true, false, true},
            PhysicalDeviceCandidate{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_API_VERSION_1_3, true, false, true},
        };
        EXPECT_EQ(selectBestPhysicalDevice(identical), 0u);
    }


    TEST(VulkanTimestampMathTest, ComputesDurationWithValidBitsWrapAroundAndValidation)
    {
        using Vulkan::computeTimestampDurationMs;
        EXPECT_FALSE(computeTimestampDurationMs(10, 20, 0, 1.0f).has_value());
        EXPECT_FALSE(computeTimestampDurationMs(10, 20, 32, 0.0f).has_value());
        EXPECT_FALSE(computeTimestampDurationMs(10, 20, 32, -1.0f).has_value());

        // 普通递增与毫秒换算（1,000,000 ticks * 1 ns = 1.0 ms）。
        const auto normalMs = computeTimestampDurationMs(500, 1'000'500, 36, 1.0f);
        ASSERT_TRUE(normalMs.has_value());
        EXPECT_NEAR(*normalMs, 1.0, 1e-9);

        // 仅保留低 32 位有效位，忽略高位脏位。
        const auto maskedMs = computeTimestampDurationMs(0xABCD0000'00000100ULL, 0x12340000'00000500ULL, 32, 10.0f);
        ASSERT_TRUE(maskedMs.has_value());
        EXPECT_NEAR(*maskedMs, 0x400 * 10.0 / 1'000'000.0, 1e-9);

        // 32 位计数器回绕：0xFFFFFF00 -> 0x00000100 经过 0x200 ticks。
        const auto wrapped32Ms = computeTimestampDurationMs(0xFFFFFF00ULL, 0x00000100ULL, 32, 1000.0f);
        ASSERT_TRUE(wrapped32Ms.has_value());
        EXPECT_NEAR(*wrapped32Ms, 0x200 * 1000.0 / 1'000'000.0, 1e-9);

        // 64 位计数器回绕。
        const auto wrapped64Ms = computeTimestampDurationMs(std::numeric_limits<uint64_t>::max() - 99ULL, 100ULL, 64, 5.0f);
        ASSERT_TRUE(wrapped64Ms.has_value());
        EXPECT_NEAR(*wrapped64Ms, 200.0 * 5.0 / 1'000'000.0, 1e-9);
    }

    namespace
    {
        struct DebugUtilsStubState
        {
            int beginCalls = 0;
            int endCalls = 0;
            int nameCalls = 0;
            std::string lastLabel;
            std::array<float, 4> lastColor{};
            uint64_t lastHandle = 0;
            VkObjectType lastType = VK_OBJECT_TYPE_UNKNOWN;
            std::string lastObjectName;
        };

        DebugUtilsStubState& debugUtilsStubState()
        {
            static DebugUtilsStubState state;
            return state;
        }

        VKAPI_ATTR void VKAPI_CALL stubBeginLabel(VkCommandBuffer, const VkDebugUtilsLabelEXT* labelInfo)
        {
            auto& state = debugUtilsStubState();
            ++state.beginCalls;
            state.lastLabel = labelInfo->pLabelName ? labelInfo->pLabelName : "";
            state.lastColor = {labelInfo->color[0], labelInfo->color[1], labelInfo->color[2], labelInfo->color[3]};
        }

        VKAPI_ATTR void VKAPI_CALL stubEndLabel(VkCommandBuffer)
        {
            ++debugUtilsStubState().endCalls;
        }

        VKAPI_ATTR VkResult VKAPI_CALL stubSetObjectName(VkDevice, const VkDebugUtilsObjectNameInfoEXT* nameInfo)
        {
            auto& state = debugUtilsStubState();
            ++state.nameCalls;
            state.lastType = nameInfo->objectType;
            state.lastHandle = nameInfo->objectHandle;
            state.lastObjectName = nameInfo->pObjectName ? nameInfo->pObjectName : "";
            return VK_SUCCESS;
        }
    }  // namespace

    TEST(VulkanDebugUtilsTest, NullPointersAndInvalidArgsAreNoOpAndScopedLabelPairsCalls)
    {
        using Vulkan::ScopedCommandLabel;
        using Vulkan::setObjectName;

        static_assert(!std::is_copy_constructible_v<ScopedCommandLabel>);
        static_assert(!std::is_copy_assignable_v<ScopedCommandLabel>);
        static_assert(!std::is_move_constructible_v<ScopedCommandLabel>);
        static_assert(!std::is_move_assignable_v<ScopedCommandLabel>);

        auto& state = debugUtilsStubState();
        state = {};

        auto* dummyDevice = reinterpret_cast<VkDevice>(0x1);
        auto* dummyCmd = reinterpret_cast<VkCommandBuffer>(0x2);

        // 函数指针或必要参数缺失时，对象命名和区域标记必须静默无操作且成对跳过。
        setObjectName(nullptr, dummyDevice, VK_OBJECT_TYPE_IMAGE, 42u, "Image");
        setObjectName(stubSetObjectName, VK_NULL_HANDLE, VK_OBJECT_TYPE_IMAGE, 42u, "Image");
        setObjectName(stubSetObjectName, dummyDevice, VK_OBJECT_TYPE_IMAGE, 0u, "Image");
        setObjectName(stubSetObjectName, dummyDevice, VK_OBJECT_TYPE_IMAGE, 42u, nullptr);
        setObjectName(stubSetObjectName, dummyDevice, VK_OBJECT_TYPE_IMAGE, 42u, "");
        EXPECT_EQ(state.nameCalls, 0);

        {
            ScopedCommandLabel nullBegin(nullptr, stubEndLabel, dummyCmd, "Pass");
            ScopedCommandLabel nullEnd(stubBeginLabel, nullptr, dummyCmd, "Pass");
            ScopedCommandLabel nullCmd(stubBeginLabel, stubEndLabel, VK_NULL_HANDLE, "Pass");
            ScopedCommandLabel nullName(stubBeginLabel, stubEndLabel, dummyCmd, nullptr);
            ScopedCommandLabel emptyName(stubBeginLabel, stubEndLabel, dummyCmd, "");
        }
        EXPECT_EQ(state.beginCalls, 0);
        EXPECT_EQ(state.endCalls, 0);

        // 参数合法时，对象命名透传正确载荷，ScopedCommandLabel 构造 Begin、析构 End 严格配对。
        setObjectName(stubSetObjectName, dummyDevice, VK_OBJECT_TYPE_BUFFER, 0x1234ULL, "FrameData.Ubo[0]");
        EXPECT_EQ(state.nameCalls, 1);
        EXPECT_EQ(state.lastType, VK_OBJECT_TYPE_BUFFER);
        EXPECT_EQ(state.lastHandle, 0x1234ULL);
        EXPECT_EQ(state.lastObjectName, "FrameData.Ubo[0]");

        {
            ScopedCommandLabel valid(stubBeginLabel, stubEndLabel, dummyCmd, "Scene Main",
                                     ScopedCommandLabel::SCENE_COLOR);
            EXPECT_EQ(state.beginCalls, 1);
            EXPECT_EQ(state.endCalls, 0);
            EXPECT_EQ(state.lastLabel, "Scene Main");
            EXPECT_EQ(state.lastColor, ScopedCommandLabel::SCENE_COLOR);
        }
        EXPECT_EQ(state.beginCalls, 1);
        EXPECT_EQ(state.endCalls, 1);
    }
}  // namespace
