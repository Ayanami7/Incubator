#include "vulkan_review_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Render;
    using namespace Incubator::Render::Vulkan;
    using namespace Incubator::Test;

    class VulkanShadowTest : public VulkanReviewTest
    {};

    TEST_F(VulkanShadowTest, SpotShadowsDarkenLambertAndPbrAndLimitCastingToFourLights)
    {
        Log::Registry::get("render.vulkan").setLevel(Log::Level::DEBUG);
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);
            auto& manager = Resource::ResourceManager::instance();
            const auto shader = [&](std::string_view path) {
                return manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, path);
            };
            const auto shadow = shader("shaders/shadow.vert.spv");
            const auto maskVertex = shader("shaders/shadow_mask.vert.spv");
            const auto maskFragment = shader("shaders/shadow_mask.frag.spv");
            ASSERT_TRUE(shadow && maskVertex && maskFragment);
            renderer.prepareShadowResources(*shadow.get<Resource::ShaderResource>(),
                                            *maskVertex.get<Resource::ShaderResource>(),
                                            *maskFragment.get<Resource::ShaderResource>());
            const auto plane = createLitPlane(renderer);
            const auto white = renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}));
            MaterialDesc mask{white};
            mask.alphaMode = AlphaMode::Mask;
            const auto occluder = glm::scale(glm::translate(glm::mat4(1), {0, 0, 0.8f}), {0.3f, 0.3f, 1.0f});
            std::array casters{DrawItem{plane, renderer.createMaterial(mask), occluder}};
            std::array receivers{DrawItem{plane, {}, glm::scale(glm::mat4(1), {2, 2, 1})}};
            constexpr FrameExtent extent{64, 64};
            constexpr size_t center = (32u * extent.width + 32u) * 4u;
            constexpr size_t side = (32u * extent.width + 55u) * 4u;
            auto frame = controlledFrame(extent, receivers);
            frame.shadowDraws = casters;
            frame.display.toneMapping = ToneMappingMode::Off;
            frame.lighting.intensity = 0.0f;
            frame.lighting.ambient = 0.0f;
            frame.spotShadowResolution = 256u;
            LocalLight spot;
            spot.type = LocalLightType::Spot;
            spot.position = {0, 0, 2};
            spot.direction = {0, 0, -1};
            spot.intensity = 2.0f;
            frame.lighting.localLights = {spot};

            using Review = Detail::RendererReviewAccess;
            const auto capture = [&] {
                window->pollEvents();
                EXPECT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(extent);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(output, frame, {0, 0, 0, 1});
                std::vector<uint8_t> pixels;
                Review::withSceneOutput(renderer, output, [&](const auto& device, const auto& image) {
                    pixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                });
                return pixels;
            };

            for (const auto shading : {ShadingMode::Lambert, ShadingMode::Pbr})
            {
                SCOPED_TRACE(static_cast<int>(shading));
                MaterialDesc receiver{white};
                receiver.shading = shading;
                receivers[0].material = renderer.createMaterial(receiver);
                const auto lit = capture();
                if (shading == ShadingMode::Lambert)
                    EXPECT_EQ(countOccurrences(messages_.str(), "Created shadow target:"), 0u);
                frame.lighting.localLights[0].castShadow = true;
                const auto blocked = capture();
                EXPECT_GT(lit.at(center), 75u);
                EXPECT_LT(blocked.at(center), 5u);
                EXPECT_NEAR(blocked.at(side), lit.at(side), 2);

                casters[0].model = glm::translate(occluder, {4, 0, 0});
                EXPECT_NEAR(capture().at(center), lit.at(center), 2);
                casters[0].model = occluder;
                frame.lighting.localLights[0].castShadow = false;
                EXPECT_EQ(capture(), lit);
            }

            spot.castShadow = true;
            spot.color = {0, 1, 0};
            frame.lighting.localLights.assign(MAX_SPOT_SHADOWS, spot);
            spot.color = {1, 0, 0};
            frame.lighting.localLights.push_back(spot);
            ShadowSettings directional;
            directional.enabled = true;
            frame.shadow = makeShadowFrame(directional, frame.lighting.direction);
            const auto overflow = capture();
            EXPECT_GT(overflow.at(center), 75u);
            EXPECT_LT(overflow.at(center + 1), 5u);
            EXPECT_NE(messages_.str().find("256x256 (4 layers)"), std::string::npos);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadowTest, SceneExtractionKeepsSpotShadowCastersOutsideCameraFrustum)
    {
        auto window = createWindow();
        SceneAssets assets;
        auto io = FileIO::createPlatformFileIO();
        Resource::AssetSource source(*io);
        auto& manager = Resource::ResourceManager::instance();
        manager.registerLoader(Resource::ResourceType::MODEL, std::make_unique<Resource::ModelLoader>(source));
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            const auto caster = Model::prepareModel(renderer, "models/shadows/caster.obj");
            ASSERT_FALSE(caster->draws().empty());
            Scene::Scene scene;
            scene.setCamera(Scene::Camera({0, 0, 3}, {1, 0, 0, 0}, {glm::radians(60.0f), 0.1f, 20.0f}));
            scene.createEntity(caster, Scene::Transform({10, 0, 0}));
            scene.createEntity(caster, Scene::Transform{}, false);
            Lighting lights;
            lights.intensity = 0.0f;
            scene.setLighting(lights);
            Scene::LightComponent spot;
            spot.type = LocalLightType::Spot;
            spot.castShadow = true;
            const auto spotId = scene.createEntity({}, Scene::Transform{}, true, "Spot");
            ASSERT_TRUE(scene.setLight(spotId, spot));
            const auto frame = Scene::extractSceneFrame(scene, {64, 64});
            ASSERT_TRUE(frame);
            EXPECT_FALSE(frame->shadow);
            EXPECT_TRUE(frame->draws.empty());
            EXPECT_EQ(frame->shadowDraws.size(), caster->draws().size());
            spot.castShadow = false;
            ASSERT_TRUE(scene.setLight(spotId, spot));
            EXPECT_TRUE(Scene::extractSceneFrame(scene, {64, 64})->shadowDraws.empty());
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadowTest, AlphaMaskCutsMainAndShadowPixelsAtTheSameThreshold)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            auto& manager = Resource::ResourceManager::instance();
            const auto vertex = manager.hold<Resource::ShaderResource>(
                Resource::ResourceType::SHADER, "shaders/shadow.vert.spv");
            const auto maskVertex = manager.hold<Resource::ShaderResource>(
                Resource::ResourceType::SHADER, "shaders/shadow_mask.vert.spv");
            const auto maskFragment = manager.hold<Resource::ShaderResource>(
                Resource::ResourceType::SHADER, "shaders/shadow_mask.frag.spv");
            ASSERT_TRUE(vertex && maskVertex && maskFragment);
            renderer.prepareShadowResources(*vertex.get<Resource::ShaderResource>(),
                                            *maskVertex.get<Resource::ShaderResource>(),
                                            *maskFragment.get<Resource::ShaderResource>());
            const auto plane = createLitPlane(renderer);
            const Resource::TextureResource alphaTex({}, 2, 1, {255, 0, 0, 127, 255, 0, 0, 255});
            MaterialDesc mask{renderer.createTexture(alphaTex)};
            mask.alphaMode = AlphaMode::Mask;
            mask.alphaCutoff = 0.5f;
            mask.baseAlpha = 0.5f;
            std::array caster{DrawItem{plane, renderer.createMaterial(mask), glm::translate(glm::mat4(1), {0, 0, 0.3f})}};
            constexpr FrameExtent extent{128, 128};
            const auto left = size_t(64) * extent.width + 48;
            const auto right = size_t(64) * extent.width + 80;
            const auto main = captureHdr(renderer, controlledFrame(extent, caster));
            ASSERT_EQ(main.size(), size_t(extent.width) * extent.height);
            EXPECT_EQ(main[left], (std::array<float, 4>{0, 0, 0, 0}));
            EXPECT_EQ(main[right], (std::array<float, 4>{1, 0, 0, 1}));

            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            MaterialDesc white{renderer.createTexture(whiteTex)};
            white.shading = ShadingMode::Lambert;
            const std::array receiver{DrawItem{plane, renderer.createMaterial(white), glm::mat4(1)}};
            auto frame = controlledFrame(extent, receiver);
            frame.lighting = {{0, 0, -1}, {1, 1, 1}, 1.0f, 0.0f};
            ShadowSettings settings;
            settings.enabled = true;
            frame.shadow = makeShadowFrame(settings, frame.lighting.direction);
            frame.shadowDraws = caster;
            const auto shadow = captureHdr(renderer, frame);
            ASSERT_EQ(shadow.size(), main.size());
            EXPECT_NEAR(shadow[left][0], 1.0f, 0.005f);
            EXPECT_NEAR(shadow[right][0], 0.0f, 0.005f);
            mask.alphaMode = AlphaMode::Blend;
            caster[0].material = renderer.createMaterial(mask);
            const auto withoutBlendShadow = captureHdr(renderer, frame);
            ASSERT_EQ(withoutBlendShadow.size(), main.size());
            EXPECT_NEAR(withoutBlendShadow[right][0], 1.0f, 0.005f);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadowTest, AdaptiveShadowFitNormalBiasAndResolutionSwitchUnderValidation)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            auto& manager = Resource::ResourceManager::instance();
            const auto shadowVert =
                manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, "shaders/shadow.vert.spv");
            const auto shadowMaskVert = manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                               "shaders/shadow_mask.vert.spv");
            const auto shadowMaskFrag = manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                               "shaders/shadow_mask.frag.spv");
            ASSERT_TRUE(shadowVert && shadowMaskVert && shadowMaskFrag);
            renderer.prepareShadowResources(*shadowVert.get<Resource::ShaderResource>(),
                                            *shadowMaskVert.get<Resource::ShaderResource>(),
                                            *shadowMaskFrag.get<Resource::ShaderResource>());
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);

            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const auto white = renderer.createTexture(whiteTex);
            const auto plane = createLitPlane(renderer);
            MaterialDesc lambertDesc{white};
            lambertDesc.shading = ShadingMode::Lambert;
            lambertDesc.doubleSided = true;
            const auto mat = renderer.createMaterial(lambertDesc);

            // 1. 大范围偏移场景：在 (25, 0, 0) 处放置投射体与接收面（超出固定 {0,0,0}, halfExtent{6,6}）。
            constexpr FrameExtent extent{64, 64};
            constexpr size_t center = 32u * 64u + 32u;
            const auto offCenterProj = [&] {
                auto p = glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 30.0f);
                p[1][1] *= -1.0f;
                return CameraMatrices{
                    glm::lookAtRH(glm::vec3(25.0f, 0.0f, 3.0f), glm::vec3(25.0f, 0.0f, 0.0f), glm::vec3(0, 1, 0)), p};
            }();
            const std::array offsetReceivers{
                DrawItem{plane, mat, glm::translate(glm::mat4(1.0f), {25.0f, 0.0f, 0.0f})},
            };
            const std::array offsetCasters{
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {25.0f, 0.0f, 1.0f}) *
                             glm::scale(glm::mat4(1.0f), {0.4f, 0.4f, 1.0f})},
            };
            const Lighting light{{0.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 1.0f, 0.0f};
            ShadowSettings fixedSettings;
            fixedSettings.enabled = true;
            FrameInput fixedInput{extent, offCenterProj, offsetReceivers, light,
                                  makeShadowFrame(fixedSettings, light.direction), offsetCasters};
            const auto hdrFixed = captureHdr(renderer, fixedInput);
            ASSERT_GT(hdrFixed.size(), center);
            EXPECT_GT(hdrFixed[center][0], 0.9f);  // 固定范围漏失阴影，保持全亮

            ShadowSettings fitSettings = fixedSettings;
            fitSettings.fitToBounds = true;
            fitSettings.resolution = 2048u;
            const Math::Aabb casterBounds{{24.0f, -1.0f, 0.0f}, {26.0f, 1.0f, 1.0f}};
            FrameInput fitInput{extent, offCenterProj, offsetReceivers, light,
                                makeShadowFrameForBounds(fitSettings, light.direction, casterBounds), offsetCasters};
            const auto hdrFitted = captureHdr(renderer, fitInput);
            ASSERT_GT(hdrFitted.size(), center);
            EXPECT_LT(hdrFitted[center][0], 0.1f);  // 自适应拟合精准覆盖并遮挡

            // 2. 斜面自阴影（Shadow Acne）与 normalBias 修复：75 度倾斜正面受 +Z 光源斜照。
            const auto slopeModel = glm::rotate(glm::mat4(1.0f), glm::radians(75.0f), {0.0f, 1.0f, 0.0f}) *
                                    glm::scale(glm::mat4(1.0f), {3.0f, 3.0f, 1.0f});
            const std::array slopeDraw{DrawItem{plane, mat, slopeModel}};
            const Lighting slopeLight{{0.0f, 0.0f, -1.0f}, {1, 1, 1}, 1.0f, 0.0f};
            ShadowSettings acneSettings;
            acneSettings.enabled = true;
            acneSettings.halfExtent = {6.0f, 6.0f};
            acneSettings.nearPlane = 1.0f;
            acneSettings.farPlane = 9.0f;
            acneSettings.depthBias = 0.0f;
            acneSettings.normalBias = 0.0f;
            acneSettings.resolution = 512u;
            FrameInput acneInput{extent,
                                 controlledFrame(extent, slopeDraw).camera,
                                 slopeDraw,
                                 slopeLight,
                                 makeShadowFrame(acneSettings, slopeLight.direction),
                                 slopeDraw};
            const auto hdrAcne = captureHdr(renderer, acneInput);
            float minAcne = 1.0f, maxAcne = 0.0f;
            for (int y = 26; y <= 38; ++y)
                for (int x = 26; x <= 38; ++x)
                {
                    const float r = hdrAcne[size_t(y) * 64u + size_t(x)][0];
                    minAcne = std::min(minAcne, r);
                    maxAcne = std::max(maxAcne, r);
                }
            EXPECT_GT(maxAcne - minAcne, 0.05f);  // 零偏移斜面存在明显自阴影条纹

            acneSettings.normalBias = 0.05f;
            acneInput.shadow = makeShadowFrame(acneSettings, slopeLight.direction);
            const auto hdrClean = captureHdr(renderer, acneInput);
            float minClean = 1.0f, maxClean = 0.0f;
            for (int y = 26; y <= 38; ++y)
                for (int x = 26; x <= 38; ++x)
                {
                    const float r = hdrClean[size_t(y) * 64u + size_t(x)][0];
                    minClean = std::min(minClean, r);
                    maxClean = std::max(maxClean, r);
                }
            const float expectedDiffuse = std::cos(glm::radians(75.0f));
            EXPECT_NEAR(minClean, expectedDiffuse, 0.005f);
            EXPECT_NEAR(maxClean, minClean, 0.005f);  // normalBias 消除自阴影，表面光滑一致受光

            // 3. 在正式 offscreen drawSceneTarget 路径下连续切换阴影分辨率 1024 <-> 2048，验证重建安全与零 Validation 错误。
            for (const uint32_t res : {1024u, 2048u, 1024u})
            {
                fitSettings.resolution = res;
                fitInput.shadow = makeShadowFrameForBounds(fitSettings, light.direction, casterBounds);
                for (int k = 0; k < 2; ++k)
                {
                    window->pollEvents();
                    ASSERT_TRUE(renderer.beginUiFrame());
                    const auto output = renderer.prepareSceneTarget(extent);
                    renderer.imgui().endFrame();
                    renderer.drawSceneTarget(output, fitInput, {0, 0, 0, 1});
                }
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadowTest, CascadeBlendInterpolatesVisibilityAndPreservesZeroRatioHardSwitch)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            const auto shadow = Resource::ResourceManager::instance().hold<Resource::ShaderResource>(
                Resource::ResourceType::SHADER, "shaders/shadow.vert.spv");
            ASSERT_TRUE(shadow);
            renderer.prepareShadowResources(*shadow.get<Resource::ShaderResource>());

            const auto plane = createLitPlane(renderer);
            MaterialDesc desc{renderer.createTexture(Resource::TextureResource({}, 1, 1, {255, 255, 255, 255}))};
            desc.shading = ShadingMode::Lambert;
            const auto material = renderer.createMaterial(desc);
            const std::array receiver{DrawItem{plane, material, glm::mat4(1)}};
            const std::array caster{DrawItem{plane, material, glm::translate(glm::mat4(1), {0, 0, 0.3f})}};
            constexpr FrameExtent extent{64, 64};
            constexpr size_t center = 32u * extent.width + 32u;
            auto frame = controlledFrame(extent, receiver);
            frame.lighting = {{0, 0, -1}, {1, 1, 1}, 1.0f, 0.0f};
            frame.shadowDraws = caster;
            ShadowSettings settings;
            settings.enabled = true;
            settings.resolution = 512u;
            settings.maxDistance = 10.0f;
            frame.shadow = makeShadowFrame(settings, frame.lighting.direction);
            ASSERT_TRUE(frame.shadow);
            auto layerOne = frame.shadow->viewProjection;
            // 第一级联包含遮挡体，第二级联的光源近面裁掉遮挡体，两个级联均覆盖接收面。
            layerOne[2][2] = -1.0f;
            layerOne[3][2] = 0.2f;
            const auto pixelAt = [&](float viewDepth) {
                frame.camera.view[3][2] = -viewDepth;
                return captureHdr(renderer, frame).at(center)[0];
            };
            const float blocked = pixelAt(3.0f);
            const auto layerZero = frame.shadow->viewProjection;
            frame.shadow->viewProjection = layerOne;
            const float lit = pixelAt(3.0f);
            ASSERT_LT(blocked, 0.05f);
            ASSERT_GT(lit, 0.95f);

            frame.shadow->viewProjection = layerZero;
            frame.shadow->cascadeCount = 2;
            frame.shadow->cascadeViewProjections[1] = layerOne;
            frame.shadow->cascadeSplits = {4.0f, 10.0f, 0.0f, 0.0f};
            EXPECT_FLOAT_EQ(pixelAt(3.0f), blocked);
            EXPECT_FLOAT_EQ(pixelAt(4.0f), blocked);
            EXPECT_FLOAT_EQ(pixelAt(4.01f), lit);

            frame.shadow->cascadeBlendRatio = 0.5f;
            EXPECT_FLOAT_EQ(pixelAt(1.5f), blocked);
            EXPECT_FLOAT_EQ(pixelAt(2.0f), blocked);
            EXPECT_NEAR(pixelAt(2.5f), std::lerp(blocked, lit, 0.25f), 0.005f);
            EXPECT_NEAR(pixelAt(3.5f), std::lerp(blocked, lit, 0.75f), 0.005f);
            EXPECT_FLOAT_EQ(pixelAt(4.0f), lit);
            EXPECT_FLOAT_EQ(pixelAt(4.01f), lit);
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadowTest, CascadedShadowMapsCloseSharpnessFarCoverageAlphaMaskAndResizeUnderValidation)
    {
        auto window = createWindow();
        SceneAssets assets;
        {
            Renderer renderer(*window, RendererValidationMode::Required);
            renderer.prepareSceneResources(*assets.vertex, *assets.fragment);
            auto& manager = Resource::ResourceManager::instance();
            const auto shadowVert =
                manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER, "shaders/shadow.vert.spv");
            const auto shadowMaskVert = manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                               "shaders/shadow_mask.vert.spv");
            const auto shadowMaskFrag = manager.hold<Resource::ShaderResource>(Resource::ResourceType::SHADER,
                                                                               "shaders/shadow_mask.frag.spv");
            ASSERT_TRUE(shadowVert && shadowMaskVert && shadowMaskFrag);
            renderer.prepareShadowResources(*shadowVert.get<Resource::ShaderResource>(),
                                            *shadowMaskVert.get<Resource::ShaderResource>(),
                                            *shadowMaskFrag.get<Resource::ShaderResource>());
            renderer.prepareDisplayResources(*assets.displayVertex, *assets.displayFragment);

            const Resource::TextureResource whiteTex({}, 1, 1, {255, 255, 255, 255});
            const auto white = renderer.createTexture(whiteTex);
            const auto plane = createLitPlane(renderer);
            MaterialDesc lambertDesc{white};
            lambertDesc.shading = ShadingMode::Lambert;
            lambertDesc.doubleSided = true;
            const auto mat = renderer.createMaterial(lambertDesc);

            // Alpha Mask 贴图：左半透明(alpha=0)，右半不透明(alpha=255)。
            const Resource::TextureResource maskTex({}, 2, 1, {255, 255, 255, 0, 255, 255, 255, 255});
            MaterialDesc maskDesc{renderer.createTexture(maskTex)};
            maskDesc.shading = ShadingMode::Lambert;
            maskDesc.alphaMode = AlphaMode::Mask;
            maskDesc.alphaCutoff = 0.5f;
            maskDesc.doubleSided = true;
            const auto maskMat = renderer.createMaterial(maskDesc);

            constexpr FrameExtent extent{128, 128};
            auto proj = glm::perspectiveRH_ZO(glm::radians(45.0f), 1.0f, 0.1f, 100.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{
                glm::lookAtRH(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
                proj};
            const Lighting light{{0.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 1.0f, 0.0f};

            // 窄细近景投射体（宽度 0.08 在 z = -2.5，投影到 z = -3.0 接收面中心）+ 远景物体（在 z = -35.0 投影到 z = -36.0）。
            const std::array nearDraws{
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -3.0f}) *
                             glm::scale(glm::mat4(1.0f), {1.5f, 1.5f, 1.0f})},
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.5f}) *
                             glm::scale(glm::mat4(1.0f), {0.04f, 0.5f, 1.0f})},
            };

            const Math::Aabb sceneBounds{{-15.0f, -15.0f, -45.0f}, {15.0f, 15.0f, 0.0f}};
            ShadowSettings singleLarge;
            singleLarge.enabled = true;
            singleLarge.resolution = 512u;
            singleLarge.cascadeCount = 1u;
            singleLarge.maxDistance = 60.0f;
            singleLarge.normalBias = 0.0f;
            // 单级大视锥覆盖 60 米范围时单个纹素大，窄细遮挡体投影会被严重模糊削弱。
            const auto singleShadow =
                makeCascadedShadowFrame(singleLarge, light.direction, cam, 0.1f, 100.0f, sceneBounds);
            ShadowSettings csmSettings = singleLarge;
            csmSettings.cascadeCount = 3u;
            csmSettings.cascadeSplitLambda = 0.75f;
            const auto csmShadow =
                makeCascadedShadowFrame(csmSettings, light.direction, cam, 0.1f, 100.0f, sceneBounds);
            ASSERT_TRUE(singleShadow && csmShadow);
            ASSERT_LT(csmShadow->cascadeSplits[0], 3.0f + 5.0f);  // 确保第 0 级紧密包住近处 z=-3

            // 检查近景阴影对比：在接收面（避开窄投射体正面直视的位置——或者把窄投射体放在光路上，但相机略微偏视角？
            // Wait：此处 light={0,0,-1} 与视线方向相同！如果投射体在 z=-2.5、相机在原点，相机也会直接看到投射体本身！
            // 把光线斜向照射：方向 (-0.5, 0, -1)，投射体置于 (0.5, 0, -2.0) 让阴影斜投射到 (-0.0, 0, -3.0) 接收面中心，
            // 从而相机正对 (-0.0, 0, -3.0) 只看到接收面上的清晰阴影而不被投射体挡住视线！
            const Lighting angledLight{glm::normalize(glm::vec3(-0.5f, 0.0f, -1.0f)), {1.0f, 1.0f, 1.0f}, 1.0f, 0.0f};
            const std::array angledNearDraws{
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -3.0f}) *
                             glm::scale(glm::mat4(1.0f), {2.0f, 2.0f, 1.0f})},
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {0.5f, 0.0f, -2.0f}) *
                             glm::scale(glm::mat4(1.0f), {0.04f, 0.5f, 1.0f})},
            };
            const auto singleAngled =
                makeCascadedShadowFrame(singleLarge, angledLight.direction, cam, 0.1f, 100.0f, sceneBounds);
            const auto csmAngled =
                makeCascadedShadowFrame(csmSettings, angledLight.direction, cam, 0.1f, 100.0f, sceneBounds);

            constexpr size_t center = 64u * 128u + 64u;
            const auto hdrSingle = captureHdr(
                renderer, FrameInput{extent, cam, angledNearDraws, angledLight, singleAngled, angledNearDraws});
            const auto hdrCsm = captureHdr(
                renderer, FrameInput{extent, cam, angledNearDraws, angledLight, csmAngled, angledNearDraws});
            ASSERT_GT(hdrSingle.size(), center);
            ASSERT_GT(hdrCsm.size(), center);
            // 3 级联第 0 级分辨率密度远高于单级大范围，中心阴影遮挡明显更清晰更暗
            EXPECT_LT(hdrCsm[center][0], 0.1f);
            EXPECT_LT(hdrCsm[center][0] + 0.1f, hdrSingle[center][0]);

            // 验证远景（z = -36 接收面、z = -34 投射体，落在第 2 级联层内）正确采样高层级联投下阴影
            const std::array farDraws{
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -36.0f}) *
                             glm::scale(glm::mat4(1.0f), {10.0f, 10.0f, 1.0f})},
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {1.0f, 0.0f, -34.0f}) *
                             glm::scale(glm::mat4(1.0f), {1.0f, 1.0f, 1.0f})},
            };
            const auto hdrFarCsm =
                captureHdr(renderer, FrameInput{extent, cam, farDraws, angledLight, csmAngled, farDraws});
            EXPECT_LT(hdrFarCsm[center][0], 0.1f);

            // 验证 Alpha Mask 镂空在 3 级联下同样正确：左半透明（接收面受光），右半不透明（接收面被遮挡）
            const std::array maskCasters{
                DrawItem{plane, maskMat,
                         glm::translate(glm::mat4(1.0f), {0.5f, 0.0f, -2.0f}) *
                             glm::scale(glm::mat4(1.0f), {0.8f, 0.8f, 1.0f})},
            };
            const std::array maskReceivers{angledNearDraws[0]};
            const auto hdrMask = captureHdr(
                renderer, FrameInput{extent, cam, maskReceivers, angledLight, csmAngled, maskCasters});
            const size_t leftLit = 64u * 128u + 48u;
            const size_t rightDark = 64u * 128u + 80u;
            EXPECT_GT(hdrMask[leftLit][0], 0.5f);
            EXPECT_LT(hdrMask[rightDark][0], 0.1f);

            // 验证单级 <-> 3 级联切换及离屏目标尺寸变化在 drawSceneTarget 下零 Validation 错误
            for (const auto& [cascades, targetExt] :
                 {std::pair{1u, FrameExtent{96, 96}}, {3u, FrameExtent{96, 96}}, {3u, FrameExtent{160, 120}},
                  {1u, FrameExtent{160, 120}}})
            {
                csmSettings.cascadeCount = cascades;
                const auto frameShadow =
                    makeCascadedShadowFrame(csmSettings, angledLight.direction, cam, 0.1f, 100.0f, sceneBounds);
                window->pollEvents();
                ASSERT_TRUE(renderer.beginUiFrame());
                const auto output = renderer.prepareSceneTarget(targetExt);
                renderer.imgui().endFrame();
                renderer.drawSceneTarget(
                    output, FrameInput{targetExt, cam, angledNearDraws, angledLight, frameShadow, angledNearDraws},
                    {0, 0, 0, 1});
            }
        }
        expectCleanValidation();
    }

    TEST_F(VulkanShadowTest, ShadowPerLayerFrustumCullingSkipsOutOfFrustumCastersWithoutChangingLitOutput)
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
            const auto plane = renderer.createMesh(group, planeData.vertices, planeData.indices);
            const std::vector<uint8_t> whitePixels(4u * 4u * 4u, 255u);
            const auto white =
                renderer.createTexture(group, Resource::TextureResource(Resource::ResourceId{}, 4u, 4u, whitePixels));
            MaterialDesc lambert{white, {1.0f, 1.0f, 1.0f}};
            lambert.shading = ShadingMode::Lambert;
            lambert.doubleSided = true;
            const auto mat = renderer.createMaterial(group, lambert);
            releaseCpuAssets(assets);

            constexpr FrameExtent EXTENT{128, 128};
            glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 80.0f);
            proj[1][1] *= -1.0f;
            const CameraMatrices cam{
                glm::lookAtRH(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f, 0.0f, -2.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
                proj};

            const auto renderOffscreen = [&](const FrameInput& input, std::vector<uint8_t>* outPixels = nullptr) {
                for (int f = 0; f < 2; ++f)
                {
                    window->pollEvents();
                    EXPECT_TRUE(renderer.beginUiFrame().has_value());
                    const auto out = renderer.prepareSceneTarget(EXTENT);
                    renderer.imgui().endFrame();
                    renderer.drawSceneTarget(out, input, {0.0f, 0.0f, 0.0f, 1.0f});
                }
                Detail::RendererReviewAccess::waitForFrames(renderer);
                if (outPixels)
                {
                    const auto captured = renderer.captureLastSceneViewport();
                    EXPECT_TRUE(captured.has_value());
                    if (captured.has_value())
                        *outPixels = captured->rgba8;
                }
                return renderer.lastViewportStats();
            };

            // 1. 聚光灯逐层裁剪：锥外 2 个实体被跳过，保留锥内遮挡物与接收面，渲染像素与不含锥外实体一致。
            Lighting spotLighting;
            spotLighting.intensity = 0.0f;
            spotLighting.ambient = 0.05f;
            LocalLight spot;
            spot.type = LocalLightType::Spot;
            spot.enabled = true;
            spot.castShadow = true;
            spot.position = {0.0f, 0.0f, 4.0f};
            spot.direction = {0.0f, 0.0f, -1.0f};
            spot.range = 10.0f;
            spot.intensity = 16.0f;
            spot.innerConeAngle = glm::radians(25.0f);
            spot.outerConeAngle = glm::radians(35.0f);
            spotLighting.localLights = {spot};

            const std::array spotBaseDraws{
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.0f}) *
                             glm::scale(glm::mat4(1.0f), {2.0f, 2.0f, 1.0f})},
                DrawItem{plane, mat,
                         glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.0f}) *
                             glm::scale(glm::mat4(1.0f), {0.35f, 0.35f, 1.0f})},
            };
            const std::array spotCastersWithOutside{
                spotBaseDraws[0],
                spotBaseDraws[1],
                DrawItem{plane, mat, glm::translate(glm::mat4(1.0f), {40.0f, 0.0f, 0.0f})},
                DrawItem{plane, mat, glm::translate(glm::mat4(1.0f), {-40.0f, 0.0f, 0.0f})},
            };

            std::vector<uint8_t> baselinePixels;
            FrameInput spotBaseline{EXTENT, cam, spotBaseDraws, spotLighting};
            spotBaseline.shadowDraws = spotBaseDraws;
            spotBaseline.display.toneMapping = ToneMappingMode::Off;
            const auto spotBaseStats = renderOffscreen(spotBaseline, &baselinePixels);
            EXPECT_EQ(spotBaseStats.shadowDrawCount, 2u);

            std::vector<uint8_t> culledPixels;
            FrameInput spotCulled{EXTENT, cam, spotBaseDraws, spotLighting};
            spotCulled.shadowDraws = spotCastersWithOutside;
            spotCulled.display.toneMapping = ToneMappingMode::Off;
            const auto spotCulledStats = renderOffscreen(spotCulled, &culledPixels);
            EXPECT_EQ(spotCulledStats.shadowDrawCount, 2u);
            EXPECT_EQ(spotCulledStats.shadowDrawCallCount, 1u);
            EXPECT_EQ(baselinePixels, culledPixels);

            // 2. 方向光 CSM 逐级联裁剪：近处级联与远处级联各自跳过本层视锥外投射物。
            Lighting dirLighting;
            dirLighting.direction = glm::normalize(glm::vec3(0.15f, -0.35f, -0.92f));
            dirLighting.intensity = 2.5f;
            dirLighting.ambient = 0.05f;
            ShadowSettings csmSettings;
            csmSettings.enabled = true;
            csmSettings.cascadeCount = 3u;
            csmSettings.resolution = 512u;
            csmSettings.maxDistance = 50.0f;
            const Math::Aabb sceneBounds{{-12.0f, -4.0f, -45.0f}, {12.0f, 4.0f, 2.0f}};
            const auto csmFrame =
                makeCascadedShadowFrame(csmSettings, dirLighting.direction, cam, 0.1f, 80.0f, sceneBounds);
            ASSERT_TRUE(csmFrame.has_value());

            const std::array csmCasters{
                spotBaseDraws[0],
                spotBaseDraws[1],
                DrawItem{plane, mat, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -35.0f})},
                DrawItem{plane, mat, glm::translate(glm::mat4(1.0f), {500.0f, 0.0f, 0.0f})},
            };
            FrameInput csmBase{EXTENT, cam, spotBaseDraws, dirLighting, csmFrame,
                               std::span<const DrawItem>(spotBaseDraws)};
            csmBase.display.toneMapping = ToneMappingMode::Off;
            std::vector<uint8_t> csmBasePixels;
            (void)renderOffscreen(csmBase, &csmBasePixels);

            FrameInput csmCulled{EXTENT, cam, spotBaseDraws, dirLighting, csmFrame, csmCasters};
            csmCulled.display.toneMapping = ToneMappingMode::Off;
            std::vector<uint8_t> csmCulledPixels;
            const auto csmStats = renderOffscreen(csmCulled, &csmCulledPixels);
            // 总投射物 4 项 × 3 级联 = 12；远离级联的 x=500 在全部 3 层被剔除，z=-35 在近级联被剔除。
            EXPECT_LT(csmStats.shadowDrawCount, static_cast<uint32_t>(csmCasters.size() * csmSettings.cascadeCount));
            EXPECT_GT(csmStats.shadowDrawCount, 0u);
            EXPECT_EQ(csmBasePixels, csmCulledPixels);
        }
        expectCleanValidation();
    }
}  // namespace
