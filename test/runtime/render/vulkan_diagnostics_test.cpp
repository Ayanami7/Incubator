#include "vulkan_review_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Render;
    using namespace Incubator::Render::Vulkan;
    using namespace Incubator::Test;

    class VulkanDiagnosticsTest : public VulkanReviewTest
    {};

    TEST_F(VulkanDiagnosticsTest, OffscreenViewportStatsLifecycleAndComparisonReport)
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

    TEST_F(VulkanDiagnosticsTest, DebugLinesDepthOcclusionAndDynamicToggleUnderValidation)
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

    TEST_F(VulkanDiagnosticsTest, SelectionOutlineRendersCrispSilhouetteAndPreservesInterior)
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

    TEST_F(VulkanDiagnosticsTest, DebugLabelsAndNamesWorkWithAndWithoutValidationAcrossAllPasses)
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

    TEST_F(VulkanDiagnosticsTest, PassTimingsTrackActivePassesAndClearSkippedOnes)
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

    TEST_F(VulkanDiagnosticsTest, GpuMemoryStatsTrackResourcesTargetsAndBudget)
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
}  // namespace
