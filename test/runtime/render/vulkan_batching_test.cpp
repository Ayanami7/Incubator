#include "runtime/core/math/frustum.h"
#include "vulkan_review_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Render;
    using namespace Incubator::Render::Vulkan;
    using namespace Incubator::Test;

    class VulkanBatchingTest : public VulkanReviewTest
    {};

    TEST_F(VulkanBatchingTest, InstanceBufferGrowsAndAccountsInUniformAndMiscBytes)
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

    TEST_F(VulkanBatchingTest, InstancedBatchingConvergesDrawCallsAndPreservesBlendOrder)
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

    TEST_F(VulkanBatchingTest, MultiEntityBenchmarkStats)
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

    TEST_F(VulkanBatchingTest, LargeScaleCullingAndInstancingBenchmarkStats)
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
