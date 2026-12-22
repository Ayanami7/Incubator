#include "runtime/scene/scene_frame.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <utility>

#include "runtime/core/error/error.h"
#include "runtime/scene/scene.h"

namespace
{
    using namespace Incubator;

    template <class T>
    concept CanBorrowInput = requires(T&& frame) { std::forward<T>(frame).input(); };
    static_assert(CanBorrowInput<Scene::SceneFrame&>);
    static_assert(CanBorrowInput<const Scene::SceneFrame&>);
    static_assert(!CanBorrowInput<Scene::SceneFrame>);

    TEST(SceneFrameCpuTest, ZeroExtentSkipsExtraction)
    {
        Scene::Scene scene;
        scene.createEntity();
        for (const Render::FrameExtent extent : {Render::FrameExtent{0, 0}, {0, 600}, {800, 0}})
            EXPECT_FALSE(Scene::extractSceneFrame(scene, extent));
        EXPECT_TRUE(Scene::extractSceneFrame(scene, {800, 600}));
    }

    TEST(SceneFrameCpuTest, SpotShadowConfigurationIsIndependentOfDirectionalPreview)
    {
        Scene::Scene scene;
        Render::Lighting lighting;
        lighting.intensity = 0.0f;
        Render::LocalLight spot;
        spot.type = Render::LocalLightType::Spot;
        spot.castShadow = true;
        lighting.localLights = {spot};
        scene.setLighting(lighting);
        Render::ShadowSettings settings;
        settings.spotShadowResolution = 256u;
        settings.spotShadowDepthBias = 0.002f;
        settings.spotShadowNormalBias = 0.04f;
        const auto frame = Scene::extractSceneFrame(scene, {64, 64}, true, settings);
        ASSERT_TRUE(frame);
        EXPECT_FALSE(frame->shadow);
        EXPECT_TRUE(Render::hasActiveSpotShadow(frame->lighting));
        EXPECT_EQ(frame->input().spotShadowResolution, 256u);
        EXPECT_FLOAT_EQ(frame->input().spotShadowDepthBias, 0.002f);
        EXPECT_FLOAT_EQ(frame->input().spotShadowNormalBias, 0.04f);
        EXPECT_TRUE(frame->shadowDraws.empty());
    }

    TEST(SceneFrameCpuTest, EmptyAndLogicalEntitiesProduceFreshEmptyLists)
    {
        Scene::Scene scene;
        const auto empty = Scene::extractSceneFrame(scene, {800, 600});
        ASSERT_TRUE(empty);
        EXPECT_TRUE(empty->draws.empty());
        EXPECT_FALSE(empty->shadow);
        EXPECT_TRUE(empty->shadowDraws.empty());
        EXPECT_TRUE(empty->input().shadowDraws.empty());
        const auto visible = scene.createEntity();
        const auto hidden = scene.createEntity({}, Scene::Transform{}, false);
        const auto destroyed = scene.createEntity();
        ASSERT_TRUE(scene.destroyEntity(destroyed));
        const std::array selected{visible, destroyed, hidden, visible, Scene::EntityId{}};
        auto logical = Scene::extractSceneFrame(scene, {800, 600}, true, {}, false, selected);
        ASSERT_TRUE(logical);
        EXPECT_TRUE(logical->draws.empty());
        EXPECT_TRUE(logical->input().outlineDraws.empty());
        EXPECT_EQ(logical->input().extent, (Render::FrameExtent{800, 600}));
        EXPECT_EQ(logical->input().draws.data(), logical->draws.data());
        EXPECT_TRUE(scene.setVisible(visible, false));
        scene.clear();
        EXPECT_TRUE(Scene::extractSceneFrame(scene, {800, 600})->draws.empty());
        EXPECT_TRUE(empty->draws.empty());
        EXPECT_TRUE(logical->draws.empty());
    }

    TEST(SceneFrameCpuTest, CameraLightingAndExtentAreSnapshotValuesIndependentOfSceneLifetime)
    {
        const Render::FrameInput legacy{{800, 400}, {glm::mat4(1), glm::mat4(1)}, {}};
        const Scene::SceneFrame legacySnapshot{{800, 400}, {glm::mat4(1), glm::mat4(1)}, {}};
        EXPECT_EQ(legacy.lighting, Render::Lighting{});
        EXPECT_EQ(legacySnapshot.input().lighting, Render::Lighting{});
        const Render::Lighting lighting{{3, 0, -4}, {1, 0.5f, 0.25f}, 2, 0.2f};
        Scene::SceneFrame retained;
        {
            Scene::Scene scene;
            scene.setLighting(lighting);
            scene.setCamera(Scene::Camera({0, 0, 3}, {1, 0, 0, 0}, {glm::radians(90.0f), 0.1f, 10}));
            auto first = Scene::extractSceneFrame(scene, {800, 400});
            ASSERT_TRUE(first);
            EXPECT_NEAR(first->camera.projection[0][0], 0.5f, 0.00001f);
            EXPECT_FLOAT_EQ(first->camera.view[3][2], -3);
            scene.setLighting({{0, -2, 0}, {0.5f, 1, 0.25f}, 0, 0.7f});
            scene.setCamera(Scene::Camera({0, 0, 5}, {1, 0, 0, 0}, {glm::radians(90.0f), 1, 20}));
            const auto next = Scene::extractSceneFrame(scene, {400, 400});
            ASSERT_TRUE(next);
            EXPECT_EQ(first->lighting, lighting);
            EXPECT_EQ(first->input().lighting, lighting);
            EXPECT_EQ(next->lighting, scene.lighting());
            EXPECT_NE(first->lighting, next->lighting);
            EXPECT_NEAR(next->camera.projection[0][0], 1, 0.00001f);
            EXPECT_FLOAT_EQ(next->camera.view[3][2], -5);
            EXPECT_NE(first->camera.projection, next->camera.projection);
            EXPECT_NE(first->camera.view, next->camera.view);
            EXPECT_EQ(first->extent, (Render::FrameExtent{800, 400}));
            retained = *first;
            auto moved = std::move(*first);
            EXPECT_EQ(retained.input().camera.view, moved.input().camera.view);
            EXPECT_EQ(retained.input().camera.projection, moved.input().camera.projection);
            EXPECT_EQ(retained.input().lighting, lighting);
            EXPECT_EQ(moved.input().lighting, lighting);
            const auto borrowed = moved.input();
            moved.lighting.ambient = 0.9f;
            EXPECT_EQ(borrowed.lighting, lighting);
            EXPECT_EQ(retained.lighting, lighting);
        }
        EXPECT_EQ(retained.input().extent, (Render::FrameExtent{800, 400}));
        EXPECT_FLOAT_EQ(retained.input().camera.view[3][2], -3);
        EXPECT_TRUE(retained.input().draws.empty());
        EXPECT_EQ(retained.input().lighting, lighting);
    }

    TEST(SceneFrameCpuTest, ShadowProjectionMapsFixedWorldBoundsToDepthAndTextureCoordinates)
    {
        Render::ShadowSettings settings;
        settings.enabled = true;
        settings.center = {3, -2, 1};
        settings.halfExtent = {2, 3};
        settings.nearPlane = 1;
        settings.farPlane = 9;
        settings.depthBias = 0.002f;
        const auto shadow = Render::makeShadowFrame(settings, {0, 0, -4});
        ASSERT_TRUE(shadow);
        EXPECT_EQ(shadow->depthBias, settings.depthBias);
        const auto check = [&](glm::vec3 world, glm::vec3 expected) {
            const auto clip = shadow->viewProjection * glm::vec4(world, 1);
            EXPECT_FLOAT_EQ(clip.w, 1);
            const auto ndc = glm::vec3(clip) / clip.w;
            for (int axis = 0; axis < 3; ++axis)
                EXPECT_NEAR(ndc[axis], expected[axis], 0.00001f);
            const auto uv = glm::vec2(ndc) * 0.5f + 0.5f;
            EXPECT_NEAR(uv.x, expected.x * 0.5f + 0.5f, 0.00001f);
            EXPECT_NEAR(uv.y, expected.y * 0.5f + 0.5f, 0.00001f);
        };
        check(settings.center, {0, 0, 0.5f});
        check(settings.center + glm::vec3(2, 3, 4), {1, -1, 0});
        check(settings.center + glm::vec3(-2, -3, -4), {-1, 1, 1});
        check(settings.center + glm::vec3(4, 0, 0), {2, 0, 0.5f});
    }

    TEST(SceneFrameCpuTest, ShadowAxesAndScaledDirectionsProduceFiniteConsistentProjections)
    {
        Render::ShadowSettings settings;
        settings.enabled = true;
        const float maximum = std::numeric_limits<float>::max();
        for (const auto direction :
             std::array{glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0),
                        glm::vec3(0, 0, 1), glm::vec3(0, 0, -1), glm::vec3(0.00001f, 1, 0), glm::vec3(0, -1, 0.00001f),
                        glm::vec3(maximum, maximum, -maximum)})
        {
            const auto shadow = Render::makeShadowFrame(settings, direction);
            ASSERT_TRUE(shadow);
            const auto normalized = glm::vec3(glm::normalize(glm::dvec3(direction)));
            const auto unit = Render::makeShadowFrame(settings, normalized);
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                {
                    EXPECT_TRUE(std::isfinite(shadow->viewProjection[column][row]));
                    EXPECT_NEAR(shadow->viewProjection[column][row], unit->viewProjection[column][row], 0.00001f);
                }
            const auto halfDepth = (settings.farPlane - settings.nearPlane) * 0.5f;
            const auto near = shadow->viewProjection * glm::vec4(settings.center - normalized * halfDepth, 1);
            const auto far = shadow->viewProjection * glm::vec4(settings.center + normalized * halfDepth, 1);
            EXPECT_NEAR(near.z / near.w, 0, 0.00001f);
            EXPECT_NEAR(far.z / far.w, 1, 0.00001f);
        }
    }

    TEST(SceneFrameCpuTest, InvalidEnabledShadowSettingsReportConfigAndDisabledSettingsAreUnused)
    {
        const auto reject = [](Render::ShadowSettings settings, glm::vec3 direction = {0, 0, -1}) {
            settings.enabled = true;
            try
            {
                Render::makeShadowFrame(settings, direction);
                FAIL() << "Invalid shadow settings were accepted";
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::CONFIG);
                EXPECT_NE(error.message().find("Shadow"), std::string::npos);
            }
        };
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        Render::ShadowSettings invalid;
        invalid.center.y = inf;
        reject(invalid);
        invalid = {};
        invalid.halfExtent.x = 0;
        reject(invalid);
        invalid.halfExtent = {6, -1};
        reject(invalid);
        invalid.halfExtent = {nan, 6};
        reject(invalid);
        invalid = {};
        invalid.nearPlane = 0;
        reject(invalid);
        invalid.nearPlane = invalid.farPlane;
        reject(invalid);
        invalid = {};
        invalid.farPlane = inf;
        reject(invalid);
        invalid = {};
        invalid.depthBias = -0.01f;
        reject(invalid);
        invalid.depthBias = nan;
        reject(invalid);
        invalid = {};
        invalid.halfExtent.x = std::numeric_limits<float>::denorm_min();
        reject(invalid);
        reject({}, {0, 0, 0});
        reject({}, {nan, 0, -1});
        reject({}, {0, inf, -1});
        EXPECT_FALSE(Render::makeShadowFrame(invalid, {nan, 0, 0}));
        Scene::Scene scene;
        invalid.enabled = true;
        EXPECT_THROW(Scene::extractSceneFrame(scene, {800, 600}, true, invalid), Error::Exception);
        EXPECT_FALSE(Scene::extractSceneFrame(scene, {0, 600}, true, invalid));
    }

    TEST(SceneFrameCpuTest, ShadowSnapshotIsIndependentOfCameraAndLaterPreviewLightingChanges)
    {
        Scene::Scene scene;
        const Render::Lighting lighting{{0, -3, -4}, {1, 1, 1}, 1, 0.1f};
        scene.setLighting(lighting);
        Render::ShadowSettings settings;
        settings.enabled = true;
        const auto camera = scene.camera();
        auto frame = Scene::extractSceneFrame(scene, {800, 600}, true, settings);
        ASSERT_TRUE(frame && frame->shadow);
        EXPECT_EQ(scene.camera().position(), camera.position());
        EXPECT_EQ(scene.camera().rotation(), camera.rotation());
        EXPECT_EQ(scene.lighting(), lighting);
        EXPECT_TRUE(frame->shadowDraws.empty());
        scene.setCamera(Scene::Camera({5, 6, 7}));
        const auto movedCamera = Scene::extractSceneFrame(scene, {300, 900}, true, settings);
        EXPECT_EQ(frame->shadow->viewProjection, movedCamera->shadow->viewProjection);
        scene.setLighting({{0, 0, -1}, {1, 1, 1}, 1, 0.1f});
        settings.depthBias = 0;
        const auto changed = Scene::extractSceneFrame(scene, {300, 900}, true, settings);
        EXPECT_NE(frame->shadow->viewProjection, changed->shadow->viewProjection);
        const auto input = frame->input();
        frame->shadow->depthBias = 0.25f;
        EXPECT_EQ(input.shadow->depthBias, 0.001f);
        EXPECT_EQ(changed->shadow->depthBias, 0);
        EXPECT_EQ(input.lighting, lighting);
    }

    TEST(SceneFrameCpuTest, DisplaySettingsDefaultAndFrameSnapshotIsolation)
    {
        Scene::Scene scene;
        EXPECT_EQ(scene.display(), (Render::DisplaySettings{Render::ToneMappingMode::Reinhard, 0.0f}));

        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        for (const auto bad : std::array<Render::DisplaySettings, 4>{{{Render::ToneMappingMode::Reinhard, -8.1f},
                                                                      {Render::ToneMappingMode::Off, 8.1f},
                                                                      {Render::ToneMappingMode::Reinhard, nan},
                                                                      {Render::ToneMappingMode::Off, inf}}})
        {
            EXPECT_THROW(scene.setDisplay(bad), Error::Exception);
            EXPECT_EQ(scene.display(), (Render::DisplaySettings{Render::ToneMappingMode::Reinhard, 0.0f}));
        }

        const Render::DisplaySettings firstDisplay{Render::ToneMappingMode::Off, 2.25f};
        scene.setDisplay(firstDisplay);
        auto firstFrame = Scene::extractSceneFrame(scene, {320, 240});
        ASSERT_TRUE(firstFrame);
        EXPECT_EQ(firstFrame->display, firstDisplay);
        EXPECT_EQ(firstFrame->input().display, firstDisplay);

        const Render::DisplaySettings secondDisplay{Render::ToneMappingMode::Reinhard, -1.5f};
        scene.setDisplay(secondDisplay);
        auto secondFrame = Scene::extractSceneFrame(scene, {320, 240});
        ASSERT_TRUE(secondFrame);
        EXPECT_EQ(secondFrame->display, secondDisplay);
        EXPECT_EQ(secondFrame->input().display, secondDisplay);
        EXPECT_EQ(firstFrame->display, firstDisplay);
        EXPECT_EQ(firstFrame->input().display, firstDisplay);

        EXPECT_FALSE(scene.display().skyboxEnabled);
        EXPECT_FALSE(scene.display().bloomEnabled);
        EXPECT_FLOAT_EQ(scene.display().bloomThreshold, 1.0f);
        EXPECT_FLOAT_EQ(scene.display().bloomIntensity, 0.35f);

        for (const auto bad : std::array<Render::DisplaySettings, 8>{{
                 {static_cast<Render::ToneMappingMode>(3), 0.0f},
                 {Render::ToneMappingMode::AcesFilmic, 0.0f, false, true, -0.01f, 0.35f},
                 {Render::ToneMappingMode::AcesFilmic, 0.0f, false, true, nan, 0.35f},
                 {Render::ToneMappingMode::AcesFilmic, 0.0f, false, true, inf, 0.35f},
                 {Render::ToneMappingMode::AcesFilmic, 0.0f, false, true, 1.0f, -0.01f},
                 {Render::ToneMappingMode::AcesFilmic, 0.0f, false, true, 1.0f, 4.01f},
                 {Render::ToneMappingMode::AcesFilmic, 0.0f, false, true, 1.0f, nan},
                 {Render::ToneMappingMode::AcesFilmic, 0.0f, false, true, 1.0f, inf},
             }})
        {
            EXPECT_THROW(scene.setDisplay(bad), Error::Exception);
        }

        const Render::DisplaySettings thirdDisplay{Render::ToneMappingMode::AcesFilmic, 0.75f, true, true, 1.25f, 0.8f};
        scene.setDisplay(thirdDisplay);
        auto thirdFrame = Scene::extractSceneFrame(scene, {320, 240});
        ASSERT_TRUE(thirdFrame);
        EXPECT_EQ(thirdFrame->display, thirdDisplay);
        EXPECT_EQ(thirdFrame->input().display, thirdDisplay);
        EXPECT_EQ(secondFrame->display, secondDisplay);
    }

    TEST(SceneFrameCpuTest, ExtendedShadowSettingsValidationBoundsFittingTexelSnappingAndCsmStability)
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        const auto reject = [](Render::ShadowSettings settings) {
            settings.enabled = true;
            try
            {
                (void)Render::makeShadowFrame(settings, {0.0f, -1.0f, -1.0f});
                FAIL() << "Invalid extended shadow settings were accepted";
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::CONFIG);
            }
        };

        for (const uint32_t badRes : {0u, 256u, 1000u, 1536u, 8192u})
        {
            Render::ShadowSettings s;
            s.resolution = badRes;
            reject(s);
        }
        for (const float badBias : {-0.001f, nan, inf})
        {
            Render::ShadowSettings s;
            s.normalBias = badBias;
            reject(s);
        }
        for (const uint32_t badCascades : {0u, Render::MAX_SHADOW_CASCADES + 1u})
        {
            Render::ShadowSettings s;
            s.cascadeCount = badCascades;
            reject(s);
        }
        for (const float badLambda : {-0.1f, 1.1f, nan})
        {
            Render::ShadowSettings s;
            s.cascadeSplitLambda = badLambda;
            reject(s);
        }
        for (const float badDist : {0.0f, -5.0f, inf, nan})
        {
            Render::ShadowSettings s;
            s.maxDistance = badDist;
            reject(s);
        }

        // makeShadowFrameForBounds：任意偏移和尺寸生成有限矩阵，小于半个纹素平移下投影中心稳定，退化包围盒安全回退。
        Render::ShadowSettings fitSettings;
        fitSettings.enabled = true;
        fitSettings.resolution = 512u;
        fitSettings.normalBias = 0.02f;
        fitSettings.fitToBounds = true;
        const Math::Aabb farBox{{100.0f, -50.0f, 25.0f}, {116.0f, -34.0f, 41.0f}};
        const glm::vec3 lightDir{0.0f, 0.0f, -1.0f};
        const auto fittedBase = Render::makeShadowFrameForBounds(fitSettings, lightDir, farBox);
        ASSERT_TRUE(fittedBase);
        EXPECT_EQ(fittedBase->resolution, 512u);
        EXPECT_FLOAT_EQ(fittedBase->normalBias, 0.02f);
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                EXPECT_TRUE(std::isfinite(fittedBase->viewProjection[c][r]));

        const auto projCenter = farBox.min * 0.5f + farBox.max * 0.5f;
        const glm::vec4 baseCenterClip = fittedBase->viewProjection * glm::vec4(projCenter, 1.0f);
        EXPECT_NEAR(baseCenterClip.x / baseCenterClip.w, 0.0f, 0.01f);
        EXPECT_NEAR(baseCenterClip.y / baseCenterClip.w, 0.0f, 0.01f);

        // 光源 XY 平面（对 direction={0,0,-1} 即世界 X/Y）内移动 0.1 个纹素，投影矩阵应完全保持对齐不变。
        const double worldWidth = 16.0;
        const float subHalfTexelShift = float(0.1 * (worldWidth / 512.0));
        const Math::Aabb shiftedBox{farBox.min + glm::vec3(subHalfTexelShift, -subHalfTexelShift, 0.0f),
                                    farBox.max + glm::vec3(subHalfTexelShift, -subHalfTexelShift, 0.0f)};
        const auto fittedShifted = Render::makeShadowFrameForBounds(fitSettings, lightDir, shiftedBox);
        ASSERT_TRUE(fittedShifted);
        EXPECT_EQ(fittedShifted->viewProjection, fittedBase->viewProjection);

        // 退化点包围盒应安全回退至固定范围。
        const Math::Aabb pointBox{{5.0f, 5.0f, 5.0f}, {5.0f, 5.0f, 5.0f}};
        const auto fallbackFixed = Render::makeShadowFrame(fitSettings, lightDir);
        const auto fittedDegenerate = Render::makeShadowFrameForBounds(fitSettings, lightDir, pointBox);
        ASSERT_TRUE(fallbackFixed && fittedDegenerate);
        EXPECT_EQ(fittedDegenerate->viewProjection, fallbackFixed->viewProjection);

        // makeCascadedShadowFrame：1 级与 3 级生成严格单调递增切分深度，且相机纯旋转下各级联正交跨度（包围球半径）保持不变。
        Scene::Camera cam({2.0f, 3.0f, 8.0f}, glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                          {glm::radians(45.0f), 0.1f, 100.0f});
        const auto camMat0 = cam.matrices({1280, 720});
        cam.setRotation(glm::angleAxis(glm::radians(37.0f), glm::normalize(glm::vec3(0.3f, 1.0f, -0.2f))));
        const auto camMat1 = cam.matrices({1280, 720});

        for (const uint32_t cascades : {1u, 3u})
        {
            Render::ShadowSettings csm;
            csm.enabled = true;
            csm.resolution = 2048u;
            csm.cascadeCount = cascades;
            csm.cascadeSplitLambda = 0.65f;
            csm.maxDistance = 60.0f;

            const auto frame0 =
                Render::makeCascadedShadowFrame(csm, {-0.6f, -1.0f, -0.4f}, camMat0, 0.1f, 100.0f, farBox);
            const auto frame1 =
                Render::makeCascadedShadowFrame(csm, {-0.6f, -1.0f, -0.4f}, camMat1, 0.1f, 100.0f, farBox);
            ASSERT_TRUE(frame0 && frame1);
            EXPECT_EQ(frame0->cascadeCount, cascades);
            float prevSplit = 0.1f;
            for (uint32_t i = 0; i < cascades; ++i)
            {
                EXPECT_GT(frame0->cascadeSplits[i], prevSplit);
                EXPECT_LE(frame0->cascadeSplits[i], 60.0f + 1e-4f);
                prevSplit = frame0->cascadeSplits[i];
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 4; ++r)
                        EXPECT_TRUE(std::isfinite(frame0->cascadeViewProjections[i][c][r]));

                // 验证相机纯旋转前后各级正交半宽 1 / |column0.xyz| 保持相等（包围球半径稳定）。
                const float scale0 = glm::length(glm::vec3(frame0->cascadeViewProjections[i][0][0],
                                                           frame0->cascadeViewProjections[i][1][0],
                                                           frame0->cascadeViewProjections[i][2][0]));
                const float scale1 = glm::length(glm::vec3(frame1->cascadeViewProjections[i][0][0],
                                                           frame1->cascadeViewProjections[i][1][0],
                                                           frame1->cascadeViewProjections[i][2][0]));
                EXPECT_NEAR(scale0, scale1, 1e-5f);
            }
        }

        // extractSceneFrame 接入 cascadeCount = 3
        Scene::Scene scene;
        scene.setCamera(cam);
        Render::ShadowSettings sceneCsm;
        sceneCsm.enabled = true;
        sceneCsm.cascadeCount = 3u;
        const auto extractedCsm = Scene::extractSceneFrame(scene, {800, 600}, true, sceneCsm);
        ASSERT_TRUE(extractedCsm && extractedCsm->shadow);
        EXPECT_EQ(extractedCsm->shadow->cascadeCount, 3u);
    }

    TEST(SceneFrameCpuTest, LocalLightAndSceneLightingValidation)
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        constexpr float HALF_PI = 1.5707963267948966f;

        Render::LocalLight validPoint;
        validPoint.type = Render::LocalLightType::Point;
        validPoint.position = {1.5f, 3.0f, -2.0f};
        validPoint.color = {1.0f, 0.8f, 0.4f};
        validPoint.intensity = 12.0f;
        validPoint.range = 8.0f;
        EXPECT_TRUE(validPoint.valid());

        Render::LocalLight validSpot = validPoint;
        validSpot.type = Render::LocalLightType::Spot;
        validSpot.direction = {0.0f, -2.0f, -1.0f};
        validSpot.innerConeAngle = 0.25f;
        validSpot.outerConeAngle = 0.65f;
        EXPECT_TRUE(validSpot.valid());

        Scene::Scene scene;
        Render::Lighting customLighting;
        customLighting.localLights = {validPoint, validSpot};
        scene.setLighting(customLighting);
        EXPECT_EQ(scene.lighting(), customLighting);

        const auto frame = Scene::extractSceneFrame(scene, {320, 240});
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->lighting, customLighting);

        const auto expectRejected = [&](Render::LocalLight badLight) {
            EXPECT_FALSE(badLight.valid());
            Render::Lighting invalid;
            invalid.localLights = {badLight};
            EXPECT_FALSE(invalid.valid());
            EXPECT_THROW(scene.setLighting(invalid), Error::Exception);
            EXPECT_EQ(scene.lighting(), customLighting);
        };

        auto bad = validSpot;
        bad.type = static_cast<Render::LocalLightType>(7);
        expectRejected(bad);

        bad = validSpot;
        bad.direction = {0.0f, 0.0f, 0.0f};
        expectRejected(bad);

        bad = validSpot;
        bad.position.x = nan;
        expectRejected(bad);

        bad = validSpot;
        bad.color.r = 1.1f;
        expectRejected(bad);

        bad = validSpot;
        bad.intensity = -0.1f;
        expectRejected(bad);

        bad = validSpot;
        bad.range = 0.0f;
        expectRejected(bad);

        bad = validSpot;
        bad.range = -2.0f;
        expectRejected(bad);

        bad = validSpot;
        bad.innerConeAngle = -0.01f;
        expectRejected(bad);

        bad = validSpot;
        bad.innerConeAngle = 0.7f;
        bad.outerConeAngle = 0.6f;
        expectRejected(bad);

        bad = validSpot;
        bad.outerConeAngle = HALF_PI;
        expectRejected(bad);

        bad = validSpot;
        bad.intensity = inf;
        expectRejected(bad);

        Render::Lighting tooMany;
        tooMany.localLights.assign(Render::MAX_LOCAL_LIGHTS + 1u, validPoint);
        EXPECT_FALSE(tooMany.valid());
        EXPECT_THROW(scene.setLighting(tooMany), Error::Exception);
        EXPECT_EQ(scene.lighting(), customLighting);
    }

    TEST(SceneFrameCpuTest, ExtractSceneFrameOverloadReadsSceneShadowsAndIblEnabled)
    {
        Scene::Scene scene;
        Render::ShadowSettings customShadows;
        customShadows.enabled = true;
        customShadows.resolution = 2048u;
        customShadows.depthBias = 0.004f;
        customShadows.normalBias = 0.025f;
        customShadows.spotShadowResolution = 1024u;
        customShadows.spotShadowDepthBias = 0.003f;
        customShadows.spotShadowNormalBias = 0.05f;
        scene.setShadows(customShadows);
        scene.setIblEnabled(true);
        const auto id = scene.createEntity();

        const auto enabledFrame = Scene::extractSceneFrame(scene, {320, 240}, true, std::span(&id, 1));
        ASSERT_TRUE(enabledFrame);
        ASSERT_TRUE(enabledFrame->shadow.has_value());
        EXPECT_TRUE(enabledFrame->iblEnabled);
        EXPECT_EQ(enabledFrame->shadow->resolution, 2048u);
        EXPECT_FLOAT_EQ(enabledFrame->shadow->depthBias, 0.004f);
        EXPECT_FLOAT_EQ(enabledFrame->shadow->normalBias, 0.025f);
        EXPECT_EQ(enabledFrame->spotShadowResolution, 1024u);
        EXPECT_FLOAT_EQ(enabledFrame->spotShadowDepthBias, 0.003f);
        EXPECT_FLOAT_EQ(enabledFrame->spotShadowNormalBias, 0.05f);

        customShadows.enabled = false;
        scene.setShadows(customShadows);
        scene.setIblEnabled(false);
        const auto disabledFrame = Scene::extractSceneFrame(scene, {320, 240}, true);
        ASSERT_TRUE(disabledFrame);
        EXPECT_FALSE(disabledFrame->shadow.has_value());
        EXPECT_FALSE(disabledFrame->iblEnabled);
    }

    TEST(SceneFrameCpuTest, ComponentLightingFollowsHierarchyRotationMirrorAndNonUniformScale)
    {
        Scene::Scene scene;
        Render::Lighting global;
        global.direction = {0.2f, -1.0f, -0.3f};
        global.color = {0.9f, 0.95f, 1.0f};
        global.intensity = 2.0f;
        global.ambient = 0.25f;
        scene.setLighting(global);

        const glm::quat parentRot = glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0));
        const glm::quat childRot = glm::angleAxis(glm::radians(90.0f), glm::vec3(1, 0, 0));
        const auto root = scene.createEntity({}, Scene::Transform({1, 2, 3}, parentRot, {2.0f, -3.0f, 4.0f}), true, "Root");
        const auto lamp = scene.createEntity({}, Scene::Transform({0, 1, 2}, childRot, {-5.0f, 0.5f, 2.0f}), true, "Lamp");
        ASSERT_TRUE(scene.setParent(lamp, root));

        Scene::LightComponent spot;
        spot.type = Render::LocalLightType::Spot;
        spot.color = {1.0f, 0.5f, 0.25f};
        spot.intensity = 8.0f;
        spot.range = 15.0f;
        spot.castShadow = true;
        ASSERT_TRUE(scene.setLight(lamp, spot));

        // 根节点 worldRotation 不重复乘自身旋转；子节点按父乘子组合。
        const glm::dquat expectedRootRot = glm::normalize(glm::dquat(parentRot));
        const glm::dquat expectedLampRot = glm::normalize(expectedRootRot * glm::normalize(glm::dquat(childRot)));
        EXPECT_NEAR(std::abs(glm::dot(*scene.worldRotation(root), expectedRootRot)), 1.0, 1e-6);
        EXPECT_NEAR(std::abs(glm::dot(*scene.worldRotation(lamp), expectedLampRot)), 1.0, 1e-6);
        EXPECT_FALSE(scene.worldRotation({}));

        const auto extracted = Scene::extractSceneLighting(scene);
        EXPECT_EQ(extracted.direction, global.direction);
        EXPECT_EQ(extracted.color, global.color);
        EXPECT_EQ(extracted.intensity, global.intensity);
        EXPECT_EQ(extracted.ambient, global.ambient);
        ASSERT_EQ(extracted.localLights.size(), 1u);

        const auto& out = extracted.localLights.front();
        const glm::vec3 expectedPos((*scene.worldMatrix(lamp))[3]);
        const glm::vec3 expectedDir(glm::normalize(expectedLampRot * glm::dvec3(0.0, 0.0, -1.0)));
        EXPECT_TRUE(out.enabled);
        EXPECT_NEAR(glm::length(out.position - expectedPos), 0.0f, 1e-5f);
        // 镜像与非均匀缩放不翻转光轴，也不改变 range。
        EXPECT_NEAR(glm::length(out.direction - expectedDir), 0.0f, 1e-5f);
        EXPECT_FLOAT_EQ(out.range, 15.0f);
        EXPECT_EQ(out.color, spot.color);
        EXPECT_FLOAT_EQ(out.intensity, spot.intensity);
        EXPECT_TRUE(out.castShadow);

        // 修改 Scene 后已提取的光照副本不受影响。
        ASSERT_TRUE(scene.setTransform(lamp, Scene::Transform({9, 9, 9})));
        ASSERT_TRUE(scene.setVisible(lamp, false));
        EXPECT_NEAR(glm::length(extracted.localLights.front().position - expectedPos), 0.0f, 1e-5f);
        EXPECT_TRUE(extracted.localLights.front().enabled);

        const auto afterHide = Scene::extractSceneLighting(scene);
        ASSERT_EQ(afterHide.localLights.size(), 1u);
        EXPECT_FALSE(afterHide.localLights.front().enabled);
        EXPECT_TRUE(scene.lookup(lamp)->light->enabled);
    }

    TEST(SceneFrameCpuTest, ComponentLightingPreservesOrderVisibilityAndSpotShadowCandidates)
    {
        Scene::Scene scene;
        const auto addSpot = [&](float idIntensity, bool castShadow, bool componentEnabled, bool visible) {
            const auto id = scene.createEntity({}, Scene::Transform{}, visible, "Spot");
            Scene::LightComponent light;
            light.type = Render::LocalLightType::Spot;
            light.intensity = idIntensity;
            light.castShadow = castShadow;
            light.enabled = componentEnabled;
            EXPECT_TRUE(scene.setLight(id, light));
            return id;
        };
        const auto addPoint = [&](float idIntensity) {
            const auto id = scene.createEntity({}, Scene::Transform{}, true, "Point");
            Scene::LightComponent light;
            light.type = Render::LocalLightType::Point;
            light.intensity = idIntensity;
            light.castShadow = true;
            EXPECT_TRUE(scene.setLight(id, light));
            return id;
        };

        const auto s1 = addSpot(1.0f, true, true, true);
        (void)addPoint(100.0f);
        const auto filler = scene.createEntity({}, Scene::Transform{}, true, "Empty");
        const auto s2 = addSpot(2.0f, true, true, true);
        (void)addSpot(200.0f, true, false, true);  // 组件禁用
        const auto s3 = addSpot(3.0f, true, true, true);
        (void)addSpot(300.0f, false, true, true);  // 不投影
        (void)addSpot(400.0f, true, true, false);  // 实体隐藏
        const auto s4 = addSpot(4.0f, true, true, true);
        const auto s5 = addSpot(5.0f, true, true, true);

        const auto collectCasters = [](const Render::Lighting& lighting) {
            std::vector<float> intensities;
            for (const auto& light : lighting.localLights)
                if (Render::isSpotShadowCaster(light) && intensities.size() < Render::MAX_SPOT_SHADOWS)
                    intensities.push_back(light.intensity);
            return intensities;
        };

        auto lighting = Scene::extractSceneLighting(scene);
        EXPECT_EQ(lighting.localLights.size(), 9u);
        EXPECT_EQ(collectCasters(lighting), (std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f}));

        // 删除无关空实体不影响顺序；删除或禁用入选者后第 5 盏顺次递补。
        ASSERT_TRUE(scene.destroyEntity(filler));
        lighting = Scene::extractSceneLighting(scene);
        EXPECT_EQ(collectCasters(lighting), (std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f}));

        ASSERT_TRUE(scene.destroyEntity(s2));
        lighting = Scene::extractSceneLighting(scene);
        EXPECT_EQ(collectCasters(lighting), (std::vector<float>{1.0f, 3.0f, 4.0f, 5.0f}));

        auto s1Light = *scene.lookup(s1)->light;
        s1Light.enabled = false;
        ASSERT_TRUE(scene.setLight(s1, s1Light));
        lighting = Scene::extractSceneLighting(scene);
        EXPECT_EQ(collectCasters(lighting), (std::vector<float>{3.0f, 4.0f, 5.0f}));
        EXPECT_TRUE(scene.lookup(s1)->visible);
        (void)s3;
        (void)s4;
        (void)s5;
    }
}  // namespace
