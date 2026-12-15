#include "editor_test_fixture.h"

#include "runtime/render/detail/renderer_review.h"
#include "runtime/scene/scene_file.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Test;
    namespace fs = std::filesystem;

    Render::ShadowSettings makeOppositeShadowsA()
    {
        Render::ShadowSettings s;
        s.enabled = true;
        s.center = {0.0f, 0.0f, 0.0f};
        s.halfExtent = {14.0f, 14.0f};
        s.nearPlane = 0.25f;
        s.farPlane = 60.0f;
        s.depthBias = 0.0045f;
        s.resolution = 2048;
        s.normalBias = 0.028f;
        s.fitToBounds = true;
        s.cascadeCount = 3;
        s.cascadeSplitLambda = 0.72f;
        s.maxDistance = 42.0f;
        s.cascadeBlendRatio = 0.25f;
        s.spotShadowResolution = 1024;
        s.spotShadowDepthBias = 0.002f;
        s.spotShadowNormalBias = 0.035f;
        return s;
    }

    Render::ShadowSettings makeOppositeShadowsB()
    {
        Render::ShadowSettings s;
        s.enabled = false;
        s.center = {1.5f, -0.5f, 0.5f};
        s.halfExtent = {6.0f, 6.0f};
        s.nearPlane = 0.5f;
        s.farPlane = 24.0f;
        s.depthBias = 0.0012f;
        s.resolution = 512;
        s.normalBias = 0.005f;
        s.fitToBounds = false;
        s.cascadeCount = 1;
        s.cascadeSplitLambda = 0.45f;
        s.maxDistance = 12.0f;
        s.cascadeBlendRatio = 0.0f;
        s.spotShadowResolution = 256;
        s.spotShadowDepthBias = 0.0005f;
        s.spotShadowNormalBias = 0.005f;
        return s;
    }

    std::vector<uint8_t> captureScenePixels(Editor::EditorApp& app)
    {
        const auto extent = app.sceneOutput().extent();
        if (extent.width == 0 || extent.height == 0)
            return {};
        std::vector<uint8_t> pixels;
        Render::Detail::RendererReviewAccess::withSceneOutput(
            app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                pixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
            });
        return pixels;
    }

    VkExtent2D captureShadowExtent(Editor::EditorApp& app, VkImage* imageHandleOut = nullptr)
    {
        VkExtent2D extent{};
        Render::Detail::RendererReviewAccess::withShadowOutput(
            app.renderer(), app.sceneOutput(), [&](const auto&, const auto& image) {
                extent = image.extent();
                if (imageHandleOut)
                    *imageHandleOut = image.handle();
            });
        return extent;
    }

    size_t countDifferentPixels(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b)
    {
        size_t diff = 0;
        const size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i + 3 < n; i += 4)
        {
            if (std::abs(int(a[i]) - int(b[i])) > 2 || std::abs(int(a[i + 1]) - int(b[i + 1])) > 2 ||
                std::abs(int(a[i + 2]) - int(b[i + 2])) > 2)
            {
                ++diff;
            }
        }
        return diff;
    }

    class EditorRenderSettingsPersistenceTest : public EditorAppTest
    {
    protected:
        void prepareOppositeScenes(const Render::ShadowSettings& shadowsA, const Render::ShadowSettings& shadowsB)
        {
            copyShowcaseModels();
            fs::create_directories(sandbox_ / "review");
            auto io = FileIO::createPlatformFileIO();
            auto base = Scene::readScene(*io, "assets/scenes/pbr-showcase.json");
            ASSERT_FALSE(base.entities.empty());

            auto sceneA = base;
            sceneA.shadows = shadowsA;
            sceneA.iblEnabled = true;
            sceneA.fxaaEnabled = true;
            Scene::writeScene(*io, "assets/scenes/render_settings_a.json", sceneA);

            auto sceneB = base;
            sceneB.shadows = shadowsB;
            sceneB.iblEnabled = false;
            sceneB.fxaaEnabled = false;
            Scene::writeScene(*io, "assets/scenes/render_settings_b.json", sceneB);
        }
    };

    TEST_F(EditorRenderSettingsPersistenceTest, OppositeRenderSettingsScenesTakeEffectOnFirstFrame)
    {
        const auto shadowsA = makeOppositeShadowsA();
        const auto shadowsB = makeOppositeShadowsB();
        prepareOppositeScenes(shadowsA, shadowsB);

        std::vector<uint8_t> pixelsA;
        std::vector<uint8_t> pixelsB;

        {
            Editor::EditorApp app(options(false, 1280, 720), userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool checkedFrame1 = false;
            bool checkedFirstRender = false;

            app.run({[&](auto& session) { editor.initialize(session, "assets/scenes/render_settings_a.json"); },
                     [&](auto& session, const auto&) {
                         ++frame;
                         if (frame == 1)
                         {
                             EXPECT_EQ(session.scene().shadows(), shadowsA);
                             EXPECT_TRUE(session.scene().iblEnabled());
                             EXPECT_TRUE(session.scene().fxaaEnabled());
                             EXPECT_EQ(session.shadowSettings(), shadowsA);
                             EXPECT_TRUE(session.iblEnabled());
                             EXPECT_TRUE(session.fxaaEnabled());
                             EXPECT_FALSE(editor.controller().isDirty());
                             EXPECT_FALSE(editor.controller().canUndo());
                             checkedFrame1 = true;
                         }
                         const auto stats = session.viewportStats();
                         const auto extent = session.sceneOutput().extent();
                         if (stats.hasCompletedSample && extent.width > 0 && extent.height > 0)
                         {
                             EXPECT_LE(frame, 4);
                             EXPECT_TRUE(session.sceneOutput().fxaaEnabled());
                             EXPECT_GT(stats.shadowDrawCount, 0u);
                             const auto shadowExtent = captureShadowExtent(session);
                             EXPECT_EQ(shadowExtent.width, shadowsA.resolution);
                             EXPECT_EQ(shadowExtent.height, shadowsA.resolution);
                             pixelsA = captureScenePixels(session);
                             EXPECT_FALSE(pixelsA.empty());
                             EXPECT_TRUE(editor.exportScreenshot(session, "review/render-settings-a.png"));
                             checkedFirstRender = true;
                             session.requestExit();
                         }
                     },
                     [&](auto& session) { editor.ui(session); },
                     [&](auto& session) { editor.controller().cancelInteraction(session); },
                     [&](auto& session, auto extent, const auto& input) { editor.input(session, extent, input); },
                     [&](auto& session) { editor.layout(session); },
                     [&](auto& session) { editor.controller().requestClose(session); }});

            EXPECT_TRUE(checkedFrame1);
            EXPECT_TRUE(checkedFirstRender);
        }

        {
            Editor::EditorApp app(options(false, 1280, 720), userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool checkedFrame1 = false;
            bool checkedFirstRender = false;

            app.run({[&](auto& session) { editor.initialize(session, "assets/scenes/render_settings_b.json"); },
                     [&](auto& session, const auto&) {
                         ++frame;
                         if (frame == 1)
                         {
                             EXPECT_EQ(session.scene().shadows(), shadowsB);
                             EXPECT_FALSE(session.scene().iblEnabled());
                             EXPECT_FALSE(session.scene().fxaaEnabled());
                             EXPECT_EQ(session.shadowSettings(), shadowsB);
                             EXPECT_FALSE(session.iblEnabled());
                             EXPECT_FALSE(session.fxaaEnabled());
                             EXPECT_FALSE(editor.controller().isDirty());
                             EXPECT_FALSE(editor.controller().canUndo());
                             checkedFrame1 = true;
                         }
                         const auto stats = session.viewportStats();
                         const auto extent = session.sceneOutput().extent();
                         if (stats.hasCompletedSample && extent.width > 0 && extent.height > 0)
                         {
                             EXPECT_LE(frame, 4);
                             EXPECT_FALSE(session.sceneOutput().fxaaEnabled());
                             EXPECT_EQ(stats.shadowDrawCount, 0u);
                             pixelsB = captureScenePixels(session);
                             EXPECT_FALSE(pixelsB.empty());
                             EXPECT_TRUE(editor.exportScreenshot(session, "review/render-settings-b.png"));
                             checkedFirstRender = true;
                             session.requestExit();
                         }
                     },
                     [&](auto& session) { editor.ui(session); },
                     [&](auto& session) { editor.controller().cancelInteraction(session); },
                     [&](auto& session, auto extent, const auto& input) { editor.input(session, extent, input); },
                     [&](auto& session) { editor.layout(session); },
                     [&](auto& session) { editor.controller().requestClose(session); }});

            EXPECT_TRUE(checkedFrame1);
            EXPECT_TRUE(checkedFirstRender);
        }

        EXPECT_EQ(pixelsA.size(), pixelsB.size());
        EXPECT_GT(countDifferentPixels(pixelsA, pixelsB), 500u);
        EXPECT_TRUE(fs::is_regular_file(sandbox_ / "review/render-settings-a.png"));
        EXPECT_TRUE(fs::is_regular_file(sandbox_ / "review/render-settings-b.png"));
        cleanValidation();
    }

    TEST_F(EditorRenderSettingsPersistenceTest, RealWindowTargetRecreationUndoBackToSavedAndRestart)
    {
        const auto shadowsA = makeOppositeShadowsA();
        const auto shadowsB = makeOppositeShadowsB();
        prepareOppositeScenes(shadowsA, shadowsB);

        auto shadowsMid1 = shadowsB;
        shadowsMid1.enabled = true;
        shadowsMid1.depthBias = 0.0020f;
        shadowsMid1.maxDistance = 20.0f;

        auto shadowsMid2 = shadowsMid1;
        shadowsMid2.enabled = true;
        shadowsMid2.depthBias = 0.0032f;
        shadowsMid2.maxDistance = 28.0f;

        std::vector<uint8_t> editedPixels;
        std::vector<uint8_t> reopenedPixels;

        {
            Editor::EditorApp app(options(true, 1280, 720), userConfigDir());
            Editor::EditorView editor;
            int step = 0;
            int waitFrames = 0;
            bool done = false;
            VkImage lowShadowHandle = VK_NULL_HANDLE;
            std::vector<uint8_t> initialPixels;

            app.run({[&](auto& session) { editor.initialize(session, "assets/scenes/render_settings_b.json"); },
                     [&](auto& session, const auto&) {
                         switch (step)
                         {
                             case 0: {
                                 const auto stats = session.viewportStats();
                                 const auto extent = session.sceneOutput().extent();
                                 if (!stats.hasCompletedSample || extent.width == 0 || extent.height == 0)
                                     return;
                                 EXPECT_FALSE(session.sceneOutput().fxaaEnabled());
                                 EXPECT_EQ(stats.shadowDrawCount, 0u);
                                 initialPixels = captureScenePixels(session);
                                 EXPECT_FALSE(initialPixels.empty());
                                 WindowCapture::save(WindowCapture::capture(session.window()),
                                                     "review/render-settings-real-before.ppm");
                                 EXPECT_TRUE(editor.exportScreenshot(session, "review/render-settings-real-before.png"));

                                 // 1. 滑块事务编辑：开启阴影并连续调节参数，折叠为单步撤销历史。
                                 editor.controller().beginPanelTransaction(session, Editor::PanelTransactionKind::Shadows);
                                 EXPECT_TRUE(editor.controller().operations().setShadows(
                                     session.scene(), session.clearColor(), shadowsMid1));
                                 EXPECT_TRUE(editor.controller().operations().setShadows(
                                     session.scene(), session.clearColor(), shadowsMid2));
                                 editor.controller().commitPanelTransactions(session);
                                 EXPECT_TRUE(editor.controller().isDirty());
                                 EXPECT_TRUE(editor.controller().canUndo());
                                 waitFrames = 0;
                                 ++step;
                                 break;
                             }
                             case 1:
                                 if (++waitFrames < 4)
                                     return;
                                 EXPECT_GT(session.viewportStats().shadowDrawCount, 0u);
                                 {
                                     const auto lowExtent = captureShadowExtent(session, &lowShadowHandle);
                                     EXPECT_EQ(lowExtent.width, shadowsMid2.resolution);
                                     EXPECT_EQ(lowExtent.height, shadowsMid2.resolution);
                                     EXPECT_NE(lowShadowHandle, VK_NULL_HANDLE);
                                 }
                                 // 2. 切换高分辨率 2048 / 3 级联 / 点光源阴影 1024，触发阴影目标重建。
                                 ASSERT_TRUE(editor.controller().setShadows(session, shadowsA));
                                 waitFrames = 0;
                                 ++step;
                                 break;
                             case 2:
                                 if (++waitFrames < 4)
                                     return;
                                 EXPECT_GT(session.viewportStats().shadowDrawCount, 0u);
                                 {
                                     VkImage highShadowHandle = VK_NULL_HANDLE;
                                     const auto extent = captureShadowExtent(session, &highShadowHandle);
                                     EXPECT_EQ(extent.width, shadowsA.resolution);
                                     EXPECT_EQ(extent.height, shadowsA.resolution);
                                     EXPECT_NE(highShadowHandle, VK_NULL_HANDLE);
                                     EXPECT_NE(highShadowHandle, lowShadowHandle);
                                 }
                                 // 3. 开启 IBL 与 FXAA。
                                 ASSERT_TRUE(editor.controller().setIblEnabled(session, true));
                                 ASSERT_TRUE(editor.controller().setFxaaEnabled(session, true));
                                 waitFrames = 0;
                                 ++step;
                                 break;
                             case 3:
                                 if (++waitFrames < 4)
                                     return;
                                 EXPECT_TRUE(session.sceneOutput().fxaaEnabled());
                                 EXPECT_GT(session.viewportStats().shadowDrawCount, 0u);
                                 editedPixels = captureScenePixels(session);
                                 EXPECT_GT(countDifferentPixels(initialPixels, editedPixels), 500u);
                                 WindowCapture::save(WindowCapture::capture(session.window()),
                                                     "review/render-settings-real-after.ppm");
                                 EXPECT_TRUE(editor.exportScreenshot(session, "review/render-settings-real-after.png"));

                                 // 4. 连续撤销 4 步回到已保存干净状态，验证脏标记回到 false。
                                 EXPECT_TRUE(editor.controller().undo(session));
                                 EXPECT_FALSE(session.fxaaEnabled());
                                 EXPECT_TRUE(editor.controller().isDirty());

                                 EXPECT_TRUE(editor.controller().undo(session));
                                 EXPECT_FALSE(session.iblEnabled());
                                 EXPECT_TRUE(editor.controller().isDirty());

                                 EXPECT_TRUE(editor.controller().undo(session));
                                 EXPECT_EQ(session.shadowSettings(), shadowsMid2);
                                 EXPECT_TRUE(editor.controller().isDirty());

                                 EXPECT_TRUE(editor.controller().undo(session));
                                 EXPECT_EQ(session.shadowSettings(), shadowsB);
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 EXPECT_FALSE(editor.controller().canUndo());
                                 waitFrames = 0;
                                 ++step;
                                 break;
                             case 4:
                                 if (++waitFrames < 4)
                                     return;
                                 EXPECT_FALSE(session.sceneOutput().fxaaEnabled());
                                 EXPECT_EQ(session.viewportStats().shadowDrawCount, 0u);

                                 // 5. Redo 全部 4 步后保存到新文件，等待下一轮重启验证。
                                 for (int i = 0; i < 4; ++i)
                                     ASSERT_TRUE(editor.controller().redo(session));
                                 EXPECT_EQ(session.shadowSettings(), shadowsA);
                                 EXPECT_TRUE(session.iblEnabled());
                                 EXPECT_TRUE(session.fxaaEnabled());
                                 EXPECT_TRUE(editor.controller().isDirty());
                                 ASSERT_TRUE(editor.controller().save(session, "assets/scenes/render_settings_saved.json"));
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 EXPECT_TRUE(editor.controller().canUndo());
                                 done = true;
                                 session.requestExit();
                                 break;
                         }
                     },
                     [&](auto& session) { editor.ui(session); },
                     [&](auto& session) { editor.controller().cancelInteraction(session); },
                     [&](auto& session, auto extent, const auto& input) { editor.input(session, extent, input); },
                     [&](auto& session) { editor.layout(session); },
                     [&](auto& session) { editor.controller().requestClose(session); }});

            EXPECT_TRUE(done);
        }

        {
            Editor::EditorApp app(options(true, 1280, 720), userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool verified = false;

            app.run({[&](auto& session) { editor.initialize(session, "assets/scenes/render_settings_saved.json"); },
                     [&](auto& session, const auto&) {
                         ++frame;
                         if (frame == 1)
                         {
                             EXPECT_EQ(session.scene().shadows(), shadowsA);
                             EXPECT_TRUE(session.scene().iblEnabled());
                             EXPECT_TRUE(session.scene().fxaaEnabled());
                             EXPECT_FALSE(editor.controller().isDirty());
                             EXPECT_FALSE(editor.controller().canUndo());
                             EXPECT_FALSE(editor.controller().canRedo());
                         }
                         const auto stats = session.viewportStats();
                         const auto extent = session.sceneOutput().extent();
                         if (stats.hasCompletedSample && extent.width > 0 && extent.height > 0)
                         {
                             EXPECT_LE(frame, 4);
                             EXPECT_TRUE(session.sceneOutput().fxaaEnabled());
                             EXPECT_GT(stats.shadowDrawCount, 0u);
                             const auto shadowExtent = captureShadowExtent(session);
                             EXPECT_EQ(shadowExtent.width, shadowsA.resolution);
                             EXPECT_EQ(shadowExtent.height, shadowsA.resolution);
                             reopenedPixels = captureScenePixels(session);
                             EXPECT_EQ(reopenedPixels.size(), editedPixels.size());
                             EXPECT_LE(countDifferentPixels(reopenedPixels, editedPixels), 64u);
                             verified = true;
                             session.requestExit();
                         }
                     },
                     [&](auto& session) { editor.ui(session); },
                     [&](auto& session) { editor.controller().cancelInteraction(session); },
                     [&](auto& session, auto extent, const auto& input) { editor.input(session, extent, input); },
                     [&](auto& session) { editor.layout(session); },
                     [&](auto& session) { editor.controller().requestClose(session); }});

            EXPECT_TRUE(verified);
        }

        cleanValidation();
    }

    TEST_F(EditorRenderSettingsPersistenceTest, StudioUserCopyPersistsV15SettingsWithoutTouchingTemplate)
    {
        const fs::path deployedTemplate = appDir_ / "assets/templates/studio";
        ASSERT_TRUE(Editor::isValidStudioTemplate(deployedTemplate));

        const fs::path userStudio = sandbox_ / "Documents/Incubator/Studio";
        auto io = FileIO::createPlatformFileIO();
        ASSERT_EQ(Editor::ensureStudioProject(userStudio, deployedTemplate, io.get()).status,
                  Editor::StudioProjectStatus::CreatedFromTemplate);

        const auto templateBefore = Scene::readScene(*io, Utils::Utf8::toUtf8String(deployedTemplate / "scenes/studio.json"));
        const fs::path studioScenePath = userStudio / "scenes/studio.json";

        auto customShadows = makeOppositeShadowsA();
        customShadows.spotShadowResolution = 1024;
        customShadows.cascadeCount = 4;

        {
            auto cfg = options(false, 1280, 720);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(userStudio / "assets");
            Editor::EditorApp app(cfg, userConfigDir());
            Editor::EditorView editor;
            bool saved = false;

            app.run({[&](auto& session) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.startupScene = Utils::Utf8::toUtf8String(studioScenePath);
                         initCfg.projectRoot = userStudio;
                         initCfg.defaultStudioRoot = userStudio;
                         initCfg.studioTemplateRoot = deployedTemplate;
                         editor.initialize(session, initCfg);
                     },
                     [&](auto& session, const auto&) {
                         if (session.viewportStats().hasCompletedSample && session.sceneOutput().extent().width > 0)
                         {
                             ASSERT_TRUE(editor.controller().setShadows(session, customShadows));
                             ASSERT_TRUE(editor.controller().setIblEnabled(session, true));
                             ASSERT_TRUE(editor.controller().setFxaaEnabled(session, true));
                             ASSERT_TRUE(editor.controller().save(session));
                             EXPECT_FALSE(editor.controller().isDirty());
                             saved = true;
                             session.requestExit();
                         }
                     },
                     [&](auto& session) { editor.ui(session); },
                     [&](auto& session) { editor.controller().cancelInteraction(session); },
                     [&](auto& session, auto extent, const auto& input) { editor.input(session, extent, input); },
                     [&](auto& session) { editor.layout(session); },
                     [&](auto& session) { editor.controller().requestClose(session); }});

            EXPECT_TRUE(saved);
        }

        const auto templateAfter = Scene::readScene(*io, Utils::Utf8::toUtf8String(deployedTemplate / "scenes/studio.json"));
        EXPECT_EQ(templateAfter.shadows, templateBefore.shadows);
        EXPECT_EQ(templateAfter.iblEnabled, templateBefore.iblEnabled);
        EXPECT_EQ(templateAfter.fxaaEnabled, templateBefore.fxaaEnabled);

        {
            auto cfg = options(false, 1280, 720);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(userStudio / "assets");
            Editor::EditorApp app(cfg, userConfigDir());
            Editor::EditorView editor;
            bool verified = false;

            app.run({[&](auto& session) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.startupScene = Utils::Utf8::toUtf8String(studioScenePath);
                         initCfg.projectRoot = userStudio;
                         initCfg.defaultStudioRoot = userStudio;
                         initCfg.studioTemplateRoot = deployedTemplate;
                         editor.initialize(session, initCfg);
                     },
                     [&](auto& session, const auto&) {
                         if (session.viewportStats().hasCompletedSample && session.sceneOutput().extent().width > 0)
                         {
                             EXPECT_EQ(session.shadowSettings(), customShadows);
                             EXPECT_TRUE(session.iblEnabled());
                             EXPECT_TRUE(session.fxaaEnabled());
                             EXPECT_TRUE(session.sceneOutput().fxaaEnabled());
                             EXPECT_GT(session.viewportStats().shadowDrawCount, 0u);
                             const auto shadowExtent = captureShadowExtent(session);
                             EXPECT_EQ(shadowExtent.width, customShadows.resolution);
                             verified = true;
                             session.requestExit();
                         }
                     },
                     [&](auto& session) { editor.ui(session); },
                     [&](auto& session) { editor.controller().cancelInteraction(session); },
                     [&](auto& session, auto extent, const auto& input) { editor.input(session, extent, input); },
                     [&](auto& session) { editor.layout(session); },
                     [&](auto& session) { editor.controller().requestClose(session); }});

            EXPECT_TRUE(verified);
        }

        cleanValidation();
    }
}  // namespace
