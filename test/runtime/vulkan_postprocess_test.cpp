#include "runtime/core/math/frustum.h"
#include "vulkan_review_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Render;
    using namespace Incubator::Render::Vulkan;
    using namespace Incubator::Test;

    class VulkanPostprocessTest : public VulkanReviewTest
    {};

    TEST_F(VulkanPostprocessTest, SsaoDarkensContactGeometryAndPreservesSkyboxAcrossSlotReuse)
    {
        Log::Registry::get("render.vulkan").setLevel(Log::Level::DEBUG);
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            auto& manager = Resource::ResourceManager::instance();
            const auto shader = [&](std::string_view path) {
                return manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, path);
            };
            const auto ao = shader("shaders/ssao.frag.spv");
            const auto blur = shader("shaders/ssao_blur.frag.spv");
            const auto skyVertex = shader("shaders/skybox.vert.spv");
            const auto skyFragment = shader("shaders/skybox.frag.spv");
            const auto bloomPrefilter = shader("shaders/bloom_prefilter.frag.spv");
            const auto bloomDown = shader("shaders/bloom_downsample.frag.spv");
            const auto bloomUp = shader("shaders/bloom_upsample.frag.spv");
            ASSERT_TRUE(ao && blur && skyVertex && skyFragment);
            ASSERT_TRUE(bloomPrefilter && bloomDown && bloomUp);
            const auto& aoWords = *ao.get<Resource::ShaderResource>();
            const auto& blurWords = *blur.get<Resource::ShaderResource>();
            EXPECT_THROW(renderer.prepareSsaoResources(aoWords, blurWords), Error::Exception);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            renderer.prepareSkyboxResources(*skyVertex.get<Resource::ShaderResource>(),
                                            *skyFragment.get<Resource::ShaderResource>());

            const std::array<uint16_t, 4> skyPixel{glm::packHalf1x16(0.10f), glm::packHalf1x16(0.20f),
                                                   glm::packHalf1x16(0.30f), glm::packHalf1x16(1.0f)};
            std::vector<uint16_t> cubePixels;
            for (uint32_t face = 0; face < 6u; ++face)
                cubePixels.insert(cubePixels.end(), skyPixel.begin(), skyPixel.end());
            const auto cube = renderer.createTexture(Resource::FloatTextureResource(
                {}, Resource::FloatTextureDimension::CubeMap, {{1, 1, std::move(cubePixels)}}));
            const auto lut = renderer.createTexture(Resource::FloatTextureResource(
                {}, Resource::FloatTextureDimension::Texture2D, {{1, 1, {0, 0, 0, 0x3c00}}}));
            renderer.prepareIblResources(cube, cube, lut);

            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            MaterialDesc desc{white, {0.42f, 0.42f, 0.42f}};
            desc.doubleSided = true;
            const auto material = renderer.createMaterial(desc);
            const auto plane = createLitPlane(renderer);
            const std::array draws{
                DrawItem{plane, material, glm::scale(glm::mat4(1), {1.5f, 1.45f, 1.0f})},
                DrawItem{plane, material, glm::scale(glm::translate(glm::mat4(1), {-0.375f, 0, 0.25f}),
                                                    {0.75f, 1.45f, 1.0f})},
                DrawItem{plane, material, glm::scale(glm::rotate(glm::translate(glm::mat4(1), {0, 0, 0.125f}),
                    glm::radians(90.0f), {0, 1, 0}), {0.25f, 1.45f, 1.0f})}};

            const auto capture = [&](const FrameInput& frame) {
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(frame.extent);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, frame, {0.04f, 0.04f, 0.04f, 1.0f});
                std::vector<uint8_t> pixels;
                Detail::RendererReviewAccess::withSceneOutput(renderer, output, [&](const auto& device, const auto& image) {
                    pixels = TextureGpuReview::captureMip(device, image, 0, {frame.extent.width, frame.extent.height});
                });
                return pixels;
            };
            auto frame = controlledFrame({128, 128}, draws);
            frame.display.toneMapping = ToneMappingMode::Off;
            frame.display.skyboxEnabled = true;
            frame.display.ssaoRadius = 0.55f;
            frame.display.ssaoIntensity = 2.5f;
            const auto baseline = capture(frame);
            frame.display.ssaoEnabled = true;
            EXPECT_EQ(capture(frame), baseline);
            renderer.prepareSsaoResources(aoWords, blurWords);
            EXPECT_THROW(renderer.prepareSsaoResources(aoWords, blurWords), Error::Exception);
            frame.display.ssaoEnabled = false;
            EXPECT_EQ(capture(frame), baseline);
            EXPECT_EQ(countOccurrences(messages_.str(), "Created SSAO targets:"), 0u);

            frame.display.ssaoEnabled = true;
            std::vector<uint8_t> occluded;
            for (size_t frameIndex = 0; frameIndex < 3; ++frameIndex)
                occluded = capture(frame);
            EXPECT_EQ(countOccurrences(messages_.str(), "Created SSAO targets:"), 2u);
            const auto averageRed = [](const std::vector<uint8_t>& image, FrameExtent extent, uint32_t startX) {
                float sum = 0.0f;
                for (uint32_t y = 44; y < 84; ++y)
                    for (uint32_t x = startX; x < startX + 6; ++x)
                        sum += image.at((size_t(y) * extent.width + x) * 4u);
                return sum / 240.0f;
            };
            EXPECT_GT(averageRed(baseline, frame.extent, 65) - averageRed(occluded, frame.extent, 65), 8.0f);
            EXPECT_NEAR(averageRed(baseline, frame.extent, 101), averageRed(occluded, frame.extent, 101), 1.0f);
            expectLinearPixel(baseline, {0.10f, 0.20f, 0.30f}, 8, 8, frame.extent.width);
            const auto skyBytes = size_t(frame.extent.width) * 14u * 4u;
            EXPECT_TRUE(std::equal(baseline.begin(), baseline.begin() + skyBytes, occluded.begin()));

            renderer.prepareBloomResources(*bloomPrefilter.get<Resource::ShaderResource>(),
                                           *bloomDown.get<Resource::ShaderResource>(),
                                           *bloomUp.get<Resource::ShaderResource>());
            frame.display.bloomEnabled = true;
            frame.display.bloomThreshold = 0.20f;
            frame.display.bloomIntensity = 0.15f;
            const auto occludedWithBloom = capture(frame);
            frame.display.ssaoEnabled = false;
            const auto baselineWithBloom = capture(frame);
            const auto averageBloom = [&](const std::vector<uint8_t>& composite, const std::vector<uint8_t>& base) {
                float sum = 0.0f;
                for (uint32_t y = 44; y < 84; ++y)
                    for (uint32_t x = 65; x < 71; ++x)
                    {
                        const auto index = (size_t(y) * frame.extent.width + x) * 4u;
                        const auto srgb = glm::vec3(composite.at(index), base.at(index), 0) / 255.0f;
                        const auto linear = linearFromSrgb(srgb);
                        sum += linear.x - linear.y;
                    }
                return sum / 240.0f;
            };
            EXPECT_GT(averageBloom(baselineWithBloom, baseline), 0.02f);
            EXPECT_NEAR(averageBloom(occludedWithBloom, occluded), averageBloom(baselineWithBloom, baseline), 0.008f);

            frame.display.bloomEnabled = false;
            frame.display.ssaoEnabled = true;
            frame.display.ssaoIntensity = 0.0f;
            EXPECT_EQ(capture(frame), baseline);
            frame.display.ssaoEnabled = false;
            EXPECT_EQ(capture(frame), baseline);
            frame = controlledFrame({160, 128}, draws);
            frame.camera.projection = glm::perspectiveRH_ZO(glm::radians(48.0f), 1.25f, 0.1f, 10.0f);
            frame.camera.projection[1][1] *= -1.0f;
            const auto perspective = capture(frame);
            frame.display.ssaoEnabled = true;
            frame.display.ssaoIntensity = 2.5f;
            const auto perspectiveAo = capture(frame);
            EXPECT_GT(averageRed(perspective, frame.extent, 81) - averageRed(perspectiveAo, frame.extent, 81), 8.0f);
            EXPECT_TRUE(std::equal(perspective.begin(), perspective.begin() + frame.extent.width * 4u,
                                   perspectiveAo.begin()));
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, ThumbnailDisplayIsIndependentAndUiDeletionWaitsForSubmittedFrames)
    {
        auto window = createWindow();
        SceneAssets assets;
        Texture thumbnail, retainedUntilClose;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            const Resource::TextureResource white({}, 1, 1, {255, 255, 255, 255});
            const auto base = renderer.createTexture(white, TextureMipMode::BaseLevel, TextureColorSpace::Srgb);
            const auto plane = createLitPlane(renderer);
            const auto red = renderer.createMaterial({base, {1.0f, 0.02f, 0.01f}});
            const std::array draws{DrawItem{plane, red, glm::mat4(1)}};
            ASSERT_TRUE(renderer.beginUiFrame());
            const auto viewport = renderer.prepareSceneTarget({96, 64});
            renderer.imgui().endFrame();
            renderer.drawSceneTarget(viewport, controlledFrame({96, 64}, draws), {0, 0.4f, 0, 1});
            const auto before = renderer.captureLastSceneViewport();
            ASSERT_TRUE(before);
            const auto samples = Detail::RendererReviewAccess::completedViewportSampleCount(renderer);
            const auto statistics = renderer.lastViewportStats();
            ASSERT_TRUE(statistics.hasCompletedSample);

            const auto ui = renderer.beginUiFrame();
            ASSERT_TRUE(ui);
            auto resources = renderer.createResources();
            constexpr FrameExtent extent{64, 32};
            auto frame = controlledFrame(extent, draws);
            frame.display.bloomEnabled = true;
            const std::array<float, 4> blue{0.0f, 0.0f, 0.5f, 1.0f};
            EXPECT_FALSE(renderer.renderThumbnail(resources, frame, blue, {0, 32}));
            const auto preview = renderer.renderThumbnail(resources, frame, blue, extent);
            ASSERT_TRUE(preview);
            thumbnail = *preview;
            Detail::RendererReviewAccess::withTexture(renderer, thumbnail, [&](const auto& device, const auto& image) {
                EXPECT_EQ(image.format(), VK_FORMAT_R8G8B8A8_UNORM);
                EXPECT_EQ(image.extent().width, extent.width);
                EXPECT_EQ(image.extent().height, extent.height);
                const auto pixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                ASSERT_EQ(pixels.size(), size_t(extent.width) * extent.height * 4);
                const size_t center = (extent.height / 2 * extent.width + extent.width / 2) * 4;
                EXPECT_GT(pixels[center], 180);
                EXPECT_LT(pixels[center + 1], 80);
                EXPECT_EQ(pixels[0], 0);
                EXPECT_NEAR(pixels[2], 128, 1);
            });
            const auto after = renderer.captureLastSceneViewport();
            ASSERT_TRUE(after);
            EXPECT_EQ(after->extent, before->extent);
            EXPECT_EQ(after->rgba8, before->rgba8);
            EXPECT_EQ(Detail::RendererReviewAccess::completedViewportSampleCount(renderer), samples);
            EXPECT_EQ(renderer.lastViewportStats().gpuTimeMs, statistics.gpuTimeMs);
            EXPECT_EQ(renderer.lastViewportStats().sceneDrawCount, statistics.sceneDrawCount);

            const uint64_t id = renderer.registerUiTexture(thumbnail);
            ASSERT_NE(id, 0u);
            retainedUntilClose = renderer.createTexture(resources, white);
            EXPECT_NE(renderer.registerUiTexture(retainedUntilClose), 0u);
            resources.reset();
            EXPECT_TRUE(thumbnail.valid());
            ImGui::SetNextWindowPos({8, 8});
            ImGui::SetNextWindowSize({128, 96});
            ImGui::Begin("Thumbnail lifecycle");
            ImGui::Image(static_cast<ImTextureID>(id), {64, 32});
            ImGui::End();
            renderer.unregisterUiTexture(id);
            renderer.imgui().endFrame();
            auto* data = renderer.imgui().drawData();
            renderer.drawFrame(controlledFrame(*ui, {}), {0, 0, 0, 1},
                               [&](void* cmd) { renderer.imgui().recordDrawData(data, cmd); });
            ASSERT_TRUE(renderer.beginUiFrame());
            EXPECT_TRUE(thumbnail.valid());
            renderer.imgui().endFrame();
            Detail::RendererReviewAccess::waitForFrames(renderer);
            EXPECT_FALSE(thumbnail.valid());
            EXPECT_TRUE(retainedUntilClose.valid());
        }
        EXPECT_FALSE(retainedUntilClose.valid());
        expectCleanValidation();
    }


    TEST_F(VulkanPostprocessTest, LinearHdrSceneTargetPreservesSuperBrightValuesAndDepth)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const auto white = renderer.createTexture(whiteTex, TextureMipMode::BaseLevel, TextureColorSpace::Srgb);
            const std::array<MeshVertex, 4> quadVertices{
                MeshVertex{{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
                MeshVertex{{0.5f, -0.5f, 0.0f}, {1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
                MeshVertex{{0.5f, 0.5f, 0.0f}, {1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
                MeshVertex{{-0.5f, 0.5f, 0.0f}, {0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}};
            const std::array<uint32_t, 6> quadIndices{0, 1, 2, 0, 2, 3};
            const auto quad = renderer.createMesh(quadVertices, quadIndices);

            MaterialDesc leftDesc{white, {0.5f, 0.4f, 0.35f}};
            leftDesc.shading = ShadingMode::Lambert;
            const auto leftMat = renderer.createMaterial(leftDesc);

            MaterialDesc rightDesc{white, {1.0f, 0.8f, 0.5f}};
            rightDesc.shading = ShadingMode::Lambert;
            const auto rightMat = renderer.createMaterial(rightDesc);

            MaterialDesc occluderDesc{white, {0.2f, 0.2f, 0.2f}};
            occluderDesc.shading = ShadingMode::Unlit;
            const auto occluderMat = renderer.createMaterial(occluderDesc);

            const Lighting brightLight{{0.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 4.0f, 0.0f};
            constexpr FrameExtent EXTENT{128, 64};
            const std::array<float, 4> clearColor{0.1f, 0.2f, 0.3f, 0.0f};

            // 1. 两个超亮样本在 VK_FORMAT_R16G16B16A16_SFLOAT 中保留各自大于 1.0 的线性值，背景 alpha 为 0。
            const std::array draws{
                DrawItem{quad, leftMat, glm::translate(glm::mat4(1.0f), {-0.5f, 0.0f, 0.5f}) *
                                            glm::scale(glm::mat4(1.0f), {0.4f, 0.6f, 1.0f})},
                DrawItem{quad, rightMat, glm::translate(glm::mat4(1.0f), {0.5f, 0.0f, 0.5f}) *
                                             glm::scale(glm::mat4(1.0f), {0.4f, 0.6f, 1.0f})}};
            const FrameInput hdrInput{EXTENT, {glm::mat4(1.0f), glm::mat4(1.0f)}, draws, brightLight};
            std::vector<std::array<float, 4>> hdrPixels;
            Detail::RendererReviewAccess::withHdrSceneTarget(
                renderer, hdrInput, clearColor, [&](const auto& device, const auto& image) {
                    EXPECT_EQ(image.format(), VK_FORMAT_R16G16B16A16_SFLOAT);
                    hdrPixels = TextureGpuReview::captureRgba16f(device, image, {EXTENT.width, EXTENT.height});
                });
            ASSERT_EQ(hdrPixels.size(), size_t(EXTENT.width) * EXTENT.height);

            const auto& leftPx = hdrPixels[size_t(32) * EXTENT.width + 32];
            const auto& rightPx = hdrPixels[size_t(32) * EXTENT.width + 96];
            const auto& bgPx = hdrPixels[size_t(32) * EXTENT.width + 64];

            for (int c = 0; c < 3; ++c)
            {
                EXPECT_GT(leftPx[c], 1.0f);
                EXPECT_GT(rightPx[c], leftPx[c] + 0.5f);
            }
            EXPECT_NEAR(leftPx[0], 2.0f, 0.01f);
            EXPECT_NEAR(leftPx[1], 1.6f, 0.01f);
            EXPECT_NEAR(leftPx[2], 1.4f, 0.01f);
            EXPECT_NEAR(leftPx[3], 1.0f, 0.001f);

            EXPECT_NEAR(rightPx[0], 4.0f, 0.01f);
            EXPECT_NEAR(rightPx[1], 3.2f, 0.01f);
            EXPECT_NEAR(rightPx[2], 2.0f, 0.01f);
            EXPECT_NEAR(rightPx[3], 1.0f, 0.001f);

            EXPECT_NEAR(bgPx[0], clearColor[0], 0.005f);
            EXPECT_NEAR(bgPx[1], clearColor[1], 0.005f);
            EXPECT_NEAR(bgPx[2], clearColor[2], 0.005f);
            EXPECT_NEAR(bgPx[3], 0.0f, 0.001f);

            // 2. 验证 HDR 场景目标深度测试生效（更近的 Unlit 遮挡物覆盖后方超亮方块）。
            const std::array depthDraws{
                DrawItem{quad, rightMat, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.8f}) *
                                             glm::scale(glm::mat4(1.0f), {0.6f, 0.6f, 1.0f})},
                DrawItem{quad, occluderMat, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.2f}) *
                                                glm::scale(glm::mat4(1.0f), {0.4f, 0.4f, 1.0f})}};
            Detail::RendererReviewAccess::withHdrSceneTarget(
                renderer, FrameInput{EXTENT, {glm::mat4(1.0f), glm::mat4(1.0f)}, depthDraws, brightLight}, clearColor,
                [&](const auto& device, const auto& image) {
                    hdrPixels = TextureGpuReview::captureRgba16f(device, image, {EXTENT.width, EXTENT.height});
                });
            const auto& occludedPx = hdrPixels[size_t(32) * EXTENT.width + 64];
            EXPECT_NEAR(occludedPx[0], 0.2f, 0.01f);
            EXPECT_NEAR(occludedPx[1], 0.2f, 0.01f);
            EXPECT_NEAR(occludedPx[2], 0.2f, 0.01f);
            EXPECT_NEAR(occludedPx[3], 1.0f, 0.001f);

            // 3. 验证同 Renderer 下现有 drawFrame LDR 路径不受影响（含 Unlit/Lambert/Pbr 三种模式）。
            auto orthoProj = glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
            orthoProj[1][1] *= -1.0f;
            const CameraMatrices pbrCamera{
                glm::lookAtRH(glm::vec3(0.0f, 0.0f, 2.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f)), orthoProj};
            MaterialDesc pbrDesc{white, {0.5f, 0.5f, 0.5f}};
            pbrDesc.shading = ShadingMode::Pbr;
            pbrDesc.metallic = 0.0f;
            pbrDesc.roughness = 0.5f;
            const auto pbrMat = renderer.createMaterial(pbrDesc);
            const std::array pbrDraw{DrawItem{quad, pbrMat, glm::mat4(1.0f)}};
            Detail::RendererReviewAccess::withFrame(
                renderer,
                FrameInput{{384, 256}, pbrCamera, pbrDraw, {{0.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 0.6f, 0.1f}},
                [&](const auto& device, const auto& pipeline, auto frameSet, auto nativeDraws) {
                    const auto ldrPx = TextureGpuReview::captureDraws(device, pipeline, frameSet, nativeDraws);
                    expectLinearPixel(ldrPx, glm::vec3(0.434f));
                });
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, DisplayPassToneMappingExposureBackgroundAndSlotResizeValidation)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);

            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const auto white = renderer.createTexture(whiteTex, TextureMipMode::BaseLevel, TextureColorSpace::Srgb);
            const std::array<MeshVertex, 4> quadVertices{
                MeshVertex{{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
                MeshVertex{{0.5f, -0.5f, 0.0f}, {1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
                MeshVertex{{0.5f, 0.5f, 0.0f}, {1.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
                MeshVertex{{-0.5f, 0.5f, 0.0f}, {0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}};
            const std::array<uint32_t, 6> quadIndices{0, 1, 2, 0, 2, 3};
            const auto quad = renderer.createMesh(quadVertices, quadIndices);

            MaterialDesc leftDesc{white, {0.5f, 0.25f, 0.1f}};
            leftDesc.shading = ShadingMode::Lambert;
            const auto leftMat = renderer.createMaterial(leftDesc);

            MaterialDesc rightDesc{white, {1.0f, 0.8f, 0.5f}};
            rightDesc.shading = ShadingMode::Lambert;
            const auto rightMat = renderer.createMaterial(rightDesc);

            const std::array draws{
                DrawItem{quad, leftMat, glm::translate(glm::mat4(1.0f), {-0.5f, 0.0f, 0.5f}) *
                                            glm::scale(glm::mat4(1.0f), {0.4f, 0.6f, 1.0f})},
                DrawItem{quad, rightMat, glm::translate(glm::mat4(1.0f), {0.5f, 0.0f, 0.5f}) *
                                             glm::scale(glm::mat4(1.0f), {0.4f, 0.6f, 1.0f})}};
            const Lighting brightLight{{0.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 4.0f, 0.0f};
            const std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};

            // 1. 未准备显示 Shader 时 drawSceneTarget 拒绝执行。
            {
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget({128, 64});
                renderer.imgui().endFrame();
                EXPECT_THROW(renderer.drawSceneTarget(output, {{128, 64}, {glm::mat4(1), glm::mat4(1)}, draws}, clearColor),
                             Error::Exception);
                Detail::RendererReviewAccess::waitForFrames(renderer);
            }

            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            const Resource::ShaderResource emptyShader({}, {});
            EXPECT_THROW(renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment),
                         Error::Exception);
            EXPECT_THROW(renderer.prepareDisplayResources(emptyShader, *assets.displayFragment), Error::Exception);

            // 2. 非法曝光范围校验。
            {
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget({128, 64});
                renderer.imgui().endFrame();
                for (float badEv : {-8.5f, 8.5f, std::numeric_limits<float>::quiet_NaN()})
                {
                    FrameInput badInput{{128, 64}, {glm::mat4(1), glm::mat4(1)}, draws, brightLight};
                    badInput.display = {ToneMappingMode::Reinhard, badEv};
                    EXPECT_THROW(renderer.drawSceneTarget(output, badInput, clearColor), Error::Exception);
                }
                Detail::RendererReviewAccess::waitForFrames(renderer);
            }

            const auto renderAndCapture = [&](FrameExtent extent, std::span<const DrawItem> frameDraws,
                                              DisplaySettings display) {
                const auto uiExtent = renderer.beginUiFrame();
                EXPECT_TRUE(uiExtent);
                const auto output = renderer.prepareSceneTarget(extent);
                ImGui::Begin("Viewport");
                ImGui::Image(static_cast<ImTextureID>(renderer.sceneImage(output)),
                             ImVec2(float(extent.width), float(extent.height)));
                ImGui::End();
                renderer.imgui().endFrame();
                auto* drawData = renderer.imgui().drawData();
                FrameInput input{extent, {glm::mat4(1.0f), glm::mat4(1.0f)}, frameDraws, brightLight};
                input.display = display;
                renderer.drawSceneTarget(output, input, clearColor,
                                         [&](void* cmd) { renderer.imgui().recordDrawData(drawData, cmd); });
                std::vector<uint8_t> pixels;
                Detail::RendererReviewAccess::withSceneOutput(
                    renderer, output, [&](const auto& device, const auto& image) {
                        EXPECT_EQ(image.format(), VK_FORMAT_R8G8B8A8_UNORM);
                        pixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                    });
                return pixels;
            };

            // 3. 空场景直接输出原有 clearColor。
            {
                const auto px = renderAndCapture({128, 64}, {}, {ToneMappingMode::Reinhard, 0.0f});
                const size_t bgOff = (32u * 128u + 64u) * 4u;
                EXPECT_NEAR(px[bgOff + 0], clearColor[0] * 255.0f, 1.5f);
                EXPECT_NEAR(px[bgOff + 1], clearColor[1] * 255.0f, 1.5f);
                EXPECT_NEAR(px[bgOff + 2], clearColor[2] * 255.0f, 1.5f);
                EXPECT_EQ(px[bgOff + 3], 255u);
            }

            // 4. Off 模式：先按 EV 应用曝光缩放，再钳制到 [0, 1] 并编码 sRGB；未覆盖背景仍为 clearColor。
            {
                const auto offZero = renderAndCapture({128, 64}, draws, {ToneMappingMode::Off, 0.0f});
                // left = {2.0, 1.0, 0.4} -> clamped = {1.0, 1.0, 0.4}
                expectLinearPixel(offZero, glm::vec3(1.0f, 1.0f, 0.4f), 32, 32, 128);
                // right = {4.0, 3.2, 2.0} -> clamped = {1.0, 1.0, 1.0}
                expectLinearPixel(offZero, glm::vec3(1.0f, 1.0f, 1.0f), 96, 32, 128);
                const size_t bgOff = (32u * 128u + 64u) * 4u;
                EXPECT_NEAR(offZero[bgOff + 0], clearColor[0] * 255.0f, 1.5f);

                const auto offMinus2 = renderAndCapture({128, 64}, draws, {ToneMappingMode::Off, -2.0f});
                EXPECT_NE(offMinus2, offZero);
                // scale = 0.25 -> left = {0.5, 0.25, 0.1}, right = {1.0, 0.8, 0.5}
                expectLinearPixel(offMinus2, glm::vec3(0.5f, 0.25f, 0.1f), 32, 32, 128);
                expectLinearPixel(offMinus2, glm::vec3(1.0f, 0.8f, 0.5f), 96, 32, 128);
                EXPECT_NEAR(offMinus2[bgOff + 0], clearColor[0] * 255.0f, 1.5f);
            }

            // 5. Reinhard 模式：参考像素正确、两个超亮样本可区分，且 +/-1 EV 曝光关系正确。
            {
                const auto reinhard0 = renderAndCapture({128, 64}, draws, {ToneMappingMode::Reinhard, 0.0f});
                const glm::vec3 leftHdr(2.0f, 1.0f, 0.4f);
                const glm::vec3 rightHdr(4.0f, 3.2f, 2.0f);
                expectLinearPixel(reinhard0, leftHdr / (1.0f + leftHdr), 32, 32, 128);
                expectLinearPixel(reinhard0, rightHdr / (1.0f + rightHdr), 96, 32, 128);
                const size_t leftOff = (32u * 128u + 32u) * 4u;
                const size_t rightOff = (32u * 128u + 96u) * 4u;
                EXPECT_GT(reinhard0[rightOff + 0], reinhard0[leftOff + 0] + 10);

                const auto reinhardPlus1 = renderAndCapture({128, 64}, draws, {ToneMappingMode::Reinhard, 1.0f});
                const glm::vec3 leftPlus1 = leftHdr * 2.0f;
                expectLinearPixel(reinhardPlus1, leftPlus1 / (1.0f + leftPlus1), 32, 32, 128);

                const auto reinhardMinus1 = renderAndCapture({128, 64}, draws, {ToneMappingMode::Reinhard, -1.0f});
                const glm::vec3 leftMinus1 = leftHdr * 0.5f;
                expectLinearPixel(reinhardMinus1, leftMinus1 / (1.0f + leftMinus1), 32, 32, 128);
            }

            // 6. 连续帧复用旧帧槽与视口尺寸重建（128x64 -> 192x96 -> 128x64）在 Required Validation 下无错误。
            for (const FrameExtent extent : {FrameExtent{192, 96}, FrameExtent{192, 96}, FrameExtent{128, 64},
                                             FrameExtent{128, 64}})
            {
                const auto px = renderAndCapture(extent, draws, {ToneMappingMode::Reinhard, 0.0f});
                const glm::vec3 rightHdr(4.0f, 3.2f, 2.0f);
                expectLinearPixel(px, rightHdr / (1.0f + rightHdr), (extent.width * 3u) / 4u, extent.height / 2u,
                                  extent.width);
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, OffscreenFxaaSmoothingBaselineTogglesAndResizeValidation)
    {
        auto window = createWindow();
        SceneAssets assets;
        auto fxaaHold = Resource::ResourceManager::instance().hold<Resource::ShaderResource>(
            Resource::ResourceType::SHADER, "shaders/fxaa.frag.spv");
        ASSERT_TRUE(fxaaHold);
        const auto fxaaWords = fxaaHold.get<Resource::ShaderResource>()->words();
        fxaaHold.reset();
        const Resource::ShaderResource fxaaShader({}, fxaaWords);
        const Resource::ShaderResource emptyShader({}, {});
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);

            // 1. 准备顺序与未准备 FXAA 的错误边界。
            EXPECT_THROW(renderer.prepareFxaaResources(fxaaShader), Error::Exception);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            EXPECT_THROW(renderer.prepareFxaaResources(emptyShader), Error::Exception);

            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const auto white = renderer.createTexture(whiteTex, TextureMipMode::BaseLevel, TextureColorSpace::Srgb);
            MaterialDesc matDesc{white, {0.9f, 0.9f, 0.9f}};
            matDesc.shading = ShadingMode::Unlit;
            const auto whiteMat = renderer.createMaterial(matDesc);

            // 固定对照几何：左侧高反差浅斜边三角（含大块纯白内部区域），右侧斜置细线条。
            const std::vector<MeshVertex> contrastVertices{
                // 三角形（索引 0, 1, 2）：斜边自 (-1.45, -0.30) 至 (-0.15, 0.45)，内部纯色覆盖右下角区域
                MeshVertex{{-1.45f, -0.30f, 0.0f}, {0.0f, 0.0f}},
                MeshVertex{{-0.15f, -0.75f, 0.0f}, {1.0f, 0.0f}},
                MeshVertex{{-0.15f, 0.45f, 0.0f}, {1.0f, 1.0f}},
                // 细线条（索引 3..6）：从 (0.20, -0.45) 至 (1.35, 0.45) 的约 1.2px 细斜带
                MeshVertex{{0.20f, -0.458f, 0.0f}, {0.0f, 0.0f}},
                MeshVertex{{0.20f, -0.442f, 0.0f}, {0.0f, 1.0f}},
                MeshVertex{{1.35f, 0.458f, 0.0f}, {1.0f, 1.0f}},
                MeshVertex{{1.35f, 0.442f, 0.0f}, {1.0f, 0.0f}},
            };
            const std::array<uint32_t, 9> contrastIndices{0, 1, 2, 3, 5, 4, 3, 6, 5};
            const auto mesh = renderer.createMesh(contrastVertices, contrastIndices);
            const std::array draws{DrawItem{mesh, whiteMat, glm::mat4(1.0f)}};
            releaseCpuAssets(assets);

            const std::array<float, 4> clearColor{0.04f, 0.05f, 0.08f, 1.0f};
            const auto makeCamera = [](FrameExtent extent) {
                const float aspect = float(extent.width) / float(extent.height);
                auto projection = glm::orthoRH_ZO(-aspect, aspect, -1.0f, 1.0f, 0.1f, 10.0f);
                projection[1][1] *= -1.0f;
                return CameraMatrices{
                    glm::lookAtRH(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
                    projection};
            };

            // 未准备 FXAA 时以 fxaa=true 提交 drawSceneTarget 应明确抛错，但不破坏后续准备。
            {
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto invalidFxaaOut = renderer.prepareSceneTarget({320, 180}, true);
                EXPECT_TRUE(invalidFxaaOut.fxaaEnabled());
                renderer.imgui().endFrame();
                FrameInput input{{320, 180}, makeCamera({320, 180}), draws};
                input.display = {ToneMappingMode::Reinhard, 0.0f};
                EXPECT_THROW(renderer.drawSceneTarget(invalidFxaaOut, input, clearColor), Error::Exception);
                Detail::RendererReviewAccess::waitForFrames(renderer);
            }

            renderer.prepareFxaaResources(fxaaShader);
            EXPECT_THROW(renderer.prepareFxaaResources(fxaaShader), Error::Exception);

            const auto renderSceneTarget = [&](FrameExtent extent, bool fxaa) {
                const auto uiExtent = renderer.beginUiFrame();
                EXPECT_TRUE(uiExtent);
                const auto output = renderer.prepareSceneTarget(extent, fxaa);
                EXPECT_EQ(output.fxaaEnabled(), fxaa);
                ImGui::Begin("Viewport");
                ImGui::Image(static_cast<ImTextureID>(renderer.sceneImage(output)),
                             ImVec2(float(extent.width), float(extent.height)));
                ImGui::End();
                renderer.imgui().endFrame();
                auto* drawData = renderer.imgui().drawData();
                FrameInput input{extent, makeCamera(extent), draws};
                input.display = {ToneMappingMode::Reinhard, 0.0f};
                renderer.drawSceneTarget(output, input, clearColor,
                                         [&](void* cmd) { renderer.imgui().recordDrawData(drawData, cmd); });
                std::vector<uint8_t> pixels;
                Detail::RendererReviewAccess::withSceneOutput(
                    renderer, output, [&](const auto& device, const auto& image) {
                        EXPECT_EQ(image.format(), VK_FORMAT_R8G8B8A8_UNORM);
                        pixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                    });
                return pixels;
            };

            const auto lumaOf = [&](const std::vector<uint8_t>& px, uint32_t x, uint32_t y, uint32_t w) {
                const size_t off = (size_t(y) * w + x) * 4u;
                return (int(px[off]) * 299 + int(px[off + 1]) * 587 + int(px[off + 2]) * 114) / 1000;
            };
            const auto pixelEqual = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, uint32_t x,
                                       uint32_t y, uint32_t w) {
                const size_t off = (size_t(y) * w + x) * 4u;
                return a[off] == b[off] && a[off + 1] == b[off + 1] && a[off + 2] == b[off + 2] &&
                       a[off + 3] == b[off + 3];
            };

            // 2. 固定输入 320x180 下的开关基线对比，并保存对照图到 build/review/。
            constexpr FrameExtent BASE_EXTENT{320, 180};
            const auto offBaseline = renderSceneTarget(BASE_EXTENT, false);
            const auto onBaseline = renderSceneTarget(BASE_EXTENT, true);
            ASSERT_EQ(offBaseline.size(), size_t(BASE_EXTENT.width) * BASE_EXTENT.height * 4u);
            ASSERT_EQ(onBaseline.size(), offBaseline.size());

            // 远离边缘的背景纯色与三角形纯白内部像素保持一致。
            const int bgLuma = lumaOf(offBaseline, 16, 16, BASE_EXTENT.width);
            const int fgLuma = lumaOf(offBaseline, 130, 135, BASE_EXTENT.width);
            EXPECT_LT(bgLuma, 25);
            EXPECT_GT(fgLuma, 170);
            for (uint32_t y = 12; y <= 24; ++y)
                for (uint32_t x = 12; x <= 24; ++x)
                    EXPECT_TRUE(pixelEqual(offBaseline, onBaseline, x, y, BASE_EXTENT.width));
            for (uint32_t y = 128; y <= 142; ++y)
                for (uint32_t x = 124; x <= 136; ++x)
                    EXPECT_TRUE(pixelEqual(offBaseline, onBaseline, x, y, BASE_EXTENT.width));

            // 统计斜边区域内的中间过渡像素数量（关闭时应为 0，开启时应显著出现）。
            auto countEdgeIntermediates = [&](const std::vector<uint8_t>& px, uint32_t w, uint32_t h,
                                              uint32_t xMin, uint32_t xMax, uint32_t yMin, uint32_t yMax) {
                int count = 0;
                for (uint32_t y = yMin; y < yMax; ++y)
                    for (uint32_t x = xMin; x < xMax; ++x)
                    {
                        const size_t off = (size_t(y) * w + x) * 4u;
                        EXPECT_EQ(px[off + 3], 255u);
                        const int lum = lumaOf(px, x, y, w);
                        if (lum > bgLuma + 8 && lum < fgLuma - 8)
                            ++count;
                    }
                return count;
            };
            const int offDiagIntermediates = countEdgeIntermediates(offBaseline, 320, 180, 35, 135, 45, 115);
            const int onDiagIntermediates = countEdgeIntermediates(onBaseline, 320, 180, 35, 135, 45, 115);
            EXPECT_EQ(offDiagIntermediates, 0);
            EXPECT_GT(onDiagIntermediates, 20);

            // 右侧细线区域同样产生中间抗锯齿过渡像素。
            const int offLineIntermediates = countEdgeIntermediates(offBaseline, 320, 180, 175, 290, 45, 140);
            const int onLineIntermediates = countEdgeIntermediates(onBaseline, 320, 180, 175, 290, 45, 140);
            EXPECT_EQ(offLineIntermediates, 0);
            EXPECT_GT(onLineIntermediates, 20);

            // 保存固定机位对照结果到 build/review/fxaa-off.ppm 与 build/review/fxaa-on.ppm。
            const auto reviewDir = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR).parent_path().parent_path() / "review";
            WindowCapture::save({int(BASE_EXTENT.width), int(BASE_EXTENT.height), offBaseline},
                                reviewDir / "fxaa-off.ppm");
            WindowCapture::save({int(BASE_EXTENT.width), int(BASE_EXTENT.height), onBaseline},
                                reviewDir / "fxaa-on.ppm");

            // 3. 同一帧槽连续帧开关切换：关闭严格保持 LDR 基线，开启保持一致 FXAA 输出。
            for (const bool fxaa : {false, true, true, false, false, true})
            {
                const auto px = renderSceneTarget(BASE_EXTENT, fxaa);
                EXPECT_EQ(px, fxaa ? onBaseline : offBaseline);
            }

            // 4. 尺寸重建（480x270 -> 240x136）下开关及双帧槽输出均正确。
            for (const FrameExtent extent : {FrameExtent{480, 270}, FrameExtent{240, 136}})
            {
                for (int slotPass = 0; slotPass < 2; ++slotPass)
                {
                    const auto offPx = renderSceneTarget(extent, false);
                    const auto onPx = renderSceneTarget(extent, true);
                    EXPECT_TRUE(pixelEqual(offPx, onPx, 8, 8, extent.width));
                    const uint32_t xMin = extent.width / 10u;
                    const uint32_t xMax = (extent.width * 45u) / 100u;
                    const uint32_t yMin = extent.height / 4u;
                    const uint32_t yMax = (extent.height * 65u) / 100u;
                    EXPECT_EQ(countEdgeIntermediates(offPx, extent.width, extent.height, xMin, xMax, yMin, yMax), 0);
                    EXPECT_GT(countEdgeIntermediates(onPx, extent.width, extent.height, xMin, xMax, yMin, yMax), 10);
                }
            }

            // 5. 同 Renderer 下直接呈现路径 drawFrame 继续可用且不录制 FXAA。
            const auto extent = renderer.beginUiFrame();
            ASSERT_TRUE(extent);
            renderer.imgui().endFrame();
            renderer.drawFrame(FrameInput{*extent, makeCamera(*extent), draws}, clearColor);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, OffscreenViewportStatsLifecycleAndComparisonReport)
    {
        auto window = createWindow();
        SceneAssets assets;
        auto fxaaHold = Resource::ResourceManager::instance().hold<Resource::ShaderResource>(
            Resource::ResourceType::SHADER, "shaders/fxaa.frag.spv");
        auto shadowHold = Resource::ResourceManager::instance().hold<Resource::ShaderResource>(
            Resource::ResourceType::SHADER, "shaders/shadow.vert.spv");
        ASSERT_TRUE(fxaaHold);
        ASSERT_TRUE(shadowHold);
        const Resource::ShaderResource fxaaShader({}, fxaaHold.get<Resource::ShaderResource>()->words());
        const Resource::ShaderResource shadowShader({}, shadowHold.get<Resource::ShaderResource>()->words());
        fxaaHold.reset();
        shadowHold.reset();

        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            renderer.prepareFxaaResources(fxaaShader);
            renderer.prepareShadowResources(shadowShader);

            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const auto white = renderer.createTexture(whiteTex, TextureMipMode::BaseLevel, TextureColorSpace::Srgb);
            MaterialDesc groundMatDesc{white, {0.72f, 0.74f, 0.78f}};
            groundMatDesc.shading = ShadingMode::Lambert;
            const auto groundMat = renderer.createMaterial(groundMatDesc);
            MaterialDesc cubeMatDesc{white, {0.88f, 0.45f, 0.25f}};
            cubeMatDesc.shading = ShadingMode::Lambert;
            const auto cubeMat = renderer.createMaterial(cubeMatDesc);

            const auto cubeData = Demo::makeCubeMesh();
            const auto cubeMesh = renderer.createMesh(cubeData.vertices, cubeData.indices);
            const glm::mat4 groundModel =
                glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.6f, 0.0f)), glm::vec3(5.0f, 0.2f, 5.0f));
            const glm::mat4 casterA =
                glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(-0.8f, 0.2f, 0.2f)), glm::radians(28.0f),
                            glm::vec3(0.0f, 1.0f, 0.0f));
            const glm::mat4 casterB =
                glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(0.9f, 0.0f, -0.5f)), glm::vec3(0.8f, 1.2f, 0.8f));
            const std::array draws{
                DrawItem{cubeMesh, groundMat, groundModel},
                DrawItem{cubeMesh, cubeMat, casterA},
                DrawItem{cubeMesh, cubeMat, casterB},
            };
            releaseCpuAssets(assets);

            // 1. 首帧提交前无完成样本；零尺寸不会产生样本。
            EXPECT_FALSE(renderer.lastViewportStats().hasCompletedSample);
            EXPECT_EQ(Detail::RendererReviewAccess::completedViewportSampleCount(renderer), 0u);
            EXPECT_FALSE(renderer.prepareSceneTarget({0, 0}, false).valid());
            EXPECT_EQ(Detail::RendererReviewAccess::completedViewportSampleCount(renderer), 0u);

            const std::array<float, 4> clearColor{0.08f, 0.10f, 0.14f, 1.0f};
            const auto makeCamera = [](FrameExtent extent) {
                const float aspect = float(extent.width) / float(extent.height);
                auto projection = glm::perspectiveRH_ZO(glm::radians(45.0f), aspect, 0.1f, 50.0f);
                projection[1][1] *= -1.0f;
                return CameraMatrices{
                    glm::lookAtRH(glm::vec3(2.8f, 2.2f, 3.6f), glm::vec3(0.0f, -0.1f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
                    projection};
            };

            const auto submitOffscreen = [&](FrameExtent extent, bool shadows, bool fxaa,
                                             std::vector<uint8_t>* outPixels = nullptr) {
                const auto uiExtent = renderer.beginUiFrame();
                EXPECT_TRUE(uiExtent);
                const auto output = renderer.prepareSceneTarget(extent, fxaa);
                ImGui::Begin("Viewport");
                ImGui::Image(static_cast<ImTextureID>(renderer.sceneImage(output)),
                             ImVec2(float(extent.width), float(extent.height)));
                ImGui::End();
                renderer.imgui().endFrame();
                auto* drawData = renderer.imgui().drawData();

                FrameInput input{extent, makeCamera(extent), draws};
                input.display = {ToneMappingMode::Reinhard, 0.0f};
                input.lighting.direction = glm::normalize(glm::vec3(-0.6f, -1.0f, -0.4f));
                input.lighting.color = {1.0f, 0.96f, 0.90f};
                input.lighting.intensity = 2.6f;
                input.lighting.ambient = 0.25f;
                if (shadows)
                {
                    ShadowSettings settings;
                    settings.enabled = true;
                    settings.depthBias = 0.003f;
                    input.shadow = makeShadowFrame(settings, input.lighting.direction);
                    input.shadowDraws = draws;
                }

                renderer.drawSceneTarget(output, input, clearColor,
                                         [&](void* cmd) { renderer.imgui().recordDrawData(drawData, cmd); });
                if (outPixels)
                {
                    Detail::RendererReviewAccess::withSceneOutput(
                        renderer, output, [&](const auto& device, const auto& image) {
                            *outPixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                        });
                }
            };

            // 2. 生命周期：连续帧、开关阴影、drawFrame 不新增样本、尺寸重建。
            submitOffscreen({320, 180}, false, false);
            Detail::RendererReviewAccess::waitForFrames(renderer);
            auto stats = renderer.lastViewportStats();
            EXPECT_TRUE(stats.hasCompletedSample);
            EXPECT_EQ(stats.sceneDrawCount, 3u);
            EXPECT_EQ(stats.shadowDrawCount, 0u);
            if (stats.gpuTimestampAvailable)
            {
                ASSERT_TRUE(stats.gpuTimeMs.has_value());
                EXPECT_GE(*stats.gpuTimeMs, 0.0);
            }
            EXPECT_EQ(Detail::RendererReviewAccess::completedViewportSampleCount(renderer), 1u);

            // 开启阴影并等待该样本完成。
            submitOffscreen({320, 180}, true, false);
            Detail::RendererReviewAccess::waitForFrames(renderer);
            stats = renderer.lastViewportStats();
            EXPECT_TRUE(stats.hasCompletedSample);
            EXPECT_EQ(stats.sceneDrawCount, 3u);
            EXPECT_EQ(stats.shadowDrawCount, 3u);
            EXPECT_EQ(Detail::RendererReviewAccess::completedViewportSampleCount(renderer), 2u);

            // 直接呈现路径 drawFrame 不应新增离屏视口样本。
            {
                const auto uiExtent = renderer.beginUiFrame();
                ASSERT_TRUE(uiExtent);
                renderer.imgui().endFrame();
                renderer.drawFrame(FrameInput{*uiExtent, makeCamera(*uiExtent), draws}, clearColor);
                Detail::RendererReviewAccess::waitForFrames(renderer);
                EXPECT_EQ(Detail::RendererReviewAccess::completedViewportSampleCount(renderer), 2u);
            }

            // 尺寸重建后提交仍正常采集样本。
            submitOffscreen({480, 270}, false, true);
            Detail::RendererReviewAccess::waitForFrames(renderer);
            stats = renderer.lastViewportStats();
            EXPECT_EQ(stats.sceneDrawCount, 3u);
            EXPECT_EQ(stats.shadowDrawCount, 0u);
            EXPECT_EQ(Detail::RendererReviewAccess::completedViewportSampleCount(renderer), 3u);

            // 3. 固定条件三组对照（640x360）：全关 / 仅开 Shadows / 仅开 FXAA。
            constexpr FrameExtent COMPARE_EXTENT{640, 360};
            constexpr int WARMUP_FRAMES = 4;
            constexpr int SAMPLE_FRAMES = 11;
            struct GroupSpec
            {
                const char* label;
                const char* ppmName;
                bool shadows;
                bool fxaa;
            };
            const std::array<GroupSpec, 3> groups{{
                {"AllOff", "stats-off.ppm", false, false},
                {"ShadowsOnly", "stats-shadows.ppm", true, false},
                {"FxaaOnly", "stats-fxaa.ppm", false, true},
            }};

            const auto reviewDir = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR).parent_path().parent_path() / "review";
            std::filesystem::create_directories(reviewDir);
            std::ostringstream report;
            report << "Viewport Stats Comparison (640x360, Debug, Validation=Required)\n";
            report << "Warmup=" << WARMUP_FRAMES << ", Samples=" << SAMPLE_FRAMES << "\n";

            for (const auto& group : groups)
            {
                for (int i = 0; i < WARMUP_FRAMES; ++i)
                    submitOffscreen(COMPARE_EXTENT, group.shadows, group.fxaa);
                Detail::RendererReviewAccess::waitForFrames(renderer);

                std::vector<double> gpuTimes;
                uint32_t recordedSceneDraws = 0;
                uint32_t recordedShadowDraws = 0;
                std::vector<uint8_t> finalPixels;
                for (int i = 0; i < SAMPLE_FRAMES; ++i)
                {
                    submitOffscreen(COMPARE_EXTENT, group.shadows, group.fxaa,
                                    (i + 1 == SAMPLE_FRAMES) ? &finalPixels : nullptr);
                    Detail::RendererReviewAccess::waitForFrames(renderer);
                    const auto current = renderer.lastViewportStats();
                    EXPECT_TRUE(current.hasCompletedSample);
                    EXPECT_EQ(current.sceneDrawCount, 3u);
                    EXPECT_EQ(current.shadowDrawCount, group.shadows ? 3u : 0u);
                    recordedSceneDraws = current.sceneDrawCount;
                    recordedShadowDraws = current.shadowDrawCount;
                    if (current.gpuTimeMs.has_value())
                        gpuTimes.push_back(*current.gpuTimeMs);
                }

                WindowCapture::save({int(COMPARE_EXTENT.width), int(COMPARE_EXTENT.height), finalPixels},
                                    reviewDir / group.ppmName);

                double medianMs = 0.0;
                if (!gpuTimes.empty())
                {
                    std::sort(gpuTimes.begin(), gpuTimes.end());
                    medianMs = gpuTimes[gpuTimes.size() / 2];
                }
                report << group.label << ": medianGpuMs=" << medianMs << ", sceneDraws=" << recordedSceneDraws
                       << ", shadowDraws=" << recordedShadowDraws << ", ppm=" << group.ppmName << "\n";
            }

            std::ofstream reportFile(reviewDir / "viewport-stats-comparison.txt");
            reportFile << report.str();
            std::cout << report.str() << std::endl;
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, AcesFilmicAndSkyboxWithBlendAndFallbackUnderValidation)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);

            auto& manager = Resource::ResourceManager::instance();
            const auto skyVert =
                manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, "shaders/skybox.vert.spv");
            const auto skyFrag =
                manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, "shaders/skybox.frag.spv");
            ASSERT_TRUE(skyVert && skyFrag);

            const Resource::ShaderResource emptyShader({}, {});
            EXPECT_THROW(renderer.prepareSkyboxResources(emptyShader, *skyFrag.get<Resource::ShaderResource>()),
                         Error::Exception);
            renderer.prepareSkyboxResources(*skyVert.get<Resource::ShaderResource>(),
                                            *skyFrag.get<Resource::ShaderResource>());
            EXPECT_THROW(renderer.prepareSkyboxResources(*skyVert.get<Resource::ShaderResource>(),
                                                         *skyFrag.get<Resource::ShaderResource>()),
                         Error::Exception);

            const auto encodeSrgb8 = [](float linear) {
                const float clamped = std::clamp(linear, 0.0f, 1.0f);
                const float encoded =
                    clamped <= 0.0031308f ? clamped * 12.92f : 1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f;
                return encoded * 255.0f;
            };
            const auto aces = [](float x) {
                return std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
            };
            const auto perspectiveCamera = [](glm::vec3 target, FrameExtent ext) {
                const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f), target, glm::vec3(0.0f, 1.0f, 0.0f));
                glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), float(ext.width) / ext.height, 0.1f, 50.0f);
                proj[1][1] *= -1.0f;
                return CameraMatrices{view, proj};
            };
            const auto renderLdr = [&](FrameExtent ext, const FrameInput& input, std::array<float, 4> clear) {
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(ext);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, input, clear);
                std::vector<uint8_t> pixels;
                Detail::RendererReviewAccess::withSceneOutput(
                    renderer, output, [&](const auto& device, const auto& image) {
                        pixels = TextureGpuReview::captureMip(device, image, 0, {ext.width, ext.height});
                    });
                return pixels;
            };

            const FrameExtent ext{64, 64};
            const std::array<float, 4> clearColor{0.18f, 0.34f, 0.52f, 1.0f};
            const CameraMatrices camNegZ = perspectiveCamera({0.0f, 0.0f, -1.0f}, ext);

            // 1. IBL 未就绪时启用 skyboxEnabled 不应崩溃或报错，应退回到 clearColor 背景。
            {
                FrameInput fallbackInput{ext, camNegZ, {}};
                fallbackInput.display.skyboxEnabled = true;
                const auto px = renderLdr(ext, fallbackInput, clearColor);
                const size_t center = (32u * ext.width + 32u) * 4u;
                EXPECT_NEAR(px[center + 0], clearColor[0] * 255.0f, 1.5f);
                EXPECT_NEAR(px[center + 1], clearColor[1] * 255.0f, 1.5f);
                EXPECT_NEAR(px[center + 2], clearColor[2] * 255.0f, 1.5f);

                const auto hdrFallback = captureHdr(renderer, fallbackInput);
                EXPECT_FLOAT_EQ(hdrFallback[32u * ext.width + 32u][3], 0.0f);
            }

            // 2. 构造有明显方向颜色差异的合成立方体贴图 (+X红, -X绿, +Y蓝, -Y黄, +Z青, -Z橙)。
            const auto makeSolidFace = [](std::vector<uint16_t>& dst, uint32_t pixelsPerFace,
                                          std::array<float, 4> rgba) {
                for (uint32_t i = 0; i < pixelsPerFace; ++i)
                {
                    dst.push_back(glm::packHalf1x16(rgba[0]));
                    dst.push_back(glm::packHalf1x16(rgba[1]));
                    dst.push_back(glm::packHalf1x16(rgba[2]));
                    dst.push_back(glm::packHalf1x16(rgba[3]));
                }
            };
            std::vector<uint16_t> prePixels;
            const std::array<std::array<float, 4>, 6> faceColors{{
                {1.2f, 0.06f, 0.06f, 1.0f},  // +X 红
                {0.06f, 1.2f, 0.06f, 1.0f},  // -X 绿
                {0.06f, 0.12f, 1.1f, 1.0f},  // +Y 蓝
                {1.0f, 1.0f, 0.06f, 1.0f},   // -Y 黄
                {0.06f, 1.0f, 1.0f, 1.0f},   // +Z 青
                {1.4f, 0.55f, 0.08f, 1.0f},  // -Z 橙
            }};
            for (const auto& color : faceColors)
                makeSolidFace(prePixels, 4u, color);
            std::vector<uint16_t> irrPixels;
            for (int f = 0; f < 6; ++f)
                makeSolidFace(irrPixels, 1u, {0.1f, 0.1f, 0.1f, 1.0f});
            const std::vector<uint16_t> lutPixels{glm::packHalf1x16(1.0f), glm::packHalf1x16(0.0f),
                                                  glm::packHalf1x16(0.0f), glm::packHalf1x16(1.0f)};

            const auto irrTex = renderer.createTexture(Resource::FloatTextureResource(
                {}, Resource::FloatTextureDimension::CubeMap, {Resource::FloatTextureMip{1, 1, std::move(irrPixels)}}));
            const auto preTex = renderer.createTexture(Resource::FloatTextureResource(
                {}, Resource::FloatTextureDimension::CubeMap, {Resource::FloatTextureMip{2, 2, std::move(prePixels)}}));
            const auto lutTex = renderer.createTexture(Resource::FloatTextureResource(
                {}, Resource::FloatTextureDimension::Texture2D, {Resource::FloatTextureMip{1, 1, lutPixels}}));
            renderer.prepareIblResources(irrTex, preTex, lutTex);

            // 3. 验证相机旋转时天空盒方向颜色随之变化。
            {
                FrameInput skyNegZ{ext, camNegZ, {}};
                skyNegZ.display.skyboxEnabled = true;
                const auto hdrNegZ = captureHdr(renderer, skyNegZ);
                const auto& cNegZ = hdrNegZ[32u * ext.width + 32u];
                EXPECT_NEAR(cNegZ[0], 1.4f, 0.05f);
                EXPECT_NEAR(cNegZ[1], 0.55f, 0.05f);
                EXPECT_NEAR(cNegZ[2], 0.08f, 0.05f);
                EXPECT_FLOAT_EQ(cNegZ[3], 1.0f);

                FrameInput skyPosX{ext, perspectiveCamera({1.0f, 0.0f, 0.0f}, ext), {}};
                skyPosX.display.skyboxEnabled = true;
                const auto hdrPosX = captureHdr(renderer, skyPosX);
                const auto& cPosX = hdrPosX[32u * ext.width + 32u];
                EXPECT_GT(cPosX[0], 1.0f);
                EXPECT_LT(cPosX[1], 0.15f);

                FrameInput skyNegX{ext, perspectiveCamera({-1.0f, 0.0f, 0.0f}, ext), {}};
                skyNegX.display.skyboxEnabled = true;
                const auto hdrNegX = captureHdr(renderer, skyNegX);
                const auto& cNegX = hdrNegX[32u * ext.width + 32u];
                EXPECT_GT(cNegX[1], 1.0f);
                EXPECT_LT(cNegX[0], 0.15f);
            }

            // 4. 验证近处 Opaque 不被天空盒覆盖，半透明 Blend 在天空盒之上混合。
            const auto plane = createLitPlane(renderer);
            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            MaterialDesc opaqueBlueDesc{white, {0.0f, 0.0f, 0.0f}};
            opaqueBlueDesc.shading = ShadingMode::Pbr;
            opaqueBlueDesc.emissiveTexture = white;
            opaqueBlueDesc.emissiveFactor = {0.04f, 0.06f, 0.85f};
            const auto opaqueBlueMat = renderer.createMaterial(opaqueBlueDesc);

            MaterialDesc blendCyanDesc{white, {0.0f, 0.0f, 0.0f}};
            blendCyanDesc.shading = ShadingMode::Pbr;
            blendCyanDesc.alphaMode = AlphaMode::Blend;
            blendCyanDesc.doubleSided = true;
            blendCyanDesc.baseAlpha = 0.5f;
            blendCyanDesc.emissiveTexture = white;
            blendCyanDesc.emissiveFactor = {0.0f, 0.2f, 1.0f};
            const auto blendBlueMat = renderer.createMaterial(blendCyanDesc);

            {
                const std::array draws{
                    DrawItem{plane, opaqueBlueMat,
                             glm::translate(glm::mat4(1.0f), {-0.6f, 0.0f, -2.5f}) *
                                 glm::scale(glm::mat4(1.0f), {0.45f, 0.45f, 1.0f})},
                    DrawItem{plane, blendBlueMat,
                             glm::translate(glm::mat4(1.0f), {0.6f, 0.0f, -2.5f}) *
                                 glm::scale(glm::mat4(1.0f), {0.45f, 0.45f, 1.0f})},
                };
                FrameInput sceneInput{ext, camNegZ, draws, Lighting{{0.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 0.0f, 0.0f}};
                sceneInput.display.skyboxEnabled = true;
                const auto hdr = captureHdr(renderer, sceneInput);
                const auto& leftOpaque = hdr[32u * ext.width + 18u];
                const auto& centerSky = hdr[32u * ext.width + 32u];
                const auto& rightBlend = hdr[32u * ext.width + 46u];
                // 左侧近距不透明蓝块遮挡橙色天空盒
                EXPECT_LT(leftOpaque[0], 0.15f);
                EXPECT_GT(leftOpaque[2], 0.7f);
                // 中间暴露天空盒 (-Z 橙色)
                EXPECT_NEAR(centerSky[0], 1.4f, 0.05f);
                EXPECT_NEAR(centerSky[1], 0.55f, 0.05f);
                // 右侧半透明蓝块在天空盒上方混合：保留天空盒约一半橙色并叠加蓝色
                EXPECT_GT(rightBlend[0], 0.45f);
                EXPECT_LT(rightBlend[0], 1.1f);
                EXPECT_GT(rightBlend[2], 0.45f);
            }

            // 5. 验证 ACES Filmic 色调映射曲线数值、高光区分能力及曝光响应。
            {
                MaterialDesc leftHiDesc{white, {0.06f, 0.03f, 0.01f}};
                leftHiDesc.shading = ShadingMode::Lambert;
                const auto leftMat = renderer.createMaterial(leftHiDesc);

                MaterialDesc rightHiDesc{white, {0.5f, 0.35f, 0.15f}};
                rightHiDesc.shading = ShadingMode::Lambert;
                const auto rightMat = renderer.createMaterial(rightHiDesc);

                const std::array draws{
                    DrawItem{plane, leftMat,
                             glm::translate(glm::mat4(1.0f), {-0.6f, 0.0f, -2.5f}) *
                                 glm::scale(glm::mat4(1.0f), {0.45f, 0.45f, 1.0f})},
                    DrawItem{plane, rightMat,
                             glm::translate(glm::mat4(1.0f), {0.6f, 0.0f, -2.5f}) *
                                 glm::scale(glm::mat4(1.0f), {0.45f, 0.45f, 1.0f})},
                };
                const Lighting acesLight{{0.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 10.0f, 0.0f};
                FrameInput acesInput{ext, camNegZ, draws, acesLight};
                acesInput.display = {ToneMappingMode::AcesFilmic, 0.0f, false, false};
                const auto aces0 = renderLdr(ext, acesInput, {0, 0, 0, 1});
                const size_t lOff = (32u * ext.width + 18u) * 4u;
                const size_t rOff = (32u * ext.width + 46u) * 4u;
                EXPECT_NEAR(aces0[lOff + 0], encodeSrgb8(aces(0.6f)), 2.5f);
                EXPECT_NEAR(aces0[lOff + 1], encodeSrgb8(aces(0.3f)), 2.5f);
                EXPECT_NEAR(aces0[lOff + 2], encodeSrgb8(aces(0.1f)), 2.5f);
                EXPECT_NEAR(aces0[rOff + 0], encodeSrgb8(aces(5.0f)), 2.5f);
                EXPECT_GT(aces0[rOff + 0], aces0[lOff + 0] + 30);

                acesInput.display.exposureEv = 1.0f;
                const auto acesPlus = renderLdr(ext, acesInput, {0, 0, 0, 1});
                EXPECT_NEAR(acesPlus[lOff + 0], encodeSrgb8(aces(1.2f)), 2.5f);

                acesInput.display.exposureEv = -1.0f;
                const auto acesMinus = renderLdr(ext, acesInput, {0, 0, 0, 1});
                EXPECT_NEAR(acesMinus[lOff + 0], encodeSrgb8(aces(0.3f)), 2.5f);
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, HdrBloomHaloThresholdsToggleAndTinyResizeUnderValidation)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);

            auto& manager = Resource::ResourceManager::instance();
            const auto bloomPre = manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                         "shaders/bloom_prefilter.frag.spv");
            const auto bloomDown = manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                          "shaders/bloom_downsample.frag.spv");
            const auto bloomUp = manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                        "shaders/bloom_upsample.frag.spv");
            const auto fxaaFrag =
                manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, "shaders/fxaa.frag.spv");
            ASSERT_TRUE(bloomPre && bloomDown && bloomUp && fxaaFrag);

            renderer.prepareFxaaResources(*fxaaFrag.get<Resource::ShaderResource>());
            const Resource::ShaderResource emptyShader({}, {});
            EXPECT_THROW(renderer.prepareBloomResources(emptyShader, *bloomDown.get<Resource::ShaderResource>(),
                                                        *bloomUp.get<Resource::ShaderResource>()),
                         Error::Exception);
            renderer.prepareBloomResources(*bloomPre.get<Resource::ShaderResource>(),
                                           *bloomDown.get<Resource::ShaderResource>(),
                                           *bloomUp.get<Resource::ShaderResource>());
            EXPECT_THROW(renderer.prepareBloomResources(*bloomPre.get<Resource::ShaderResource>(),
                                                        *bloomDown.get<Resource::ShaderResource>(),
                                                        *bloomUp.get<Resource::ShaderResource>()),
                         Error::Exception);

            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            const auto plane = createLitPlane(renderer);
            MaterialDesc hotDesc{white, {1.0f, 0.35f, 0.05f}};
            hotDesc.shading = ShadingMode::Lambert;
            const auto hotMat = renderer.createMaterial(hotDesc);
            const std::array hotDraws{
                DrawItem{plane, hotMat, glm::scale(glm::mat4(1.0f), {0.18f, 0.18f, 1.0f})},
            };
            const Lighting hotLight{{0.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 8.0f, 0.0f};

            const auto orthoCam = [](FrameExtent ext) {
                const float aspect = float(ext.width) / ext.height;
                glm::mat4 proj = glm::orthoRH_ZO(-aspect, aspect, -1.0f, 1.0f, 0.1f, 10.0f);
                proj[1][1] *= -1.0f;
                return CameraMatrices{glm::lookAtRH(glm::vec3(0, 0, 3), glm::vec3(0), glm::vec3(0, 1, 0)), proj};
            };
            const auto renderLdr = [&](FrameExtent ext, const DisplaySettings& display, bool fxaa = false) {
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(ext, fxaa);
                renderer.imgui().endFrame();
                FrameInput input{ext, orthoCam(ext), hotDraws, hotLight};
                input.display = display;
                renderer.drawSceneTarget(output, input, {0.0f, 0.0f, 0.0f, 1.0f});
                std::vector<uint8_t> pixels;
                Detail::RendererReviewAccess::withSceneOutput(
                    renderer, output, [&](const auto& device, const auto& image) {
                        pixels = TextureGpuReview::captureMip(device, image, 0, {ext.width, ext.height});
                    });
                return pixels;
            };

            const FrameExtent ext{128, 128};
            const auto pixelR = [&](const std::vector<uint8_t>& px, uint32_t x, uint32_t y) {
                return px[(size_t(y) * ext.width + x) * 4u + 0u];
            };
            const auto pixelG = [&](const std::vector<uint8_t>& px, uint32_t x, uint32_t y) {
                return px[(size_t(y) * ext.width + x) * 4u + 1u];
            };

            // 1. 关闭 Bloom 时，亮核四周黑背景应完全为 0，不受 bloomIntensity 影响。
            const auto bloomOffA =
                renderLdr(ext, {ToneMappingMode::AcesFilmic, 0.0f, false, false, 1.0f, 0.0f});
            const auto bloomOffB =
                renderLdr(ext, {ToneMappingMode::AcesFilmic, 0.0f, false, false, 1.0f, 2.0f});
            EXPECT_EQ(bloomOffA, bloomOffB);
            EXPECT_EQ(pixelR(bloomOffA, 64, 38), 0u);
            EXPECT_EQ(pixelR(bloomOffA, 38, 64), 0u);

            // 2. 开启 Bloom 且阈值 <= 高亮值时，四周黑背景产生近似对称并随距离衰减的光晕。
            const auto bloomOn =
                renderLdr(ext, {ToneMappingMode::AcesFilmic, 0.0f, false, true, 1.0f, 1.0f});
            const uint8_t nearTopR = pixelR(bloomOn, 64, 42);
            const uint8_t nearBottomR = pixelR(bloomOn, 64, 86);
            const uint8_t nearLeftR = pixelR(bloomOn, 42, 64);
            const uint8_t nearRightR = pixelR(bloomOn, 86, 64);
            const uint8_t farTopR = pixelR(bloomOn, 64, 24);
            EXPECT_GT(nearTopR, 25u);
            EXPECT_GT(nearTopR, pixelG(bloomOn, 64, 42));
            EXPECT_NEAR(float(nearTopR), float(nearBottomR), 6.0f);
            EXPECT_NEAR(float(nearLeftR), float(nearRightR), 6.0f);
            EXPECT_GT(nearTopR, farTopR + 8u);
            EXPECT_GT(farTopR, 0u);

            // 3. 阈值升高超过高亮辐射度时应抑制光晕；强度放大时同位置光晕单调递增。
            const auto highThreshold =
                renderLdr(ext, {ToneMappingMode::AcesFilmic, 0.0f, false, true, 20.0f, 1.0f});
            EXPECT_EQ(pixelR(highThreshold, 64, 42), 0u);

            const auto lowIntensity =
                renderLdr(ext, {ToneMappingMode::AcesFilmic, 0.0f, false, true, 1.0f, 0.4f});
            const auto highIntensity =
                renderLdr(ext, {ToneMappingMode::AcesFilmic, 0.0f, false, true, 1.0f, 2.5f});
            EXPECT_GT(pixelR(highIntensity, 64, 42), pixelR(lowIntensity, 64, 42));

            // 4. FXAA 联用与开关切换 + 极小尺寸缩放 ({4,4}, {2,2}) 在同步验证下应无布局/屏障错误。
            for (const auto& [targetExt, enableBloom, fxaa] :
                 {std::tuple{FrameExtent{128, 128}, true, true}, std::tuple{FrameExtent{128, 128}, false, false},
                  std::tuple{FrameExtent{128, 128}, true, false}, std::tuple{FrameExtent{4, 4}, true, false},
                  std::tuple{FrameExtent{2, 2}, true, true}, std::tuple{FrameExtent{64, 48}, true, false}})
            {
                const auto px = renderLdr(
                    targetExt, {ToneMappingMode::AcesFilmic, 0.0f, false, enableBloom, 1.0f, 0.8f}, fxaa);
                EXPECT_EQ(px.size(), size_t(targetExt.width) * targetExt.height * 4u);
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, DebugLinesDepthOcclusionAndDynamicToggleUnderValidation)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);

            auto& manager = Resource::ResourceManager::instance();
            const auto lineVert =
                manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, "shaders/debug_line.vert.spv");
            const auto lineFrag =
                manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, "shaders/debug_line.frag.spv");
            ASSERT_TRUE(lineVert && lineFrag);

            const Resource::ShaderResource emptyShader({}, {});
            EXPECT_THROW(renderer.prepareDebugLineResources(emptyShader, *lineFrag.get<Resource::ShaderResource>()),
                         Error::Exception);
            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            const auto plane = createLitPlane(renderer);
            MaterialDesc opaqueRedDesc{white, {0.0f, 0.0f, 0.0f}};
            opaqueRedDesc.shading = ShadingMode::Pbr;
            opaqueRedDesc.emissiveTexture = white;
            opaqueRedDesc.emissiveFactor = {0.8f, 0.05f, 0.05f};
            const auto redMat = renderer.createMaterial(opaqueRedDesc);

            const FrameExtent ext{64, 64};
            glm::mat4 proj = glm::orthoRH_ZO(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 10.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{glm::lookAtRH(glm::vec3(0, 0, 0), glm::vec3(0, 0, -1), glm::vec3(0, 1, 0)), proj};
            const std::array draws{
                DrawItem{plane, redMat,
                         glm::translate(glm::mat4(1.0f), {-1.0f, 0.0f, -2.0f}) *
                             glm::scale(glm::mat4(1.0f), {2.0f, 2.0f, 1.0f})},
            };
            // 未准备 DebugLine 资源时提交非空 debugLines 应抛出 RENDER。
            const std::array singleLine{DebugLine{{-1.8f, 0.0f, -1.0f}, {1.8f, 0.0f, -1.0f}, {0.1f, 0.9f, 0.1f}, 1.0f}};
            FrameInput unreadyInput{ext, cam, draws};
            unreadyInput.debugLines = singleLine;
            EXPECT_THROW((void)captureHdr(renderer, unreadyInput), Error::Exception);

            renderer.prepareDebugLineResources(*lineVert.get<Resource::ShaderResource>(),
                                               *lineFrag.get<Resource::ShaderResource>());
            EXPECT_THROW(renderer.prepareDebugLineResources(*lineVert.get<Resource::ShaderResource>(),
                                                            *lineFrag.get<Resource::ShaderResource>()),
                         Error::Exception);

            // 前景绿线 (z=-1) 在红色方块 (z=-2) 前面绘制；后景蓝线 (z=-3) 左侧被红块遮挡，右侧无遮挡可见。
            constexpr float yTop = 2.0f - 24.5f / 16.0f;
            constexpr float yBot = 2.0f - 40.5f / 16.0f;
            const std::array depthLines{
                DebugLine{{-1.8f, yTop, -1.0f}, {1.8f, yTop, -1.0f}, {0.1f, 0.9f, 0.1f}, 1.0f},
                DebugLine{{-1.8f, yBot, -3.0f}, {1.8f, yBot, -3.0f}, {0.1f, 0.2f, 0.95f}, 1.0f},
            };
            FrameInput lineInput{ext, cam, draws};
            lineInput.debugLines = depthLines;
            const auto hdr = captureHdr(renderer, lineInput);
            const auto samplePixel = [&](uint32_t px, uint32_t py) {
                return hdr[size_t(py) * ext.width + px];
            };
            // 第 24 行（yTop）绿线在红块前面 (x=16 左侧和 x=48 右侧均显绿)
            EXPECT_GT(samplePixel(16u, 24u)[1], 0.7f);
            EXPECT_GT(samplePixel(48u, 24u)[1], 0.7f);
            // 第 40 行（yBot）蓝线左侧被 z=-2 红块遮挡（保持红），右侧穿过背景（显蓝）
            const auto occludedPx = samplePixel(16u, 40u);
            EXPECT_GT(occludedPx[0], 0.6f);
            EXPECT_LT(occludedPx[2], 0.15f);
            EXPECT_GT(samplePixel(48u, 40u)[2], 0.7f);

            // 在 drawSceneTarget 中空线段 <-> 多线段切换与视口尺寸变化及截图回读保持零 Validation 错误。
            for (const auto& [targetExt, lines] :
                 {std::pair{FrameExtent{64, 64}, std::span<const DebugLine>{depthLines}},
                  std::pair{FrameExtent{64, 64}, std::span<const DebugLine>{}},
                  std::pair{FrameExtent{4, 4}, std::span<const DebugLine>{depthLines}},
                  std::pair{FrameExtent{96, 64}, std::span<const DebugLine>{depthLines}}})
            {
                window->pollEvents();
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(targetExt);
                renderer.imgui().endFrame();
                FrameInput targetInput{targetExt, cam, draws};
                targetInput.debugLines = lines;
                renderer.drawSceneTarget(output, targetInput, {0, 0, 0, 1});
            }
            const auto captured = renderer.captureLastSceneViewport();
            ASSERT_TRUE(captured);
            EXPECT_EQ(captured->extent, (FrameExtent{96u, 64u}));
            EXPECT_EQ(captured->rgba8.size(), 96u * 64u * 4u);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, SelectionOutlineRendersCrispSilhouetteAndPreservesInterior)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);

            auto& manager = Resource::ResourceManager::instance();
            const auto maskFrag =
                manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, "shaders/outline_mask.frag.spv");
            const auto compFrag = manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                         "shaders/outline_composite.frag.spv");
            ASSERT_TRUE(maskFrag && compFrag);

            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            const auto plane = createLitPlane(renderer);
            MaterialDesc blueDesc{white, {0.0f, 0.0f, 0.0f}};
            blueDesc.shading = ShadingMode::Pbr;
            blueDesc.emissiveTexture = white;
            blueDesc.emissiveFactor = {0.05f, 0.20f, 0.85f};
            const auto blueMat = renderer.createMaterial(blueDesc);

            const FrameExtent ext{64, 64};
            glm::mat4 proj = glm::orthoRH_ZO(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 10.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{glm::lookAtRH(glm::vec3(0, 0, 0), glm::vec3(0, 0, -1), glm::vec3(0, 1, 0)), proj};
            // 两个平面分居左右，覆盖像素列 [8, 24) 与 [40, 56)。
            const std::array draws{
                DrawItem{plane, blueMat, glm::translate(glm::mat4(1.0f), {-1.0f, 0.0f, -2.0f})},
                DrawItem{plane, blueMat, glm::translate(glm::mat4(1.0f), {1.0f, 0.0f, -2.0f})},
            };

            // 未准备 Outline 资源前提交非空 outlineDraws 应抛出 RENDER。
            window->pollEvents();
            ASSERT_TRUE(renderer.beginUiFrame());
            const auto unreadyOut = renderer.prepareSceneTarget(ext);
            renderer.imgui().endFrame();
            FrameInput unreadyInput{ext, cam, draws};
            unreadyInput.outlineDraws = draws;
            EXPECT_THROW(renderer.drawSceneTarget(unreadyOut, unreadyInput, {0, 0, 0, 1}), Error::Exception);

            renderer.prepareOutlineResources(*maskFrag.get<Resource::ShaderResource>(),
                                             *compFrag.get<Resource::ShaderResource>());
            EXPECT_THROW(renderer.prepareOutlineResources(*maskFrag.get<Resource::ShaderResource>(),
                                                          *compFrag.get<Resource::ShaderResource>()),
                         Error::Exception);

            // 提交选中轮廓（亮橙黄色），验证轮廓外缘呈描边色、内部保持原网格蓝色、远离处保持黑色背景。
            window->pollEvents();
            ASSERT_TRUE(renderer.beginUiFrame());
            const auto out = renderer.prepareSceneTarget(ext);
            renderer.imgui().endFrame();
            FrameInput outlineInput{ext, cam, draws};
            outlineInput.outlineDraws = draws;
            outlineInput.outlineColor = {1.0f, 0.75f, 0.20f, 1.0f};
            renderer.drawSceneTarget(out, outlineInput, {0, 0, 0, 1});

            const auto captured = renderer.captureLastSceneViewport();
            ASSERT_TRUE(captured && captured->extent == ext);
            const auto px = [&](uint32_t x, uint32_t y) {
                const size_t offset = (size_t(y) * ext.width + x) * 4u;
                return std::array<uint8_t, 4>{captured->rgba8[offset], captured->rgba8[offset + 1u],
                                              captured->rgba8[offset + 2u], captured->rgba8[offset + 3u]};
            };
            for (const uint32_t centerX : {16u, 48u})
            {
                // 两个网格的内部和左外缘分别保持蓝色并显示橙黄色描边。
                const auto center = px(centerX, 32u);
                EXPECT_GT(center[2], 140u);
                EXPECT_LT(center[0], 120u);
                const auto border = px(centerX - 9u, 32u);
                EXPECT_GT(border[0], 220u);
                EXPECT_GT(border[1], 160u);
                EXPECT_LT(border[2], 90u);
            }
            // 两个分离轮廓之间保留背景。
            const auto bg = px(32u, 32u);
            EXPECT_LT(bg[0], 10u);
            EXPECT_LT(bg[1], 10u);
            EXPECT_LT(bg[2], 10u);

            // 验证清空 outlineDraws 与视口尺寸变更时无 Validation/Sync 错误。
            for (const auto& [targetExt, useOutline] :
                 {std::pair{FrameExtent{64, 64}, false}, std::pair{FrameExtent{80, 64}, true}})
            {
                window->pollEvents();
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto nextOut = renderer.prepareSceneTarget(targetExt);
                renderer.imgui().endFrame();
                FrameInput nextInput{targetExt, cam, draws};
                if (useOutline)
                    nextInput.outlineDraws = draws;
                renderer.drawSceneTarget(nextOut, nextInput, {0, 0, 0, 1});
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, DebugLabelsAndNamesWorkWithAndWithoutValidationAcrossAllPasses)
    {
        auto window = createWindow();
        SceneAssets assets;
        auto& manager = Resource::ResourceManager::instance();
        const auto shader = [&](std::string_view path) {
            return manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, path);
        };
        const auto ao = shader("shaders/ssao.frag.spv");
        const auto aoBlur = shader("shaders/ssao_blur.frag.spv");
        const auto shadowVert = shader("shaders/shadow.vert.spv");
        const auto bloomPre = shader("shaders/bloom_prefilter.frag.spv");
        const auto bloomDown = shader("shaders/bloom_downsample.frag.spv");
        const auto bloomUp = shader("shaders/bloom_upsample.frag.spv");
        const auto fxaa = shader("shaders/fxaa.frag.spv");
        const auto skyVert = shader("shaders/skybox.vert.spv");
        const auto skyFrag = shader("shaders/skybox.frag.spv");
        const auto maskFrag = shader("shaders/outline_mask.frag.spv");
        const auto compFrag = shader("shaders/outline_composite.frag.spv");
        const auto envConvert = shader("shaders/ibl_equirect_to_cube.frag.spv");
        const auto envIrradiance = shader("shaders/ibl_irradiance.frag.spv");
        const auto envPrefilter = shader("shaders/ibl_prefilter.frag.spv");
        ASSERT_TRUE(ao && aoBlur && shadowVert && bloomPre && bloomDown && bloomUp && fxaa);
        ASSERT_TRUE(skyVert && skyFrag && maskFrag && compFrag && envConvert && envIrradiance && envPrefilter);

        for (const auto mode : {RendererValidationMode::Required, RendererValidationMode::Disabled})
        {
            Renderer renderer(*window, mode);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareShadowResources(*shadowVert.get<Resource::ShaderResource>());
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            renderer.prepareSsaoResources(*ao.get<Resource::ShaderResource>(), *aoBlur.get<Resource::ShaderResource>());
            renderer.prepareBloomResources(*bloomPre.get<Resource::ShaderResource>(),
                                           *bloomDown.get<Resource::ShaderResource>(),
                                           *bloomUp.get<Resource::ShaderResource>());
            renderer.prepareFxaaResources(*fxaa.get<Resource::ShaderResource>());
            renderer.prepareSkyboxResources(*skyVert.get<Resource::ShaderResource>(),
                                            *skyFrag.get<Resource::ShaderResource>());
            renderer.prepareOutlineResources(*maskFrag.get<Resource::ShaderResource>(),
                                             *compFrag.get<Resource::ShaderResource>());
            renderer.prepareEnvironmentPrecomputeResources(*envConvert.get<Resource::ShaderResource>(),
                                                            *envIrradiance.get<Resource::ShaderResource>(),
                                                            *envPrefilter.get<Resource::ShaderResource>());

            auto iblGroup = renderer.createResources();
            const std::array<uint16_t, 4> envPixel{glm::packHalf1x16(0.4f), glm::packHalf1x16(0.5f),
                                                   glm::packHalf1x16(0.6f), glm::packHalf1x16(1.0f)};
            const auto equirect = renderer.createTexture(
                iblGroup,
                Resource::FloatTextureResource(
                    {}, Resource::FloatTextureDimension::Texture2D,
                    {{4,
                      2,
                      {envPixel[0], envPixel[1], envPixel[2], envPixel[3], envPixel[0], envPixel[1], envPixel[2],
                       envPixel[3], envPixel[0], envPixel[1], envPixel[2], envPixel[3], envPixel[0], envPixel[1],
                       envPixel[2], envPixel[3], envPixel[0], envPixel[1], envPixel[2], envPixel[3], envPixel[0],
                       envPixel[1], envPixel[2], envPixel[3], envPixel[0], envPixel[1], envPixel[2], envPixel[3],
                       envPixel[0], envPixel[1], envPixel[2], envPixel[3]}}}));
            const auto iblEnv = renderer.buildIblFromEquirectangular(iblGroup, equirect);
            const auto brdfLut = renderer.createTexture(
                iblGroup, Resource::FloatTextureResource({}, Resource::FloatTextureDimension::Texture2D,
                                                         {{1, 1, {0, 0, 0, 0x3c00}}}));
            renderer.prepareIblResources(iblEnv.irradiance, iblEnv.prefiltered, brdfLut);

            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            const auto plane = createLitPlane(renderer);
            MaterialDesc matDesc{white, {0.8f, 0.7f, 0.6f}};
            matDesc.shading = ShadingMode::Pbr;
            const auto material = renderer.createMaterial(matDesc);
            const std::array draws{DrawItem{plane, material, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.0f})}};

            const FrameExtent ext{64, 64};
            glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 20.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{glm::lookAtRH(glm::vec3(0, 1, 2), glm::vec3(0, 0, -2), glm::vec3(0, 1, 0)), proj};
            FrameInput input{ext, cam, draws};
            input.shadowDraws = draws;
            ShadowFrame dirShadow{};
            dirShadow.resolution = 512u;
            input.shadow = dirShadow;
            input.spotShadowResolution = 256u;
            input.iblEnabled = true;
            input.display.skyboxEnabled = true;
            input.display.ssaoEnabled = true;
            input.display.bloomEnabled = true;
            input.outlineDraws = draws;
            LocalLight spot;
            spot.type = LocalLightType::Spot;
            spot.position = {0.0f, 2.5f, 0.0f};
            spot.direction = glm::normalize(glm::vec3(0.0f, -1.0f, -0.8f));
            spot.intensity = 4.0f;
            spot.range = 12.0f;
            spot.castShadow = true;
            input.lighting.localLights = {spot};

            for (int frameIndex = 0; frameIndex < 2; ++frameIndex)
            {
                window->pollEvents();
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(ext, true);
                const auto viewportTex = renderer.sceneImage(output);
                EXPECT_NE(viewportTex, 0u);
                ImGui::Begin("DebugLabelCheck");
                ImGui::TextUnformatted("Active");
                ImGui::End();
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, input, {0.05f, 0.06f, 0.08f, 1.0f}, [&](void* cmd) {
                    renderer.imgui().recordDrawData(renderer.imgui().drawData(), cmd);
                });
            }
            const auto captured = renderer.captureLastSceneViewport();
            ASSERT_TRUE(captured);
            EXPECT_EQ(captured->extent, ext);
            EXPECT_EQ(captured->rgba8.size(), ext.width * ext.height * 4u);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, PassTimingsTrackActivePassesAndClearSkippedOnes)
    {
        auto window = createWindow();
        SceneAssets assets;
        const auto shader = [](const char* path) {
            return Resource::ResourceManager::instance().hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                                        path);
        };
        const auto ao = shader("shaders/ssao.frag.spv");
        const auto aoBlur = shader("shaders/ssao_blur.frag.spv");
        const auto shadowVert = shader("shaders/shadow.vert.spv");
        const auto bloomPre = shader("shaders/bloom_prefilter.frag.spv");
        const auto bloomDown = shader("shaders/bloom_downsample.frag.spv");
        const auto bloomUp = shader("shaders/bloom_upsample.frag.spv");
        const auto fxaa = shader("shaders/fxaa.frag.spv");
        const auto maskFrag = shader("shaders/outline_mask.frag.spv");
        const auto compFrag = shader("shaders/outline_composite.frag.spv");
        ASSERT_TRUE(ao && aoBlur && shadowVert && bloomPre && bloomDown && bloomUp && fxaa && maskFrag && compFrag);

        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareShadowResources(*shadowVert.get<Resource::ShaderResource>());
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            renderer.prepareSsaoResources(*ao.get<Resource::ShaderResource>(), *aoBlur.get<Resource::ShaderResource>());
            renderer.prepareBloomResources(*bloomPre.get<Resource::ShaderResource>(),
                                           *bloomDown.get<Resource::ShaderResource>(),
                                           *bloomUp.get<Resource::ShaderResource>());
            renderer.prepareFxaaResources(*fxaa.get<Resource::ShaderResource>());
            renderer.prepareOutlineResources(*maskFrag.get<Resource::ShaderResource>(),
                                             *compFrag.get<Resource::ShaderResource>());

            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            const auto plane = createLitPlane(renderer);
            MaterialDesc matDesc{white, {0.8f, 0.7f, 0.6f}};
            matDesc.shading = ShadingMode::Lambert;
            const auto material = renderer.createMaterial(matDesc);
            const std::array draws{DrawItem{plane, material, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.0f})}};

            const FrameExtent ext{128, 128};
            glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 20.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{glm::lookAtRH(glm::vec3(0, 1, 2), glm::vec3(0, 0, -2), glm::vec3(0, 1, 0)), proj};

            struct PassToggleConfig
            {
                bool dirShadow = false;
                bool spotShadow = false;
                bool outline = false;
                bool ssao = false;
                bool bloom = false;
                bool fxaa = false;
            };

            const auto expectTiming = [](const std::optional<double>& timing, bool shouldHaveValue) {
                if (shouldHaveValue)
                {
                    ASSERT_TRUE(timing.has_value());
                    EXPECT_TRUE(std::isfinite(*timing));
                    EXPECT_GE(*timing, 0.0);
                }
                else
                {
                    EXPECT_FALSE(timing.has_value());
                }
            };

            const auto submitAndVerify = [&](const PassToggleConfig& cfg) {
                window->pollEvents();
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(ext, cfg.fxaa);
                ImGui::Begin("PassTimingCheck");
                ImGui::Image(static_cast<ImTextureID>(renderer.sceneImage(output)),
                             ImVec2(float(ext.width), float(ext.height)));
                ImGui::End();
                renderer.imgui().endFrame();

                FrameInput input{ext, cam, draws};
                input.display.ssaoEnabled = cfg.ssao;
                input.display.bloomEnabled = cfg.bloom;
                if (cfg.dirShadow)
                {
                    ShadowSettings settings;
                    settings.enabled = true;
                    input.shadow = makeShadowFrame(settings, input.lighting.direction);
                }
                if (cfg.spotShadow)
                {
                    input.spotShadowResolution = 256u;
                    LocalLight spot;
                    spot.type = LocalLightType::Spot;
                    spot.position = {0.0f, 2.5f, 0.0f};
                    spot.direction = glm::normalize(glm::vec3(0.0f, -1.0f, -0.8f));
                    spot.intensity = 4.0f;
                    spot.range = 12.0f;
                    spot.castShadow = true;
                    input.lighting.localLights = {spot};
                }
                if (cfg.dirShadow || cfg.spotShadow)
                    input.shadowDraws = draws;
                if (cfg.outline)
                    input.outlineDraws = draws;

                renderer.drawSceneTarget(output, input, {0.05f, 0.06f, 0.08f, 1.0f}, [&](void* cmd) {
                    renderer.imgui().recordDrawData(renderer.imgui().drawData(), cmd);
                });
                Detail::RendererReviewAccess::waitForFrames(renderer);

                const auto stats = renderer.lastViewportStats();
                EXPECT_TRUE(stats.hasCompletedSample);
                EXPECT_EQ(stats.sceneDrawCount, 1u);
                if (!stats.gpuTimestampAvailable)
                {
                    EXPECT_FALSE(stats.gpuTimeMs.has_value());
                    expectTiming(stats.passTimings.directionalShadowMs, false);
                    expectTiming(stats.passTimings.spotShadowMs, false);
                    expectTiming(stats.passTimings.sceneMainMs, false);
                    expectTiming(stats.passTimings.outlineMs, false);
                    expectTiming(stats.passTimings.ssaoMs, false);
                    expectTiming(stats.passTimings.bloomMs, false);
                    expectTiming(stats.passTimings.displayMs, false);
                    expectTiming(stats.passTimings.fxaaMs, false);
                    return;
                }

                expectTiming(stats.gpuTimeMs, true);
                expectTiming(stats.passTimings.sceneMainMs, true);
                expectTiming(stats.passTimings.displayMs, true);
                expectTiming(stats.passTimings.directionalShadowMs, cfg.dirShadow);
                expectTiming(stats.passTimings.spotShadowMs, cfg.spotShadow);
                expectTiming(stats.passTimings.outlineMs, cfg.outline);
                expectTiming(stats.passTimings.ssaoMs, cfg.ssao);
                expectTiming(stats.passTimings.bloomMs, cfg.bloom);
                expectTiming(stats.passTimings.fxaaMs, cfg.fxaa);
            };

            // 1. 基础渲染：仅 SceneMain 与 Display 激活，其余 6 个可选 Pass 严格为 std::nullopt。
            submitAndVerify({});
            // 2. 逐一开启各个可选 Pass，确认各自独立激活且互不污染。
            submitAndVerify({.dirShadow = true});
            submitAndVerify({.spotShadow = true});
            submitAndVerify({.outline = true});
            submitAndVerify({.ssao = true});
            submitAndVerify({.bloom = true});
            submitAndVerify({.fxaa = true});
            // 3. 全量开启全部 8 个 Pass。
            submitAndVerify({.dirShadow = true,
                             .spotShadow = true,
                             .outline = true,
                             .ssao = true,
                             .bloom = true,
                             .fxaa = true});
            // 4. 全部关闭后，可选 Pass 恢复 std::nullopt（验证多帧交替无残留）。
            submitAndVerify({});
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, GpuMemoryStatsTrackResourcesTargetsAndBudget)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            const auto expectSumExact = [](const GpuMemoryStats& s) {
                EXPECT_EQ(s.totalAllocatedBytes,
                          s.meshBytes + s.textureBytes + s.renderTargetBytes + s.uniformAndMiscBytes);
            };

            const auto initial = renderer.memoryStats();
            EXPECT_EQ(initial.meshCount, 0u);
            EXPECT_EQ(initial.textureCount, 0u);
            EXPECT_EQ(initial.meshBytes, 0u);
            EXPECT_EQ(initial.textureBytes, 0u);
            EXPECT_GT(initial.renderTargetBytes, 0u);    // 交换链帧槽深度附件已创建。
            EXPECT_GT(initial.uniformAndMiscBytes, 0u);  // FrameData UBO 已创建。
            expectSumExact(initial);
            EXPECT_EQ(initial.deviceUsageBytes.has_value(), initial.deviceBudgetBytes.has_value());
            if (initial.deviceUsageBytes.has_value())
            {
                EXPECT_GT(*initial.deviceBudgetBytes, 0u);
                EXPECT_GE(*initial.deviceUsageBytes, 0u);
            }

            // 1. 准备管线与独立资源组：验证 Mesh/Texture 创建与释放的精确计数和字节变化。
            const auto shader = [](const char* path) {
                return Resource::ResourceManager::instance().hold<Resource::ShaderResource>(
                    Resource::ResourceType::SHADER, path);
            };
            const auto shadowVert = shader("shaders/shadow.vert.spv");
            const auto fxaaFrag = shader("shaders/fxaa.frag.spv");
            const auto bloomPrefilter = shader("shaders/bloom_prefilter.frag.spv");
            const auto bloomDown = shader("shaders/bloom_downsample.frag.spv");
            const auto bloomUp = shader("shaders/bloom_upsample.frag.spv");
            const auto ssaoFrag = shader("shaders/ssao.frag.spv");
            const auto ssaoBlurFrag = shader("shaders/ssao_blur.frag.spv");
            ASSERT_TRUE(shadowVert && fxaaFrag && bloomPrefilter && bloomDown && bloomUp && ssaoFrag && ssaoBlurFrag);

            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            renderer.prepareShadowResources(*shadowVert.get<Resource::ShaderResource>());
            renderer.prepareFxaaResources(*fxaaFrag.get<Resource::ShaderResource>());
            renderer.prepareBloomResources(*bloomPrefilter.get<Resource::ShaderResource>(),
                                           *bloomDown.get<Resource::ShaderResource>(),
                                           *bloomUp.get<Resource::ShaderResource>());
            renderer.prepareSsaoResources(*ssaoFrag.get<Resource::ShaderResource>(),
                                          *ssaoBlurFrag.get<Resource::ShaderResource>());

            auto primaryGroup = renderer.createResources();
            const auto planeData = Demo::makePlaneMesh();
            const auto mesh1 = renderer.createMesh(primaryGroup, planeData.vertices, planeData.indices);
            const std::vector<uint8_t> texPixels(128u * 128u * 4u, 200u);
            const Resource::TextureResource texRes1(Resource::ResourceId{}, 128u, 128u, texPixels);
            const auto tex1 = renderer.createTexture(primaryGroup, texRes1);
            const auto mat1 = renderer.createMaterial(primaryGroup, {tex1});
            releaseCpuAssets(assets);

            const auto afterFirst = renderer.memoryStats();
            EXPECT_EQ(afterFirst.meshCount, 1u);
            EXPECT_EQ(afterFirst.textureCount, 1u);
            EXPECT_GT(afterFirst.meshBytes, 0u);
            EXPECT_GT(afterFirst.textureBytes, 0u);
            EXPECT_GT(afterFirst.uniformAndMiscBytes, initial.uniformAndMiscBytes);
            expectSumExact(afterFirst);

            {
                auto tempGroup = renderer.createResources();
                const auto mesh2 = renderer.createMesh(tempGroup, planeData.vertices, planeData.indices);
                const std::vector<uint8_t> bigPixels(256u * 256u * 4u, 180u);
                const Resource::TextureResource texRes2(Resource::ResourceId{}, 256u, 256u, bigPixels);
                const auto tex2 = renderer.createTexture(tempGroup, texRes2);
                const auto mat2 = renderer.createMaterial(tempGroup, {tex2});

                const auto afterTemp = renderer.memoryStats();
                EXPECT_EQ(afterTemp.meshCount, 2u);
                EXPECT_EQ(afterTemp.textureCount, 2u);
                EXPECT_GT(afterTemp.meshBytes, afterFirst.meshBytes);
                EXPECT_GT(afterTemp.textureBytes, afterFirst.textureBytes);
                EXPECT_GT(afterTemp.uniformAndMiscBytes, afterFirst.uniformAndMiscBytes);
                expectSumExact(afterTemp);
            }
            const auto afterTempDestroy = renderer.memoryStats();
            EXPECT_EQ(afterTempDestroy.meshCount, 1u);
            EXPECT_EQ(afterTempDestroy.textureCount, 1u);
            EXPECT_EQ(afterTempDestroy.meshBytes, afterFirst.meshBytes);
            EXPECT_EQ(afterTempDestroy.textureBytes, afterFirst.textureBytes);
            EXPECT_EQ(afterTempDestroy.uniformAndMiscBytes, afterFirst.uniformAndMiscBytes);
            expectSumExact(afterTempDestroy);

            // 2. 离屏目标与开关变化（SSAO、Bloom、FXAA、Shadow、Resize）追踪 renderTargetBytes。
            const std::array draws{DrawItem{mesh1, mat1, glm::mat4(1.0f)}};
            const auto submitConfig = [&](FrameExtent ext, bool ssao, bool bloom, bool fxaa, bool dirShadow) {
                glm::mat4 proj =
                    glm::perspectiveRH_ZO(glm::radians(60.0f), float(ext.width) / float(ext.height), 0.1f, 20.0f);
                proj[1][1] *= -1.0f;
                const CameraMatrices cam{
                    glm::lookAtRH(glm::vec3(0, 1, 2), glm::vec3(0, 0, -2), glm::vec3(0, 1, 0)), proj};
                for (int frame = 0; frame < 2; ++frame)
                {
                    window->pollEvents();
                    EXPECT_TRUE(renderer.beginUiFrame().has_value());
                    const auto output = renderer.prepareSceneTarget(ext, fxaa);
                    renderer.imgui().endFrame();
                    FrameInput input{ext, cam, draws};
                    input.display.ssaoEnabled = ssao;
                    input.display.bloomEnabled = bloom;
                    if (dirShadow)
                    {
                        ShadowSettings s;
                        s.enabled = true;
                        input.shadow = makeShadowFrame(s, input.lighting.direction);
                        input.shadowDraws = draws;
                    }
                    renderer.drawSceneTarget(output, input, {0.05f, 0.06f, 0.08f, 1.0f}, [&](void* cmd) {
                        renderer.imgui().recordDrawData(renderer.imgui().drawData(), cmd);
                    });
                }
                Detail::RendererReviewAccess::waitForFrames(renderer);
                const auto s = renderer.memoryStats();
                expectSumExact(s);
                return s;
            };

            const auto baseStats = submitConfig({320, 240}, false, false, false, false);
            EXPECT_GT(baseStats.renderTargetBytes, initial.renderTargetBytes);

            const auto ssaoOnStats = submitConfig({320, 240}, true, false, false, false);
            EXPECT_GT(ssaoOnStats.renderTargetBytes, baseStats.renderTargetBytes);

            const auto ssaoOffStats = submitConfig({320, 240}, false, false, false, false);
            EXPECT_EQ(ssaoOffStats.renderTargetBytes, baseStats.renderTargetBytes);

            const auto bloomOnStats = submitConfig({320, 240}, false, true, false, false);
            EXPECT_GT(bloomOnStats.renderTargetBytes, baseStats.renderTargetBytes);

            const auto fxaaOnStats = submitConfig({320, 240}, false, false, true, false);
            EXPECT_GT(fxaaOnStats.renderTargetBytes, bloomOnStats.renderTargetBytes);

            const auto shadowOnStats = submitConfig({320, 240}, false, false, false, true);
            EXPECT_GT(shadowOnStats.renderTargetBytes, fxaaOnStats.renderTargetBytes);

            const auto largeStats = submitConfig({640, 480}, false, false, false, true);
            EXPECT_GT(largeStats.renderTargetBytes, shadowOnStats.renderTargetBytes);

            const auto smallStats = submitConfig({160, 120}, false, false, false, true);
            EXPECT_LT(smallStats.renderTargetBytes, largeStats.renderTargetBytes);

            // 移走后的 Renderer 查询返回空零统计。
            Renderer moved(std::move(renderer));
            const auto movedFromStats = renderer.memoryStats();
            EXPECT_EQ(movedFromStats.totalAllocatedBytes, 0u);
            EXPECT_EQ(movedFromStats.meshCount, 0u);
            EXPECT_EQ(movedFromStats.textureCount, 0u);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, InstanceBufferGrowsAndAccountsInUniformAndMiscBytes)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            auto group = renderer.createResources();
            const auto planeData = Demo::makePlaneMesh();
            const auto mesh = renderer.createMesh(group, planeData.vertices, planeData.indices);
            const std::vector<uint8_t> whitePixels(4u * 4u * 4u, 255u);
            const auto tex =
                renderer.createTexture(group, Resource::TextureResource(Resource::ResourceId{}, 4u, 4u, whitePixels));
            MaterialDesc matDesc{tex, {0.0f, 0.8f, 0.0f}};
            matDesc.shading = ShadingMode::Unlit;
            const auto mat = renderer.createMaterial(group, matDesc);
            releaseCpuAssets(assets);

            constexpr FrameExtent EXTENT{320, 240};
            glm::mat4 proj = glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, -5.0f, 5.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{glm::mat4(1.0f), proj};

            const auto submitAndFlush = [&](std::span<const DrawItem> draws) {
                for (int f = 0; f < 2; ++f)
                {
                    window->pollEvents();
                    EXPECT_TRUE(renderer.beginUiFrame().has_value());
                    const auto output = renderer.prepareSceneTarget(EXTENT);
                    renderer.imgui().endFrame();
                    FrameInput input{EXTENT, cam, draws};
                    input.display.toneMapping = ToneMappingMode::Off;
                    renderer.drawSceneTarget(output, input, {0.0f, 0.0f, 0.0f, 1.0f});
                }
                Detail::RendererReviewAccess::waitForFrames(renderer);
            };

            // 1. 小批次绘制复用初始 256 项实例缓冲。
            const std::array smallDraw{DrawItem{mesh, mat, glm::mat4(1.0f)}};
            submitAndFlush(smallDraw);
            const auto beforeGrowth = renderer.memoryStats();
            EXPECT_GE(beforeGrowth.uniformAndMiscBytes, 2u * 256u * 128u);

            // 2. 超过 256 项触发双帧槽实例缓冲按倍扩容并计入 uniformAndMiscBytes。
            constexpr size_t LARGE_COUNT = 300u;
            std::vector<DrawItem> manyDraws;
            manyDraws.reserve(LARGE_COUNT);
            for (size_t i = 0; i < LARGE_COUNT; ++i)
            {
                const glm::mat4 model =
                    glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -static_cast<float>(i) * 0.001f}) *
                    glm::scale(glm::mat4(1.0f), glm::vec3(0.5f));
                manyDraws.push_back({mesh, mat, model});
            }
            submitAndFlush(manyDraws);
            const auto afterGrowth = renderer.memoryStats();
            EXPECT_GT(afterGrowth.uniformAndMiscBytes, beforeGrowth.uniformAndMiscBytes);
            EXPECT_EQ(afterGrowth.totalAllocatedBytes,
                      afterGrowth.meshBytes + afterGrowth.textureBytes + afterGrowth.renderTargetBytes +
                          afterGrowth.uniformAndMiscBytes);
            const auto viewport = renderer.captureLastSceneViewport();
            ASSERT_TRUE(viewport.has_value());
            const size_t center = ((EXTENT.height / 2u) * EXTENT.width + (EXTENT.width / 2u)) * 4u;
            EXPECT_GT(viewport->rgba8[center + 1], 180u);
            EXPECT_LT(viewport->rgba8[center + 0], 100u);

            // 3. 缩略图路径同样走实例缓冲且计入 uniformAndMiscBytes。
            FrameInput thumbInput{{64, 64}, cam, manyDraws};
            thumbInput.display.toneMapping = ToneMappingMode::Off;
            const auto thumb = renderer.renderThumbnail(group, thumbInput, {0.0f, 0.0f, 0.0f, 1.0f}, {64, 64});
            ASSERT_TRUE(thumb.has_value());
            const auto afterThumb = renderer.memoryStats();
            EXPECT_GT(afterThumb.uniformAndMiscBytes, afterGrowth.uniformAndMiscBytes);
            EXPECT_EQ(afterThumb.totalAllocatedBytes,
                      afterThumb.meshBytes + afterThumb.textureBytes + afterThumb.renderTargetBytes +
                          afterThumb.uniformAndMiscBytes);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, InstancedBatchingConvergesDrawCallsAndPreservesBlendOrder)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            const auto shadowVert = Resource::ResourceManager::instance().hold<Resource::ShaderResource>(
                Resource::ResourceType::SHADER, "shaders/shadow.vert.spv");
            ASSERT_TRUE(shadowVert);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            renderer.prepareShadowResources(*shadowVert.get<Resource::ShaderResource>());

            auto group = renderer.createResources();
            const auto planeData = Demo::makePlaneMesh();
            const auto planeMesh = renderer.createMesh(group, planeData.vertices, planeData.indices);
            const std::vector<uint8_t> whitePixels(4u * 4u * 4u, 255u);
            const auto tex =
                renderer.createTexture(group, Resource::TextureResource(Resource::ResourceId{}, 4u, 4u, whitePixels));

            MaterialDesc solidDesc{tex, {0.8f, 0.8f, 0.8f}};
            solidDesc.shading = ShadingMode::Lambert;
            const auto solidMat = renderer.createMaterial(group, solidDesc);

            MaterialDesc redBlend{tex, {1.0f, 0.0f, 0.0f}};
            redBlend.shading = ShadingMode::Unlit;
            redBlend.alphaMode = AlphaMode::Blend;
            redBlend.baseAlpha = 0.5f;
            const auto redBlendMat = renderer.createMaterial(group, redBlend);

            MaterialDesc greenBlend = redBlend;
            greenBlend.color = {0.0f, 1.0f, 0.0f};
            const auto greenBlendMat = renderer.createMaterial(group, greenBlend);
            releaseCpuAssets(assets);

            // 1. 256 个共享同一网格与材质（且统一正面朝向）的不透明实体 + 3 级方向光 CSM，应合批为 1 次主绘制和 3 次阴影绘制。
            constexpr uint32_t GRID_SIDE = 16u;
            constexpr uint32_t ENTITY_COUNT = GRID_SIDE * GRID_SIDE;
            std::vector<DrawItem> batchDraws;
            batchDraws.reserve(ENTITY_COUNT);
            for (uint32_t r = 0; r < GRID_SIDE; ++r)
            {
                for (uint32_t c = 0; c < GRID_SIDE; ++c)
                {
                    const glm::mat4 model =
                        glm::translate(glm::mat4(1.0f), {(float(c) - 7.5f) * 2.0f, 0.0f, -float(r) * 2.0f}) *
                        glm::scale(glm::mat4(1.0f), glm::vec3(0.8f));
                    batchDraws.push_back({planeMesh, solidMat, model});
                }
            }

            constexpr FrameExtent EXTENT{320, 240};
            glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(55.0f), float(EXTENT.width) / float(EXTENT.height), 0.1f,
                                                 80.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{
                glm::lookAtRH(glm::vec3(0.0f, 12.0f, 16.0f), glm::vec3(0.0f, 0.0f, -15.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
                proj};
            ShadowSettings csm;
            csm.enabled = true;
            csm.cascadeCount = 3u;
            csm.resolution = 512u;
            const Math::Aabb casterBounds{{-18.0f, -1.0f, -34.0f}, {18.0f, 1.0f, 2.0f}};
            FrameInput batchInput{EXTENT, cam, batchDraws};
            batchInput.shadowDraws = batchDraws;
            batchInput.shadow = makeCascadedShadowFrame(csm, batchInput.lighting.direction, cam, 0.1f, 80.0f,
                                                        casterBounds);

            for (int f = 0; f < 3; ++f)
            {
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame().has_value());
                const auto out = renderer.prepareSceneTarget(EXTENT);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(out, batchInput, {0.0f, 0.0f, 0.0f, 1.0f});
            }
            Detail::RendererReviewAccess::waitForFrames(renderer);
            const auto batchStats = renderer.lastViewportStats();
            ASSERT_TRUE(batchStats.hasCompletedSample);
            EXPECT_EQ(batchStats.sceneDrawCount, ENTITY_COUNT);
            EXPECT_EQ(batchStats.sceneDrawCallCount, 1u);
            EXPECT_GT(batchStats.shadowDrawCount, 0u);
            EXPECT_LT(batchStats.shadowDrawCount, ENTITY_COUNT * csm.cascadeCount);
            EXPECT_GT(batchStats.shadowDrawCallCount, 0u);
            EXPECT_LT(batchStats.shadowDrawCallCount, batchStats.shadowDrawCount);

            // 2. 加入负缩放实体与不同材质半透明叠层，验证按状态断批且半透明严格保持从远到近混合顺序。
            glm::mat4 ortho = glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, -5.0f, 5.0f);
            ortho[1][1] *= -1.0f;
            const std::array mixedDraws{
                // 从远到近：红(z=-2) -> 绿(z=-1) -> 红(z=0)；若错误跨项重排，中心颜色会偏绿而非偏红。
                DrawItem{planeMesh, redBlendMat, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.0f})},
                DrawItem{planeMesh, greenBlendMat, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -1.0f})},
                DrawItem{planeMesh, redBlendMat, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.0f})},
                DrawItem{planeMesh, solidMat, glm::translate(glm::mat4(1.0f), {-0.8f, 0.0f, -3.0f}) *
                                                   glm::scale(glm::mat4(1.0f), {0.2f, 0.2f, 0.2f})},
                DrawItem{planeMesh, solidMat, glm::translate(glm::mat4(1.0f), {0.8f, 0.0f, -3.0f}) *
                                                   glm::scale(glm::mat4(1.0f), {-0.2f, 0.2f, 0.2f})},
            };
            FrameInput mixedInput{EXTENT, {glm::mat4(1.0f), ortho}, mixedDraws};
            mixedInput.display.toneMapping = ToneMappingMode::Off;
            for (int f = 0; f < 2; ++f)
            {
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame().has_value());
                const auto out = renderer.prepareSceneTarget(EXTENT);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(out, mixedInput, {0.0f, 0.0f, 0.0f, 1.0f});
            }
            Detail::RendererReviewAccess::waitForFrames(renderer);
            const auto mixedStats = renderer.lastViewportStats();
            ASSERT_TRUE(mixedStats.hasCompletedSample);
            EXPECT_EQ(mixedStats.sceneDrawCount, 5u);
            EXPECT_EQ(mixedStats.sceneDrawCallCount, 5u);  // 2 种正面朝向不透明 + 3 层未重排半透明
            const auto viewport = renderer.captureLastSceneViewport();
            ASSERT_TRUE(viewport.has_value());
            const size_t center = ((EXTENT.height / 2u) * EXTENT.width + (EXTENT.width / 2u)) * 4u;
            // 最前层的红色在最顶部混合：R 线性 0.5 + 0.5*0.25 = 0.625，G 线性 0.5*0.5 = 0.25，R 显著高于 G。
            EXPECT_GT(viewport->rgba8[center + 0], viewport->rgba8[center + 1]);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, MultiEntityBenchmarkStats)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            const auto shader = [](const char* path) {
                return Resource::ResourceManager::instance().hold<Resource::ShaderResource>(
                    Resource::ResourceType::SHADER, path);
            };
            const auto shadowVert = shader("shaders/shadow.vert.spv");
            const auto ssaoFrag = shader("shaders/ssao.frag.spv");
            const auto ssaoBlurFrag = shader("shaders/ssao_blur.frag.spv");
            const auto bloomPrefilter = shader("shaders/bloom_prefilter.frag.spv");
            const auto bloomDown = shader("shaders/bloom_downsample.frag.spv");
            const auto bloomUp = shader("shaders/bloom_upsample.frag.spv");
            const auto fxaaFrag = shader("shaders/fxaa.frag.spv");
            ASSERT_TRUE(shadowVert && ssaoFrag && ssaoBlurFrag && bloomPrefilter && bloomDown && bloomUp && fxaaFrag);

            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            renderer.prepareShadowResources(*shadowVert.get<Resource::ShaderResource>());
            renderer.prepareSsaoResources(*ssaoFrag.get<Resource::ShaderResource>(),
                                          *ssaoBlurFrag.get<Resource::ShaderResource>());
            renderer.prepareBloomResources(*bloomPrefilter.get<Resource::ShaderResource>(),
                                           *bloomDown.get<Resource::ShaderResource>(),
                                           *bloomUp.get<Resource::ShaderResource>());
            renderer.prepareFxaaResources(*fxaaFrag.get<Resource::ShaderResource>());

            auto sharedGroup = renderer.createResources();
            const auto planeData = Demo::makePlaneMesh();
            const auto sharedMesh = renderer.createMesh(sharedGroup, planeData.vertices, planeData.indices);
            const std::vector<uint8_t> texPixels(64u * 64u * 4u, 220u);
            const auto sharedTex = renderer.createTexture(
                sharedGroup, Resource::TextureResource(Resource::ResourceId{}, 64u, 64u, texPixels));
            MaterialDesc matDesc{sharedTex, {0.85f, 0.80f, 0.75f}};
            matDesc.shading = ShadingMode::Lambert;
            const auto sharedMat = renderer.createMaterial(sharedGroup, matDesc);
            releaseCpuAssets(assets);

            const auto singleStats = renderer.memoryStats();
            EXPECT_EQ(singleStats.meshCount, 1u);
            EXPECT_EQ(singleStats.textureCount, 1u);
            const uint64_t expectedMeshBytes = singleStats.meshBytes;
            const uint64_t expectedTextureBytes = singleStats.textureBytes;

            // 构建 16x16 = 256 个共享同一网格与材质的可见实体。
            constexpr uint32_t GRID_SIDE = 16u;
            constexpr uint32_t ENTITY_COUNT = GRID_SIDE * GRID_SIDE;
            std::vector<DrawItem> draws;
            draws.reserve(ENTITY_COUNT);
            for (uint32_t row = 0; row < GRID_SIDE; ++row)
            {
                for (uint32_t col = 0; col < GRID_SIDE; ++col)
                {
                    const float x = (static_cast<float>(col) - 7.5f) * 2.2f;
                    const float z = -static_cast<float>(row) * 2.2f;
                    const glm::mat4 model =
                        glm::translate(glm::mat4(1.0f), {x, 0.0f, z}) * glm::scale(glm::mat4(1.0f), glm::vec3(0.8f));
                    draws.push_back({sharedMesh, sharedMat, model});
                }
            }

            constexpr FrameExtent BENCH_EXTENT{1280, 720};
            glm::mat4 proj = glm::perspectiveRH_ZO(
                glm::radians(55.0f), static_cast<float>(BENCH_EXTENT.width) / static_cast<float>(BENCH_EXTENT.height),
                0.1f, 80.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{
                glm::lookAtRH(glm::vec3(0.0f, 14.0f, 18.0f), glm::vec3(0.0f, 0.0f, -15.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
                proj};

            ShadowSettings csmSettings;
            csmSettings.enabled = true;
            csmSettings.cascadeCount = 3u;
            csmSettings.resolution = 1024u;
            csmSettings.maxDistance = 60.0f;
            const Math::Aabb casterBounds{{-20.0f, -1.0f, -36.0f}, {20.0f, 1.0f, 2.0f}};

            FrameInput input{BENCH_EXTENT, cam, draws};
            input.shadowDraws = draws;
            input.shadow =
                makeCascadedShadowFrame(csmSettings, input.lighting.direction, cam, 0.1f, 80.0f, casterBounds);
            input.display.ssaoEnabled = true;
            input.display.bloomEnabled = true;

            const auto submitBenchFrame = [&]() {
                const auto t0 = std::chrono::steady_clock::now();
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame().has_value());
                const auto output = renderer.prepareSceneTarget(BENCH_EXTENT, true);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, input, {0.06f, 0.07f, 0.09f, 1.0f}, [&](void* cmd) {
                    renderer.imgui().recordDrawData(renderer.imgui().drawData(), cmd);
                });
                const auto t1 = std::chrono::steady_clock::now();
                return std::chrono::duration<double, std::milli>(t1 - t0).count();
            };

            constexpr int WARMUP_FRAMES = 2;
            constexpr int SAMPLE_FRAMES = 5;
            for (int i = 0; i < WARMUP_FRAMES; ++i)
                (void)submitBenchFrame();
            Detail::RendererReviewAccess::waitForFrames(renderer);

            double sumCpuMs = 0.0;
            double sumGpuMs = 0.0;
            double sumDirShadowMs = 0.0;
            double sumSceneMainMs = 0.0;
            double sumSsaoMs = 0.0;
            double sumBloomMs = 0.0;
            double sumDisplayMs = 0.0;
            double sumFxaaMs = 0.0;
            int gpuSamples = 0;

            for (int i = 0; i < SAMPLE_FRAMES; ++i)
            {
                sumCpuMs += submitBenchFrame();
                Detail::RendererReviewAccess::waitForFrames(renderer);
                const auto stats = renderer.lastViewportStats();
                EXPECT_TRUE(stats.hasCompletedSample);
                EXPECT_EQ(stats.sceneDrawCount, ENTITY_COUNT);
                EXPECT_EQ(stats.sceneDrawCallCount, 1u);
                EXPECT_GT(stats.shadowDrawCount, 0u);
                EXPECT_LT(stats.shadowDrawCount, ENTITY_COUNT * csmSettings.cascadeCount);
                EXPECT_GT(stats.shadowDrawCallCount, 0u);
                EXPECT_LT(stats.shadowDrawCallCount, stats.shadowDrawCount);

                if (stats.gpuTimestampAvailable)
                {
                    ASSERT_TRUE(stats.gpuTimeMs.has_value());
                    ASSERT_TRUE(stats.passTimings.directionalShadowMs.has_value());
                    ASSERT_TRUE(stats.passTimings.sceneMainMs.has_value());
                    ASSERT_TRUE(stats.passTimings.ssaoMs.has_value());
                    ASSERT_TRUE(stats.passTimings.bloomMs.has_value());
                    ASSERT_TRUE(stats.passTimings.displayMs.has_value());
                    ASSERT_TRUE(stats.passTimings.fxaaMs.has_value());
                    EXPECT_FALSE(stats.passTimings.spotShadowMs.has_value());
                    EXPECT_FALSE(stats.passTimings.outlineMs.has_value());

                    const auto checkTiming = [](double value) {
                        EXPECT_TRUE(std::isfinite(value));
                        EXPECT_GE(value, 0.0);
                    };
                    checkTiming(*stats.gpuTimeMs);
                    checkTiming(*stats.passTimings.directionalShadowMs);
                    checkTiming(*stats.passTimings.sceneMainMs);
                    checkTiming(*stats.passTimings.ssaoMs);
                    checkTiming(*stats.passTimings.bloomMs);
                    checkTiming(*stats.passTimings.displayMs);
                    checkTiming(*stats.passTimings.fxaaMs);

                    sumGpuMs += *stats.gpuTimeMs;
                    sumDirShadowMs += *stats.passTimings.directionalShadowMs;
                    sumSceneMainMs += *stats.passTimings.sceneMainMs;
                    sumSsaoMs += *stats.passTimings.ssaoMs;
                    sumBloomMs += *stats.passTimings.bloomMs;
                    sumDisplayMs += *stats.passTimings.displayMs;
                    sumFxaaMs += *stats.passTimings.fxaaMs;
                    ++gpuSamples;
                }
            }

            const auto memStats = renderer.memoryStats();
            EXPECT_EQ(memStats.meshCount, 1u);
            EXPECT_EQ(memStats.textureCount, 1u);
            EXPECT_EQ(memStats.meshBytes, expectedMeshBytes);
            EXPECT_EQ(memStats.textureBytes, expectedTextureBytes);
            EXPECT_EQ(memStats.totalAllocatedBytes, memStats.meshBytes + memStats.textureBytes +
                                                        memStats.renderTargetBytes + memStats.uniformAndMiscBytes);

            const auto finalStats = renderer.lastViewportStats();
            const double avgCpuMs = sumCpuMs / SAMPLE_FRAMES;
            const double denom = gpuSamples > 0 ? static_cast<double>(gpuSamples) : 1.0;
            const auto summaryLine = fmt::format(
                "MultiEntityBenchmark(256 entities, 1280x720, CSM3+SSAO+Bloom+FXAA, Debug+Validation): "
                "cpuSubmitMs={:.3f}, gpuMs={:.3f}, dirShadowMs={:.3f}, sceneMainMs={:.3f}, ssaoMs={:.3f}, "
                "bloomMs={:.3f}, displayMs={:.3f}, fxaaMs={:.3f}, sceneDraws={}, sceneDrawCalls={}, shadowDraws={}, "
                "shadowDrawCalls={}, meshCount={}, meshBytes={}, textureBytes={}, renderTargetBytes={}, "
                "uniformMiscBytes={}, totalBytes={}",
                avgCpuMs, sumGpuMs / denom, sumDirShadowMs / denom, sumSceneMainMs / denom, sumSsaoMs / denom,
                sumBloomMs / denom, sumDisplayMs / denom, sumFxaaMs / denom, finalStats.sceneDrawCount,
                finalStats.sceneDrawCallCount, finalStats.shadowDrawCount, finalStats.shadowDrawCallCount,
                memStats.meshCount, memStats.meshBytes, memStats.textureBytes, memStats.renderTargetBytes,
                memStats.uniformAndMiscBytes, memStats.totalAllocatedBytes);
            std::cout << summaryLine << std::endl;

            const auto reviewDir = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR).parent_path().parent_path() / "review";
            std::filesystem::create_directories(reviewDir);
            std::ofstream reportFile(reviewDir / "multi-entity-benchmark.txt");
            reportFile << summaryLine << '\n';
        }
        expectCleanValidation();
    }

    TEST_F(VulkanPostprocessTest, LargeScaleCullingAndInstancingBenchmarkStats)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            const auto shader = [](const char* path) {
                return Resource::ResourceManager::instance().hold<Resource::ShaderResource>(
                    Resource::ResourceType::SHADER, path);
            };
            const auto shadowVert = shader("shaders/shadow.vert.spv");
            const auto ssaoFrag = shader("shaders/ssao.frag.spv");
            const auto ssaoBlurFrag = shader("shaders/ssao_blur.frag.spv");
            const auto bloomPrefilter = shader("shaders/bloom_prefilter.frag.spv");
            const auto bloomDown = shader("shaders/bloom_downsample.frag.spv");
            const auto bloomUp = shader("shaders/bloom_upsample.frag.spv");
            const auto fxaaFrag = shader("shaders/fxaa.frag.spv");
            ASSERT_TRUE(shadowVert && ssaoFrag && ssaoBlurFrag && bloomPrefilter && bloomDown && bloomUp && fxaaFrag);

            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            renderer.prepareShadowResources(*shadowVert.get<Resource::ShaderResource>());
            renderer.prepareSsaoResources(*ssaoFrag.get<Resource::ShaderResource>(),
                                          *ssaoBlurFrag.get<Resource::ShaderResource>());
            renderer.prepareBloomResources(*bloomPrefilter.get<Resource::ShaderResource>(),
                                           *bloomDown.get<Resource::ShaderResource>(),
                                           *bloomUp.get<Resource::ShaderResource>());
            renderer.prepareFxaaResources(*fxaaFrag.get<Resource::ShaderResource>());

            auto sharedGroup = renderer.createResources();
            const auto planeData = Demo::makePlaneMesh();
            Math::Aabb localBounds{glm::vec3(planeData.vertices[0].position[0], planeData.vertices[0].position[1],
                                             planeData.vertices[0].position[2]),
                                   glm::vec3(planeData.vertices[0].position[0], planeData.vertices[0].position[1],
                                             planeData.vertices[0].position[2])};
            for (const auto& v : planeData.vertices)
                localBounds.include({v.position[0], v.position[1], v.position[2]});

            const auto sharedMesh = renderer.createMesh(sharedGroup, planeData.vertices, planeData.indices);
            const std::vector<uint8_t> texPixels(64u * 64u * 4u, 220u);
            const auto sharedTex = renderer.createTexture(
                sharedGroup, Resource::TextureResource(Resource::ResourceId{}, 64u, 64u, texPixels));
            MaterialDesc matDesc{sharedTex, {0.80f, 0.84f, 0.88f}};
            matDesc.shading = ShadingMode::Lambert;
            const auto sharedMat = renderer.createMaterial(sharedGroup, matDesc);
            releaseCpuAssets(assets);

            const auto baseStats = renderer.memoryStats();
            const uint64_t expectedMeshBytes = baseStats.meshBytes;
            const uint64_t expectedTextureBytes = baseStats.textureBytes;

            // 构建 1024 个共享模型实体：24x24 (576) 位于前方主相机与 CSM 覆盖区，其余 448 位于相机后方及远侧（主视锥与阴影级联外）。
            constexpr uint32_t IN_GRID = 24u;
            constexpr uint32_t IN_COUNT = IN_GRID * IN_GRID;
            constexpr uint32_t OUT_COUNT = 1024u - IN_COUNT;
            constexpr uint32_t TOTAL_COUNT = IN_COUNT + OUT_COUNT;

            std::vector<DrawItem> allEntities;
            allEntities.reserve(TOTAL_COUNT);
            for (uint32_t r = 0; r < IN_GRID; ++r)
            {
                for (uint32_t c = 0; c < IN_GRID; ++c)
                {
                    const float x = (static_cast<float>(c) - 11.5f) * 1.4f;
                    const float z = -static_cast<float>(r) * 1.4f;
                    const glm::mat4 model =
                        glm::translate(glm::mat4(1.0f), {x, 0.0f, z}) * glm::scale(glm::mat4(1.0f), glm::vec3(0.6f));
                    allEntities.push_back({sharedMesh, sharedMat, model});
                }
            }
            for (uint32_t i = 0; i < OUT_COUNT; ++i)
            {
                const float x = (static_cast<float>(i % 16u) - 7.5f) * 2.0f + (i % 2u == 0u ? 180.0f : -180.0f);
                const float z = 40.0f + static_cast<float>(i / 16u) * 2.0f;
                const glm::mat4 model =
                    glm::translate(glm::mat4(1.0f), {x, 0.0f, z}) * glm::scale(glm::mat4(1.0f), glm::vec3(0.6f));
                allEntities.push_back({sharedMesh, sharedMat, model});
            }

            constexpr FrameExtent BENCH_EXTENT{1280, 720};
            glm::mat4 proj = glm::perspectiveRH_ZO(
                glm::radians(55.0f), static_cast<float>(BENCH_EXTENT.width) / static_cast<float>(BENCH_EXTENT.height),
                0.1f, 80.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{
                glm::lookAtRH(glm::vec3(0.0f, 14.0f, 18.0f), glm::vec3(0.0f, 0.0f, -15.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
                proj};

            const Math::Frustum cameraFrustum(cam.projection * cam.view);
            std::vector<DrawItem> visibleMainDraws;
            visibleMainDraws.reserve(TOTAL_COUNT);
            for (const auto& item : allEntities)
            {
                const auto worldBox = localBounds.transformed(item.model);
                if (!worldBox || cameraFrustum.intersects(*worldBox))
                    visibleMainDraws.push_back(item);
            }
            ASSERT_GT(visibleMainDraws.size(), 0u);
            ASSERT_LT(visibleMainDraws.size(), TOTAL_COUNT);

            ShadowSettings csmSettings;
            csmSettings.enabled = true;
            csmSettings.cascadeCount = 3u;
            csmSettings.resolution = 1024u;
            csmSettings.maxDistance = 60.0f;
            const Math::Aabb casterBounds{{-20.0f, -1.0f, -36.0f}, {20.0f, 1.0f, 2.0f}};

            // 将全部 1024 个实体作为阴影候选提交，由 Renderer 逐级联视锥直接剔除级联外投射物。
            FrameInput input{BENCH_EXTENT, cam, visibleMainDraws};
            input.shadowDraws = allEntities;
            input.shadow =
                makeCascadedShadowFrame(csmSettings, input.lighting.direction, cam, 0.1f, 80.0f, casterBounds);
            input.display.ssaoEnabled = true;
            input.display.bloomEnabled = true;

            const auto submitBenchFrame = [&]() {
                const auto t0 = std::chrono::steady_clock::now();
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame().has_value());
                const auto output = renderer.prepareSceneTarget(BENCH_EXTENT, true);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, input, {0.06f, 0.07f, 0.09f, 1.0f}, [&](void* cmd) {
                    renderer.imgui().recordDrawData(renderer.imgui().drawData(), cmd);
                });
                const auto t1 = std::chrono::steady_clock::now();
                return std::chrono::duration<double, std::milli>(t1 - t0).count();
            };

            constexpr int WARMUP_FRAMES = 2;
            constexpr int SAMPLE_FRAMES = 5;
            for (int i = 0; i < WARMUP_FRAMES; ++i)
                (void)submitBenchFrame();
            Detail::RendererReviewAccess::waitForFrames(renderer);

            double sumCpuMs = 0.0;
            double sumGpuMs = 0.0;
            double sumDirShadowMs = 0.0;
            double sumSceneMainMs = 0.0;
            double sumSsaoMs = 0.0;
            double sumBloomMs = 0.0;
            double sumDisplayMs = 0.0;
            double sumFxaaMs = 0.0;
            int gpuSamples = 0;

            for (int i = 0; i < SAMPLE_FRAMES; ++i)
            {
                sumCpuMs += submitBenchFrame();
                Detail::RendererReviewAccess::waitForFrames(renderer);
                const auto stats = renderer.lastViewportStats();
                EXPECT_TRUE(stats.hasCompletedSample);
                EXPECT_EQ(stats.sceneDrawCount, static_cast<uint32_t>(visibleMainDraws.size()));
                EXPECT_EQ(stats.sceneDrawCallCount, 1u);
                EXPECT_GT(stats.shadowDrawCount, 0u);
                // 阴影逐层视锥裁剪跳过 448 个范围外投射物以及近级联外条目，实例数显著低于 IN_COUNT * cascadeCount（1728）与 TOTAL_COUNT * cascadeCount（3072）。
                EXPECT_LE(stats.shadowDrawCount, IN_COUNT * csmSettings.cascadeCount);
                EXPECT_LT(stats.shadowDrawCount, TOTAL_COUNT * csmSettings.cascadeCount);
                EXPECT_GT(stats.shadowDrawCallCount, 0u);
                EXPECT_LT(stats.shadowDrawCallCount, stats.shadowDrawCount);

                if (stats.gpuTimestampAvailable)
                {
                    ASSERT_TRUE(stats.gpuTimeMs.has_value());
                    sumGpuMs += *stats.gpuTimeMs;
                    if (stats.passTimings.directionalShadowMs)
                        sumDirShadowMs += *stats.passTimings.directionalShadowMs;
                    if (stats.passTimings.sceneMainMs)
                        sumSceneMainMs += *stats.passTimings.sceneMainMs;
                    if (stats.passTimings.ssaoMs)
                        sumSsaoMs += *stats.passTimings.ssaoMs;
                    if (stats.passTimings.bloomMs)
                        sumBloomMs += *stats.passTimings.bloomMs;
                    if (stats.passTimings.displayMs)
                        sumDisplayMs += *stats.passTimings.displayMs;
                    if (stats.passTimings.fxaaMs)
                        sumFxaaMs += *stats.passTimings.fxaaMs;
                    ++gpuSamples;
                }
            }

            const auto memStats = renderer.memoryStats();
            EXPECT_EQ(memStats.meshCount, 1u);
            EXPECT_EQ(memStats.textureCount, 1u);
            EXPECT_EQ(memStats.meshBytes, expectedMeshBytes);
            EXPECT_EQ(memStats.textureBytes, expectedTextureBytes);
            EXPECT_GT(memStats.uniformAndMiscBytes, baseStats.uniformAndMiscBytes);
            EXPECT_EQ(memStats.totalAllocatedBytes, memStats.meshBytes + memStats.textureBytes +
                                                        memStats.renderTargetBytes + memStats.uniformAndMiscBytes);

            const auto finalStats = renderer.lastViewportStats();
            const double avgCpuMs = sumCpuMs / SAMPLE_FRAMES;
            const double denom = gpuSamples > 0 ? static_cast<double>(gpuSamples) : 1.0;
            const auto summaryLine = fmt::format(
                "LargeScaleBenchmark(1024 entities, 1280x720, CSM3+SSAO+Bloom+FXAA, Debug+Validation): "
                "cpuSubmitMs={:.3f}, gpuMs={:.3f}, dirShadowMs={:.3f}, sceneMainMs={:.3f}, ssaoMs={:.3f}, "
                "bloomMs={:.3f}, displayMs={:.3f}, fxaaMs={:.3f}, visibleSceneDraws={}/{}, sceneDrawCalls={}, "
                "culledShadowDraws={}/{}, shadowDrawCalls={}, meshCount={}, meshBytes={}, textureBytes={}, "
                "renderTargetBytes={}, uniformMiscBytes={}, totalBytes={}",
                avgCpuMs, sumGpuMs / denom, sumDirShadowMs / denom, sumSceneMainMs / denom, sumSsaoMs / denom,
                sumBloomMs / denom, sumDisplayMs / denom, sumFxaaMs / denom, finalStats.sceneDrawCount, TOTAL_COUNT,
                finalStats.sceneDrawCallCount, finalStats.shadowDrawCount, TOTAL_COUNT * csmSettings.cascadeCount,
                finalStats.shadowDrawCallCount, memStats.meshCount, memStats.meshBytes, memStats.textureBytes,
                memStats.renderTargetBytes, memStats.uniformAndMiscBytes, memStats.totalAllocatedBytes);
            std::cout << summaryLine << std::endl;

            const auto reviewDir = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR).parent_path().parent_path() / "review";
            std::filesystem::create_directories(reviewDir);
            std::ofstream reportFile(reviewDir / "multi-entity-benchmark-1024.txt");
            reportFile << summaryLine << '\n';
        }
        expectCleanValidation();
    }
}  // namespace
