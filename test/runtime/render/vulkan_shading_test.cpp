#include "vulkan_review_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Render;
    using namespace Incubator::Render::Vulkan;
    using namespace Incubator::Test;

    class VulkanShadingTest : public VulkanReviewTest
    {};

    TEST_F(VulkanShadingTest, WireframeUsesDeviceSupportAndPreservesSolidAndBlendGeometry)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            const auto plane = createLitPlane(renderer);
            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            Detail::RendererReviewAccess::withTexture(renderer, white, [&](const auto& device, const auto&) {
                VkPhysicalDeviceFeatures features{};
                vkGetPhysicalDeviceFeatures(device.physicalDevice(), &features);
                EXPECT_EQ(device.wireframeSupported(), features.fillModeNonSolid == VK_TRUE);
                EXPECT_EQ(renderer.wireframeSupported(), device.wireframeSupported());
            });
            const MaterialDesc solid{white, {0.8f, 0.1f, 0.0f}};
            MaterialDesc blend{white, {0.0f, 0.1f, 0.8f}};
            blend.alphaMode = AlphaMode::Blend;
            blend.baseAlpha = 0.5f;
            const auto model = [](float x) {
                return glm::scale(glm::translate(glm::mat4(1), {x, 0, 0}), {0.9f, 0.9f, 1.0f});
            };
            const std::array draws{DrawItem{plane, renderer.createMaterial(solid), model(-0.65f)},
                                   DrawItem{plane, renderer.createMaterial(blend), model(0.65f)}};
            constexpr FrameExtent extent{128, 96};
            auto frame = controlledFrame(extent, draws);
            frame.display.toneMapping = ToneMappingMode::Off;
            EXPECT_FALSE(frame.wireframe);
            const auto capture = [&] {
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(extent);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, frame, {0, 0, 0, 1});
                std::vector<uint8_t> pixels;
                Detail::RendererReviewAccess::withSceneOutput(renderer, output, [&](const auto& device, const auto& image) {
                    pixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                });
                return pixels;
            };
            const auto filled = capture();
            frame.wireframe = true;
            const auto wire = capture();
            if (renderer.wireframeSupported())
            {
                const auto countChannel = [](const std::vector<uint8_t>& image, size_t channel) {
                    size_t count = 0;
                    for (size_t pixel = channel; pixel < image.size(); pixel += 4)
                        count += image[pixel] > 50u;
                    return count;
                };
                for (size_t channel : {0u, 2u})
                {
                    SCOPED_TRACE(channel);
                    EXPECT_GT(countChannel(filled, channel), 1000u);
                    EXPECT_GT(countChannel(wire, channel), 25u);
                    EXPECT_LT(countChannel(wire, channel), countChannel(filled, channel) / 3u);
                }
            }
            else
                EXPECT_EQ(wire, filled);
            frame.wireframe = false;
            EXPECT_EQ(capture(), filled);

            const auto directFilled = TextureGpuReview::captureFrame(renderer, frame);
            frame.wireframe = true;
            const auto directWire = TextureGpuReview::captureFrame(renderer, frame);
            if (renderer.wireframeSupported())
                EXPECT_NE(directWire, directFilled);
            else
                EXPECT_EQ(directWire, directFilled);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, DoubleSidedLightsBackFacesAndSingleSidedCullsThem)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            const auto plane = createLitPlane(renderer);
            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const auto white = renderer.createTexture(whiteTex);
            constexpr FrameExtent extent{64, 64};
            constexpr size_t center = (extent.height / 2) * extent.width + extent.width / 2;
            for (const auto shading : {ShadingMode::Lambert, ShadingMode::Pbr})
            {
                SCOPED_TRACE(static_cast<int>(shading));
                MaterialDesc desc{white, {0.6f, 0.6f, 0.6f}};
                desc.shading = shading;
                desc.doubleSided = true;
                std::array draws{DrawItem{plane, renderer.createMaterial(desc), glm::mat4(1)}};
                auto frame = controlledFrame(extent, draws);
                frame.lighting = {{0, 0, -1}, {1, 1, 1}, 1.0f, 0.0f};
                const auto front = captureHdr(renderer, frame);
                frame.camera.view = glm::lookAtRH(glm::vec3(0, 0, -3), glm::vec3(0), glm::vec3(0, 1, 0));
                frame.lighting.direction = {0, 0, 1};
                const auto back = captureHdr(renderer, frame);
                ASSERT_GT(front.size(), center);
                ASSERT_GT(back.size(), center);
                EXPECT_GT(front[center][0], 0.2f);
                EXPECT_NEAR(back[center][0], front[center][0], 0.005f);
                EXPECT_EQ(back[center][3], 1.0f);
                desc.doubleSided = false;
                draws[0].material = renderer.createMaterial(desc);
                const auto culled = captureHdr(renderer, frame);
                ASSERT_GT(culled.size(), center);
                EXPECT_EQ(culled[center], (std::array<float, 4>{0, 0, 0, 0}));
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, EmissiveTextureContributesInDarknessAndPassesThroughToneMapping)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const Resource::TextureResource glowTex({}, 1, 1, {255, 128, 64, 255});
            const auto white = renderer.createTexture(whiteTex);
            const auto glow = renderer.createTexture(glowTex);
            const auto plane = createLitPlane(renderer);
            constexpr FrameExtent extent{64, 64};
            constexpr size_t center = (extent.height / 2) * extent.width + extent.width / 2;
            const auto expected = linearFromSrgb(glm::vec3(255, 128, 64) / 255.0f) * glm::vec3(0.5f, 1.0f, 0.75f);
            for (const auto shading : {ShadingMode::Lambert, ShadingMode::Pbr})
            {
                SCOPED_TRACE(static_cast<int>(shading));
                MaterialDesc desc{white};
                desc.shading = shading;
                desc.emissiveTexture = glow;
                desc.emissiveFactor = {0.5f, 1.0f, 0.75f};
                const std::array draws{DrawItem{plane, renderer.createMaterial(desc), glm::mat4(1)}};
                auto frame = controlledFrame(extent, draws);
                frame.lighting = {{0, 0, -1}, {1, 1, 1}, 0.0f, 0.0f};
                frame.display = {ToneMappingMode::Reinhard, 1.0f};
                const auto hdr = captureHdr(renderer, frame);
                ASSERT_GT(hdr.size(), center);
                for (int channel = 0; channel < 3; ++channel)
                    EXPECT_NEAR(hdr[center][channel], expected[channel], 0.003f);
                EXPECT_EQ(hdr[center][3], 1.0f);
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(extent);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, frame, {0, 0, 0, 1});
                Detail::RendererReviewAccess::withSceneOutput(renderer, output, [&](const auto& device, const auto& image) {
                    const auto ldr = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                    const auto exposed = expected * 2.0f;
                    expectLinearPixel(ldr, exposed / (glm::vec3(1) + exposed), 32, 32, extent.width);
                });
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, AlphaBlendCompositesOverBackgroundAndOpaqueWithoutDepthWrite)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const auto white = renderer.createTexture(whiteTex);
            const auto plane = createLitPlane(renderer);

            auto makeUnlit = [&](std::array<float, 3> color, AlphaMode mode, float alpha = 1.0f) {
                MaterialDesc desc{white, color};
                desc.shading = ShadingMode::Unlit;
                desc.alphaMode = mode;
                desc.baseAlpha = alpha;
                desc.doubleSided = true;
                return renderer.createMaterial(desc);
            };

            const auto blendRed = makeUnlit({1.0f, 0.0f, 0.0f}, AlphaMode::Blend, 0.5f);
            const auto blendBlue = makeUnlit({0.0f, 0.0f, 1.0f}, AlphaMode::Blend, 0.5f);
            const auto opaqueGreen = makeUnlit({0.0f, 1.0f, 0.0f}, AlphaMode::Opaque);

            // 1. 纯背景上的半透明混合：验证离屏 HDR 路径（避免双重乘 Alpha/压暗）与直接呈现路径一致。
            {
                const std::array draws{DrawItem{plane, blendRed, glm::mat4(1.0f)}};
                const auto direct = TextureGpuReview::captureFrame(renderer, controlledFrame({384, 256}, draws));
                const size_t directCenter = (128u * 384u + 192u) * 4u;
                ASSERT_GT(direct.size(), directCenter + 3u);
                EXPECT_NEAR(direct[directCenter + 0], 192, 2);
                EXPECT_NEAR(direct[directCenter + 1], 64, 2);
                EXPECT_NEAR(direct[directCenter + 2], 64, 2);
                EXPECT_EQ(direct[directCenter + 3], 255);

                constexpr FrameExtent offscreenExtent{64, 64};
                auto offscreen = controlledFrame(offscreenExtent, draws);
                offscreen.display = {ToneMappingMode::Off, 0.0f};
                const auto hdr = captureHdr(renderer, offscreen);
                constexpr size_t hdrCenter = 32u * 64u + 32u;
                ASSERT_GT(hdr.size(), hdrCenter);
                EXPECT_NEAR(hdr[hdrCenter][0], 0.5f, 0.005f);
                EXPECT_NEAR(hdr[hdrCenter][1], 0.0f, 0.005f);
                EXPECT_NEAR(hdr[hdrCenter][2], 0.0f, 0.005f);
                EXPECT_NEAR(hdr[hdrCenter][3], 0.5f, 0.005f);

                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(offscreenExtent);
                renderer.imgui().endFrame();
                const float midGray = 128.0f / 255.0f;
                renderer.drawSceneTarget(output, offscreen, {midGray, midGray, midGray, 1.0f});
                Detail::RendererReviewAccess::withSceneOutput(renderer, output, [&](const auto& device, const auto& image) {
                    const auto ldr = TextureGpuReview::captureMip(device, image, 0, {64, 64});
                    const size_t offCenter = hdrCenter * 4u;
                    ASSERT_GT(ldr.size(), offCenter + 3u);
                    EXPECT_NEAR(ldr[offCenter + 0], 192, 2);
                    EXPECT_NEAR(ldr[offCenter + 1], 64, 2);
                    EXPECT_NEAR(ldr[offCenter + 2], 64, 2);
                    EXPECT_EQ(ldr[offCenter + 3], 255);
                });
            }

            // 2. 不透明背景之上的半透明混合（HDR 颜色与 LDR sRGB 输出）。
            {
                constexpr FrameExtent extent{64, 64};
                const std::array draws{
                    DrawItem{plane, opaqueGreen, glm::mat4(1.0f)},
                    DrawItem{plane, blendBlue, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.2f})},
                };
                auto frame = controlledFrame(extent, draws);
                frame.display = {ToneMappingMode::Off, 0.0f};
                const auto hdr = captureHdr(renderer, frame);
                constexpr size_t center = 32u * 64u + 32u;
                ASSERT_GT(hdr.size(), center);
                EXPECT_NEAR(hdr[center][0], 0.0f, 0.005f);
                EXPECT_NEAR(hdr[center][1], 0.5f, 0.005f);
                EXPECT_NEAR(hdr[center][2], 0.5f, 0.005f);
                EXPECT_EQ(hdr[center][3], 1.0f);

                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(extent);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, frame, {0.0f, 0.0f, 0.0f, 1.0f});
                Detail::RendererReviewAccess::withSceneOutput(renderer, output, [&](const auto& device, const auto& image) {
                    const auto ldr = TextureGpuReview::captureMip(device, image, 0, {64, 64});
                    expectLinearPixel(ldr, glm::vec3(0.0f, 0.5f, 0.5f), 32, 32, extent.width);
                });
            }

            // 3. 验证半透明不写入深度：先画近处 Blend，再画较远 Opaque 仍可写入；先画近处 Opaque 则遮挡较远 Blend。
            {
                constexpr FrameExtent extent{64, 64};
                constexpr size_t center = 32u * 64u + 32u;
                const std::array blendFirst{
                    DrawItem{plane, blendRed, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.5f})},
                    DrawItem{plane, opaqueGreen, glm::mat4(1.0f)},
                };
                const auto hdrAfterOpaque = captureHdr(renderer, controlledFrame(extent, blendFirst));
                ASSERT_GT(hdrAfterOpaque.size(), center);
                EXPECT_NEAR(hdrAfterOpaque[center][0], 0.0f, 0.005f);
                EXPECT_NEAR(hdrAfterOpaque[center][1], 1.0f, 0.005f);
                EXPECT_NEAR(hdrAfterOpaque[center][2], 0.0f, 0.005f);
                EXPECT_EQ(hdrAfterOpaque[center][3], 1.0f);

                const std::array opaqueFront{
                    DrawItem{plane, opaqueGreen, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.5f})},
                    DrawItem{plane, blendRed, glm::mat4(1.0f)},
                };
                const auto hdrOccluded = captureHdr(renderer, controlledFrame(extent, opaqueFront));
                ASSERT_GT(hdrOccluded.size(), center);
                EXPECT_NEAR(hdrOccluded[center][0], 0.0f, 0.005f);
                EXPECT_NEAR(hdrOccluded[center][1], 1.0f, 0.005f);
                EXPECT_NEAR(hdrOccluded[center][2], 0.0f, 0.005f);
                EXPECT_EQ(hdrOccluded[center][3], 1.0f);
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, UInt32IndexDrawUsesVertexAboveUint16Range)
    {
        auto window = createWindow(false, 640, 480);
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            const auto material = renderer.createMaterial({renderer.createTexture(*assets.texture)});
            std::vector<MeshVertex> vertices(65537, MeshVertex{{4, 4, 0}, {0, 0}});
            vertices[0] = {{-0.65f, -0.55f, 0}, {0, 0}};
            vertices[1] = {{0.65f, -0.55f, 0}, {1, 0}};
            vertices[65536] = {{0, 0.65f, 0}, {0.5f, 1}};
            const auto mesh = renderer.createMesh(vertices, std::array<uint32_t, 3>{0, 1, 65536});
            releaseCpuAssets(assets);
            const std::array draws{DrawItem{mesh, material, glm::mat4(1)}};
            const WindowCapture::Image image{
                384, 256, TextureGpuReview::captureFrame(renderer, controlledFrame({384, 256}, draws))};
            const auto bounds = WindowCapture::bounds(image);
            EXPECT_GT(bounds[2] - bounds[0], 100);
            EXPECT_GT(bounds[3] - bounds[1], 100);
        }
        expectReleased({});
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, SamplerAndMipMaterialsSelectFiltersAndLevelsAfterCpuRelease)
    {
        Log::Registry::get("render").setLevel(Log::Level::DEBUG);
        Log::Registry::get("render.vulkan").setLevel(Log::Level::DEBUG);
        auto window = createWindow(false, 640, 480);
        SceneAssets assets(referenceSceneAssetPaths());
        std::array<Texture, 2> texObs;
        std::array<Material, 8> matObs{};
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            texObs[0] = renderer.createTexture(Resource::TextureResource(
                {}, 2, 2, {0, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 0, 255, 255, 255, 255}));
            std::vector<uint8_t> mipPixels(4 * 4 * 4);
            for (size_t i = 0; i < 16; ++i)
                for (int c = 0; c < 4; ++c)
                    mipPixels[i * 4 + c] = (i % 4 >= 2) ? 255 : 0;
            const Resource::TextureResource mipSrc({}, 4, 4, std::move(mipPixels));
            EXPECT_THROW(renderer.createTexture(mipSrc, static_cast<TextureMipMode>(99)), Error::Exception);
            texObs[1] = renderer.createTexture(mipSrc, TextureMipMode::FullChain);

            MaterialDesc desc{texObs[0]};
            EXPECT_EQ(desc.sampler, SamplerDesc{});
            auto invalid = desc;
            invalid.sampler.minFilter = static_cast<TextureFilter>(99);
            EXPECT_THROW(renderer.createMaterial(invalid), Error::Exception);
            invalid = desc;
            invalid.sampler.mipFilter = static_cast<MipFilter>(99);
            EXPECT_THROW(renderer.createMaterial(invalid), Error::Exception);

            const std::array<SamplerDesc, 5> samplerModes{
                SamplerDesc{}, {TextureFilter::Nearest, TextureFilter::Linear, MipFilter::BaseLevel},
                {TextureFilter::Linear, TextureFilter::Nearest, MipFilter::BaseLevel},
                {TextureFilter::Linear, TextureFilter::Linear, MipFilter::Nearest},
                {TextureFilter::Linear, TextureFilter::Linear, MipFilter::Linear}};
            for (size_t i = 0; i < samplerModes.size(); ++i)
                matObs[i] = renderer.createMaterial({texObs[0], {1, 1, 1}, samplerModes[i]});
            const std::array mipModes{MipFilter::BaseLevel, MipFilter::Nearest, MipFilter::Linear};
            for (size_t i = 0; i < mipModes.size(); ++i)
                matObs[5 + i] = renderer.createMaterial(
                    {texObs[1], {1, 1, 1}, {TextureFilter::Nearest, TextureFilter::Nearest, mipModes[i]}});
            releaseCpuAssets(assets);

            const std::array<uint32_t, 6> indices{0, 1, 2, 2, 3, 0};
            auto quadDraws = [&](float u0, float u1, const Material& base, const Material& alt) {
                const std::array<MeshVertex, 4> v{{{{-1, -1, 0.5f}, {u0, 0.5f}},
                                                   {{0, -1, 0.5f}, {u1, 0.5f}},
                                                   {{0, 1, 0.5f}, {u1, 0.5f}},
                                                   {{-1, 1, 0.5f}, {u0, 0.5f}}}};
                const auto mesh = renderer.createMesh(v, indices);
                return std::array{DrawItem{mesh, base, glm::mat4(1)},
                                  DrawItem{mesh, alt, glm::translate(glm::mat4(1), glm::vec3(1, 0, 0))}};
            };
            auto captureQuad = [&](const std::array<DrawItem, 2>& draws) {
                std::vector<uint8_t> pixels;
                Detail::RendererReviewAccess::withFrame(
                    renderer, FrameInput{{256, 256}, {glm::mat4(1), glm::mat4(1)}, draws},
                    [&](const auto& d, const auto& p, auto fs, auto nd) {
                        pixels = TextureGpuReview::captureDraws(d, p, fs, nd, {0, 0, 256, 256, 0, 1});
                    });
                return pixels;
            };

            for (bool minify : {false, true})
                for (size_t i = 1; i < 5; ++i)
                {
                    const auto px = captureQuad(quadDraws(minify ? -128.0f : 0.5f, minify ? 0.0f : 0.5f,
                                                          matObs[0], matObs[i]));
                    const bool linear = i >= 3 || (minify ? i == 2 : i == 1);
                    for (int c = 0; c < 3; ++c)
                    {
                        EXPECT_NEAR(px[(128 * 384 + 64) * 4 + c], 255, 1);
                        EXPECT_NEAR(px[(128 * 384 + 192) * 4 + c], linear ? 188 : 255, 1);
                    }
                    EXPECT_EQ(px[(128 * 384 + 192) * 4 + 3], 255);
                }

            for (float lod : {0.0f, 1.25f, 1.75f, 10.0f})
            {
                const float step = std::exp2(lod) / 4.0f;
                const float u0 = 0.625f - 64.5f * step, u1 = u0 + 128.0f * step;
                for (size_t i = 1; i < 3; ++i)
                {
                    const auto draws = quadDraws(u0, u1, matObs[5], matObs[5 + i]);
                    const auto px = captureQuad(draws);
                    const float linear = i == 1 ? (lod < 1.5f ? 1.0f : 0.5f) : 1.0f - 0.5f * std::clamp(lod - 1.0f, 0.0f, 1.0f);
                    const float encoded = 255.0f * (1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f);
                    for (int c = 0; c < 3; ++c)
                    {
                        EXPECT_NEAR(px[(128 * 384 + 64) * 4 + c], 255, 1);
                        EXPECT_NEAR(px[(128 * 384 + 192) * 4 + c], encoded, 2);
                    }
                    if (lod == 1.75f && i == 1)
                        glfwSetWindowSize(static_cast<GLFWwindow*>(window->getNativeHandle()), 800, 600);
                    window->pollEvents();
                    const auto extent = renderer.beginUiFrame();
                    ASSERT_TRUE(extent);
                    renderer.imgui().endFrame();
                    renderer.drawFrame({*extent, {glm::mat4(1), glm::mat4(1)}, draws}, {0.2f, 0.24f, 0.28f, 1});
                }
            }
            EXPECT_EQ(TextureGpuReview::countSceneTextureUploads(messages_.str()), 2u);
            EXPECT_EQ(countOccurrences(messages_.str(), "Created graphics pipeline:"), 4u);
            EXPECT_EQ(countOccurrences(messages_.str(), "Created material:"), 8u);
        }
        for (const auto& t : texObs)
            EXPECT_FALSE(t.valid());
        for (const auto& m : matObs)
            EXPECT_FALSE(m.valid());
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, GeneratedMipExtentsAndLinearSrgbAlphaMatchReadback)
    {
        auto window = createWindow();
        {
            VulkanInstance instance(requiredExtensions(), ValidationMode::Required);
            GlfwSurface surface(instance, *window);
            VulkanDevice device(instance, surface);
            for (const auto& chain : std::vector<std::vector<VkExtent2D>>{
                     {{1, 1}}, {{1, 9}, {1, 4}, {1, 2}, {1, 1}}, {{9, 1}, {4, 1}, {2, 1}, {1, 1}},
                     {{3, 5}, {1, 2}, {1, 1}}, {{4, 4}, {2, 2}, {1, 1}}})
            {
                std::vector<uint8_t> pixels(chain[0].width * chain[0].height * 4);
                for (size_t i = 0; i < pixels.size(); ++i)
                    pixels[i] = std::array<uint8_t, 4>{64, 128, 192, 85}[i % 4];
                const auto image = VulkanImage::uploadRgba8(
                    device, chain[0], VK_FORMAT_R8G8B8A8_SRGB, pixels,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, TextureMipMode::FullChain);
                ASSERT_EQ(image->mipLevels(), chain.size());
                for (uint32_t level = 0; level < chain.size(); ++level)
                {
                    const auto px = TextureGpuReview::captureMip(device, *image, level, chain[level]);
                    ASSERT_EQ(px.size(), chain[level].width * chain[level].height * 4);
                    for (size_t i = 0; i < px.size(); ++i)
                        EXPECT_NEAR(px[i], (std::array<uint8_t, 4>{64, 128, 192, 85}[i % 4]), 1);
                }
            }
            const std::array<uint8_t, 16> bw{0, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 0, 255, 255, 255, 255};
            const auto image = VulkanImage::uploadRgba8(device, {2, 2}, VK_FORMAT_R8G8B8A8_SRGB, bw,
                                                        VK_IMAGE_USAGE_SAMPLED_BIT, TextureMipMode::FullChain);
            ASSERT_EQ(image->mipLevels(), 2u);
            const auto mip = TextureGpuReview::captureMip(device, *image, 1, {1, 1});
            for (int c = 0; c < 3; ++c)
                EXPECT_NEAR(mip[c], 188, 1);
            EXPECT_NEAR(mip[3], 128, 1);
            EXPECT_EQ(VulkanImage::uploadRgba8(device, {2, 2}, VK_FORMAT_R8G8B8A8_SRGB, bw, VK_IMAGE_USAGE_SAMPLED_BIT)
                          ->mipLevels(),
                      1u);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, MaterialsCopyParametersShareTexturesAndPerItemDraws)
    {
        Log::Registry::get("render").setLevel(Log::Level::DEBUG);
        Log::Registry::get("render.vulkan").setLevel(Log::Level::DEBUG);
        auto window = createWindow(false, 640, 480);
        FileAudit referenceAudit{referenceSceneAssetPaths()}, directionAudit{referenceSceneAssetPaths()};
        directionAudit.paths.texture = "textures/direction_rgba.png";
        Texture textureObserver;
        std::array<Material, 3> observers;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            Material white, half, direction;
            {
                SceneAssets assets(referenceAudit.paths, std::make_unique<AuditedFileIO>(referenceAudit));
                renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
                textureObserver = renderer.createTexture(*assets.texture);
                MaterialDesc desc{textureObserver};
                EXPECT_EQ(desc.color, (std::array{1.0f, 1.0f, 1.0f}));
                white = renderer.createMaterial(desc);
                desc.color = {0.25f, 0.5f, 1.0f};
                half = renderer.createMaterial(desc);
                EXPECT_FALSE(Material{}.valid());
                for (int c = 0; c < 3; ++c)
                    for (const float v : {-0.1f, 1.1f, std::numeric_limits<float>::infinity(),
                                          std::numeric_limits<float>::quiet_NaN()})
                    {
                        auto invalid = desc;
                        invalid.color[c] = v;
                        EXPECT_THROW(renderer.createMaterial(invalid), Error::Exception);
                    }
                desc = {};
                releaseCpuAssets(assets);
            }
            {
                SceneAssets assets(directionAudit.paths, std::make_unique<AuditedFileIO>(directionAudit));
                direction = renderer.createMaterial({renderer.createTexture(*assets.texture)});
                releaseCpuAssets(assets);
            }
            observers = {white, half, direction};
            const auto pd = Demo::makePlaneMesh();
            auto plane = renderer.createMesh(pd.vertices, pd.indices);
            auto present = [&](const Material& selected) {
                return WindowCapture::Image{
                    384, 256,
                    TextureGpuReview::captureFrame(
                        renderer, controlledFrame({384, 256}, std::array{DrawItem{plane, selected, glm::mat4(1)}}))};
            };
            const auto original = present(white);
            white = half = direction = {};
            expectInteriorEqual(original, present(observers[0]));
            const auto image = present(observers[1]);
            const auto b = WindowCapture::bounds(image);
            ASSERT_GT(b[2] - b[0], 100);
            const auto offset = (size_t(b[1] + (b[3] - b[1]) / 2) * image.width + b[0] + 7 * (b[2] - b[0]) / 8) * 4;
            EXPECT_GT(int(image.rgba[offset + 1]), int(image.rgba[offset]) + 20);
            EXPECT_GT(int(image.rgba[offset + 2]), int(image.rgba[offset + 1]) + 20);
            for (int f = 0; f < 4; ++f)
            {
                const bool sw = f % 2 != 0;
                std::vector<DrawItem> draws = {
                    {plane, observers[sw ? 1 : 0], glm::translate(glm::mat4(1), {-0.65f, 0.45f, 0}) * glm::scale(glm::mat4(1), glm::vec3(0.65f))},
                    {plane, observers[sw ? 0 : 1], glm::translate(glm::mat4(1), {0.65f, 0.45f, 0}) * glm::scale(glm::mat4(1), glm::vec3(0.65f))},
                    {plane, observers[2], glm::translate(glm::mat4(1), {0.65f, -0.45f, 0}) * glm::scale(glm::mat4(1), glm::vec3(0.65f))}};
                if (sw)
                    std::reverse(draws.begin(), draws.end());
                const WindowCapture::Image img{
                    384, 256, TextureGpuReview::captureFrame(renderer, controlledFrame({384, 256}, draws))};
                draws.clear();
                const auto px = [&](float x, float y, int c) {
                    return img.rgba[(size_t(img.height / 2 - int(y * img.height / 2)) * img.width + img.width / 2 +
                                     int(x * img.height / 2)) * 4 + c];
                };
                EXPECT_NEAR(px(-0.65f + 0.24375f, 0.45f, 0), sw ? 137 : 255, 14);
                EXPECT_NEAR(px(0.65f + 0.24375f, 0.45f, 0), sw ? 255 : 137, 14);
                EXPECT_GT(px(0.65f + 0.21667f, -0.45f + 0.08125f, 0), 220);
                EXPECT_LT(px(0.65f + 0.21667f, -0.45f + 0.08125f, 1), 30);
            }
            EXPECT_EQ(countOccurrences(messages_.str(), "Created graphics pipeline"), 4u);
            EXPECT_EQ(TextureGpuReview::countSceneTextureUploads(messages_.str()), 2u);
            EXPECT_EQ(countOccurrences(messages_.str(), "Created material:"), 3u);
            EXPECT_TRUE(referenceAudit.cpuReleasedBeforeDestroy && directionAudit.cpuReleasedBeforeDestroy);
        }
        EXPECT_FALSE(textureObserver.valid());
        for (const auto& material : observers)
            EXPECT_FALSE(material.valid());
        expectReleased(referenceAudit.paths);
        expectReleased(directionAudit.paths);
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, MaterialTintAndFormatRebuildMatchLinearRgbOnGpu)
    {
        Log::Registry::get("render.vulkan").setLevel(Log::Level::DEBUG);
        auto window = createWindow(false, 384, 256);
        {
            VulkanInstance instance(requiredExtensions(), ValidationMode::Required);
            GlfwSurface surface(instance, *window);
            VulkanDevice device(instance, surface);
            VulkanSwapchain swapchain(device, surface, 384, 256);
            const auto check = [&](VkFormat format, VkFormat rebuildFrom) {
                SceneAssets assets(referenceSceneAssetPaths());
                const auto pixels =
                    TextureGpuReview::capture(instance.handle(), device, *window, assets, format, {0.5f, 0.5f, 0.5f},
                                              rebuildFrom);
                const size_t white = (112 * 384 + 240) * 4, gray = (112 * 384 + 176) * 4;
                for (int c = 0; c < 3; ++c)
                {
                    EXPECT_NEAR(pixels[white + c], 188, 1);
                    EXPECT_NEAR(pixels[gray + c], 92, 1);
                    EXPECT_NEAR(pixels[(64 * 384 + 320) * 4 + c], 128, 1);
                    EXPECT_NEAR(pixels[(160 * 384 + 320) * 4 + c], 128, 1);
                }
                EXPECT_EQ(pixels[white + 3], 255);
                EXPECT_EQ(pixels[((16 + 2 * 64 + 32) * 384 + 16 + 2 * 64 + 32) * 4 + 3], 255);
                expectReleased(referenceSceneAssetPaths());
            };
            check(swapchain.format(), VK_FORMAT_UNDEFINED);
            const auto alt =
                swapchain.format() == VK_FORMAT_B8G8R8A8_UNORM ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
            check(alt, swapchain.format());
            EXPECT_EQ(TextureGpuReview::countSceneTextureUploads(messages_.str()), 2u);
            EXPECT_EQ(countOccurrences(messages_.str(), "Created graphics pipeline:"), 3u);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadingTest, TextureSamplesAndUploadValidationMatchReferenceDirectionAndUi)
    {
        auto window = createWindow(false, 384, 256);
        {
            VulkanInstance instance(requiredExtensions(), ValidationMode::Required);
            GlfwSurface surface(instance, *window);
            VulkanDevice device(instance, surface);
            const std::array<uint8_t, 4> pixel{128, 128, 128, 255};
            EXPECT_THROW(VulkanImage::uploadRgba8(device, {device.properties().limits.maxImageDimension2D + 1, 1},
                                                  VK_FORMAT_R8G8B8A8_SRGB, pixel, VK_IMAGE_USAGE_SAMPLED_BIT),
                         Error::Exception);
            EXPECT_THROW(
                VulkanImage::uploadRgba8(device, {2, 1}, VK_FORMAT_R8G8B8A8_SRGB, pixel, VK_IMAGE_USAGE_SAMPLED_BIT),
                Error::Exception);
            auto image = VulkanImage::uploadRgba8(device, {1, 1}, VK_FORMAT_R8G8B8A8_SRGB, pixel, VK_IMAGE_USAGE_SAMPLED_BIT);
            EXPECT_EQ(image->format(), VK_FORMAT_R8G8B8A8_SRGB);
            EXPECT_NE(image->view(), VK_NULL_HANDLE);
            VulkanSwapchain swapchain(device, surface, 384, 256);
            EXPECT_EQ(swapchain.colorSpace(), VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);

            const std::array<std::array<int, 3>, 12> ref{{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0},
                                                          {0, 255, 255}, {255, 0, 255}, {128, 128, 128}, {255, 255, 255},
                                                          {255, 128, 0}, {128, 0, 255}, {17, 34, 51}, {0, 0, 0}}};
            const std::vector<uint8_t> dir{255, 255, 255, 255, 255, 128, 0, 255, 0, 0, 0, 255, 0, 0, 255, 255,
                                           128, 128, 128, 255, 255, 0, 0, 255, 0, 255, 0, 255, 255, 0, 255, 128,
                                           0, 255, 255, 255, 17, 34, 51, 0, 255, 255, 0, 255, 128, 0, 255, 255};
            for (const bool direction : {false, true})
            {
                auto paths = referenceSceneAssetPaths();
                if (direction)
                    paths.texture = "textures/direction_rgba.png";
                SceneAssets assets(paths);
                const int cols = direction ? 3 : 4, rows = direction ? 4 : 3;
                ASSERT_EQ(assets.texture->width(), cols);
                ASSERT_EQ(assets.texture->height(), rows);
                if (direction)
                    EXPECT_EQ(assets.texture->pixels(), dir);
                const auto px = TextureGpuReview::capture(instance.handle(), device, *window, assets, swapchain.format());
                for (int r = 0; r < rows; ++r)
                    for (int c = 0; c < cols; ++c)
                    {
                        const size_t src = r * cols + c;
                        const size_t off = ((16 + (2 * r + 1) * 192 / (2 * rows)) * 384 + 16 + (2 * c + 1) * 256 / (2 * cols)) * 4;
                        for (int ch = 0; ch < 3; ++ch)
                            EXPECT_NEAR(px[off + ch], direction ? dir[src * 4 + ch] : ref[src][ch], 1);
                        EXPECT_EQ(px[off + 3], 255);
                    }
                for (const auto p : {std::array{320, 64}, std::array{320, 160}})
                    for (int ch = 0; ch < 3; ++ch)
                        EXPECT_NEAR(px[(p[1] * 384 + p[0]) * 4 + ch], 128, 1);
                EXPECT_EQ(px[(34 * 384 + 290) * 4], 255);
                EXPECT_EQ(px[(34 * 384 + 290) * 4 + 1], 0);
                EXPECT_EQ(px[(34 * 384 + 290) * 4 + 2], 255);
                expectReleased(paths);
            }
        }
        expectCleanValidation();
    }
}  // namespace
