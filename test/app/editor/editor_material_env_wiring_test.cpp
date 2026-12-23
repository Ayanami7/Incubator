#include "editor_test_fixture.h"

#include "app/editor/viewport/viewport_screenshot.h"
#include "support/hdr_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Resource;
    using namespace Incubator::Test;
    namespace fs = std::filesystem;
    namespace NativeIO = Incubator::FileIO;

    class EditorMaterialEnvWiringTest : public EditorAppTest
    {};

    TEST_F(EditorMaterialEnvWiringTest, AssetsListAndGridGeneratePreviewsAndReloadInvalidatesRelatedImages)
    {
        copyShowcaseModels();
        constexpr const char* directory = "models/avocado/gltf";
        constexpr const char* model = "models/avocado/gltf/avocado.gltf";
        constexpr const char* base = "models/avocado/gltf/avocado_basecolor.png";
        constexpr const char* broken = "models/avocado/gltf/y-broken.obj";
        constexpr const char* wide = "models/avocado/gltf/avocado_preview.png";
        std::ofstream("assets/models/avocado/gltf/y-broken.obj") << "invalid geometry";
        Editor::EditorView editor;
        Editor::EditorApp session(options(false, 1024, 768), userConfigDir());
        using enum Editor::AssetThumbnailState;
        int frame = 0;
        session.run({[&](auto& app) {
                         const std::vector<uint8_t> rgba(256u * 32u * 4u, 255u);
                         Editor::writeRgba8Png(app.fileIO(), "assets/models/avocado/gltf/avocado_preview.png",
                                               256, 32, rgba);
                         editor.initialize(app, "");
                         EXPECT_TRUE(editor.controller().browseDirectory(directory));
                     },
                     [&](auto&, const auto&) { ++frame; },
                     [&](auto& app) {
                         if (frame == 2)
                         {
                             // 为浮动 Assets 留出完整工具行和多列网格所需的宽度。
                             ImGui::SetWindowPos("Assets", {12, 12});
                             ImGui::SetWindowSize("Assets", {900, 650});
                         }
                         if (frame == 4)
                             activateWindowButton("Assets", "Grid");
                         if (frame == 13)
                             activateWindowButton("Assets", "Refresh");
                         const auto before = app.thumbnails().size();
                         editor.ui(app);
                         EXPECT_LE(app.thumbnails().size(), before + 1);
                         if (frame == 3)
                         {
                             EXPECT_EQ(app.thumbnails().find(model).state, Ready);
                             EXPECT_EQ(app.thumbnails().find(base).state, Ready);
                             EXPECT_EQ(app.thumbnails().find(wide).state, Missing);
                             EXPECT_EQ(editor.controller().cachedModels(), 0u);
                             EXPECT_TRUE(app.scene().entityCount() == 0);
                         }
                         if (frame == 10)
                         {
                             auto* window = ImGui::FindWindowByName("Assets");
                             ASSERT_NE(window, nullptr);
                             const auto* grid = ImGui::TableFindByID(window->GetID("##asset-grid"));
                             ASSERT_NE(grid, nullptr);
                             EXPECT_EQ(grid->LastFrameActive, ImGui::GetFrameCount());
                             EXPECT_EQ(app.thumbnails().find(broken).state, Failed);
                             const auto widePreview = app.thumbnails().find(wide);
                             EXPECT_EQ(widePreview.state, Ready);
                             EXPECT_EQ(widePreview.extent, (Render::FrameExtent{128, 16}));
                             EXPECT_TRUE(editor.controller().addModel(app, model));
                             EXPECT_TRUE(editor.controller().reloadAsset(app, model));
                             EXPECT_EQ(app.thumbnails().find(model).state, Missing);
                             EXPECT_EQ(app.thumbnails().find(base).state, Missing);
                             EXPECT_EQ(app.thumbnails().find(wide).textureId, widePreview.textureId);
                             EXPECT_EQ(app.thumbnails().find(broken).state, Failed);
                         }
                         if (frame == 12)
                         {
                             EXPECT_EQ(app.thumbnails().find(model).state, Ready);
                             EXPECT_EQ(app.thumbnails().find(base).state, Ready);
                         }
                         if (frame >= 15)
                         {
                             EXPECT_EQ(app.thumbnails().find(broken).state, Missing);
                             app.requestExit();
                         }
                     }});
        EXPECT_EQ(session.thumbnails().size(), 0u);
        cleanValidation();
    }

    TEST_F(EditorMaterialEnvWiringTest, EntityShadingComboSwitchPbrUndoRedoFailureCacheAndScreenshotUnderValidation)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            Scene::EntityId avocadoId{}, teapotId{}, unlitId{};
            int frame = 0, step = 0;
            bool done = false;
            size_t initialCached = 0, afterPbrCached = 0;
            auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());

            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/mixed.json");
                     EditorTest::setSharedEditorScene(app, editor, false);
                     avocadoId = editor.controller().selected();
                     // 添加 Utah Teapot 并排展示。
                     editor.controller().selectModel(true);
                     teapotId = editor.controller().createEntity(app);
                     app.scene().setTransform(teapotId,
                                              Scene::Transform({0.25f, 0.0f, 0.0f}, {1, 0, 0, 0}, {0.1f, 0.1f, 0.1f}));
                     // 将 minimal_gltf 的 bin 拷贝到相对位置供 unlit.gltf 引用。
                     std::filesystem::create_directories("assets/models/minimal_gltf/geometry");
                     std::filesystem::copy_file(
                         Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "models/minimal_gltf/geometry/mesh.bin",
                         "assets/models/minimal_gltf/geometry/mesh.bin",
                         std::filesystem::copy_options::overwrite_existing);
                     const auto binSize = std::filesystem::file_size("assets/models/minimal_gltf/geometry/mesh.bin");
                     // 添加自带 KHR_materials_unlit 的测试 glTF，验证资产自带 unlit 材质优先级。
                     const std::string unlitGltf = fmt::format(R"({{
  "asset": {{ "version": "2.0" }},
  "extensionsUsed": ["KHR_materials_unlit"],
  "extensionsRequired": ["KHR_materials_unlit"],
  "buffers": [{{ "uri": "../minimal_gltf/geometry/mesh.bin", "byteLength": {} }}],
  "bufferViews": [
    {{ "buffer": 0, "byteOffset": 0, "byteLength": 48 }},
    {{ "buffer": 0, "byteOffset": 80, "byteLength": 12 }}
  ],
  "accessors": [
    {{ "bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3" }},
    {{ "bufferView": 1, "componentType": 5123, "count": 6, "type": "SCALAR" }}
  ],
  "materials": [{{
    "pbrMetallicRoughness": {{ "baseColorFactor": [0.9, 0.2, 0.2, 1.0] }},
    "extensions": {{ "KHR_materials_unlit": {{}} }}
  }}],
  "meshes": [{{ "primitives": [{{ "attributes": {{ "POSITION": 0 }}, "indices": 1, "material": 0 }}] }}],
  "nodes": [{{ "mesh": 0 }}],
  "scenes": [{{ "nodes": [0] }}],
  "scene": 0
}})", binSize);
                     std::filesystem::create_directories("assets/models/test_unlit");
                     {
                         std::ofstream out("assets/models/test_unlit/unlit.gltf", std::ios::binary);
                         out << unlitGltf;
                     }
                     ASSERT_TRUE(editor.controller().addModel(app, "models/test_unlit/unlit.gltf",
                                                 Scene::Transform({-0.35f, 0.0f, 0.0f}, {1, 0, 0, 0}, {0.2f, 0.2f, 0.2f})));
                     unlitId = editor.controller().selected();
                     editor.controller().select(app, avocadoId);
                     initialCached = editor.controller().cachedModels();
                     enableGlfwCallbacks(handle, false);
                 },
                 [&](auto& app, const auto&) {
                     if (++frame > 180)
                     {
                         ADD_FAILURE() << "EntityShading test timeout at step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* propWin = ImGui::FindWindowByName("Properties");
                     if (frame < 5 || !propWin || !app.sceneOutput().valid())
                         return;

                     switch (step)
                     {
                         case 0:
                             // 实际激活 Properties 面板中的 ##entity-shading 下拉框。
                             ImGui::ActivateItemByID(inspectorItemId(*propWin, InspectorTab::Object, "##entity-shading"));
                             ++step;
                             break;
                         case 1:
                             if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
                             {
                                 auto* popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
                                 if (popup)
                                 {
                                     ImGui::ActivateItemByID(ImHashStr("PBR", 0, popup->GetID(2)));
                                     ++step;
                                 }
                             }
                             break;
                         case 2:
                             ASSERT_EQ(app.scene().lookup(avocadoId)->model->source().options().shading,
                                       Render::ShadingMode::Pbr);
                             // 将 Teapot 也通过 ##entity-shading 切换为 PBR。
                             editor.controller().select(app, teapotId);
                             ++step;
                             break;
                         case 3:
                             ImGui::ActivateItemByID(inspectorItemId(*propWin, InspectorTab::Object, "##entity-shading"));
                             ++step;
                             break;
                         case 4:
                             if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
                             {
                                 auto* popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
                                 if (popup)
                                 {
                                     ImGui::ActivateItemByID(ImHashStr("PBR", 0, popup->GetID(2)));
                                     ++step;
                                 }
                             }
                             break;
                         case 5: {
                             ASSERT_EQ(app.scene().lookup(teapotId)->model->source().options().shading,
                                       Render::ShadingMode::Pbr);
                             afterPbrCached = editor.controller().cachedModels();
                             EXPECT_GT(afterPbrCached, initialCached);

                             // Undo -> 回到 Lambert，Redo -> 回到 PBR，缓存条目不增长（零重复上传）。
                             EXPECT_TRUE(editor.controller().undo(app));
                             EXPECT_EQ(app.scene().lookup(teapotId)->model->source().options().shading,
                                       Render::ShadingMode::Lambert);
                             EXPECT_TRUE(editor.controller().redo(app));
                             EXPECT_EQ(app.scene().lookup(teapotId)->model->source().options().shading,
                                       Render::ShadingMode::Pbr);
                             EXPECT_EQ(editor.controller().cachedModels(), afterPbrCached);

                             // 验证资产自带 unlit 材质切换后可正常撤销，且成功切换会清空旧 Redo 分支。
                             editor.controller().select(app, unlitId);
                             EXPECT_TRUE(editor.controller().setEntityShading(app, Render::ShadingMode::Unlit));
                             EXPECT_TRUE(editor.controller().setEntityShading(app, Render::ShadingMode::Pbr));
                             EXPECT_TRUE(editor.controller().undo(app));
                             EXPECT_TRUE(editor.controller().canRedo());
                             EXPECT_TRUE(editor.controller().setEntityShading(app, Render::ShadingMode::Lambert));
                             EXPECT_FALSE(editor.controller().canRedo());

                             // 验证在未提交面板事务下切换着色模式失败时：先结算面板事务，再保留原模型、修改状态与历史。
                             std::filesystem::copy_file("assets/models/test_unlit/unlit.gltf",
                                                        "assets/models/test_unlit/fail_switch.gltf",
                                                        std::filesystem::copy_options::overwrite_existing);
                             ASSERT_TRUE(editor.controller().addModel(app, "models/test_unlit/fail_switch.gltf"));
                             const Scene::EntityId failId = editor.controller().selected();
                             editor.controller().beginPanelTransaction(app, Editor::PanelTransactionKind::Entity);
                             editor.controller().operations().rename(app.scene(), app.clearColor(), "RenamedBeforeFail");
                             ASSERT_TRUE(editor.controller().operations().inTransaction());
                             std::filesystem::remove("assets/models/test_unlit/fail_switch.gltf");
                             Resource::ResourceManager::instance().reset();
                             EXPECT_FALSE(editor.controller().setEntityShading(app, Render::ShadingMode::Pbr));
                             EXPECT_FALSE(editor.controller().operations().inTransaction());
                             EXPECT_TRUE(editor.controller().isDirty());
                             EXPECT_TRUE(editor.controller().canUndo());
                             EXPECT_EQ(app.scene().lookup(failId)->name, "RenamedBeforeFail");
                             EXPECT_EQ(app.scene().lookup(failId)->model->source().options().shading,
                                       Render::ShadingMode::Lambert);
                             EXPECT_TRUE(editor.controller().undo(app));
                             EXPECT_NE(app.scene().lookup(failId)->name, "RenamedBeforeFail");
                             done = true;
                             app.requestExit();
                             break;
                         }
                     }
                 },
                 [&](auto& app) { editor.ui(app); },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(done);
        }
        cleanValidation();
    }

    TEST_F(EditorMaterialEnvWiringTest, ProjectSwitchRestoresStudioAfterCustomHdri)
    {
        fs::copy(Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "ibl", "assets/ibl", fs::copy_options::recursive);
        fs::create_directories("other/assets");
        const auto bytes = makeHdrFixture({192, 0, 0, 128}, {192, 0, 0, 128});
        std::ofstream("assets/warm.hdr", std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));

        Editor::EditorApp session(options(), userConfigDir());
        const auto enableSkybox = [](auto& app) {
            auto display = app.scene().display();
            display.skyboxEnabled = true;
            app.scene().setDisplay(display);
            app.scene().setIblEnabled(true);
        };
        std::vector<uint8_t> studio;
        int frame = 0;
        session.run({enableSkybox,
                     [&](auto& app, const auto&) {
                         if (++frame > 12)
                         {
                             app.requestExit();
                             FAIL() << "Missing viewport capture";
                         }
                         if (frame % 4 != 0)
                             return;
                         const auto pixels = app.renderer().captureLastSceneViewport();
                         ASSERT_TRUE(pixels);
                         if (frame == 4)
                         {
                             studio = pixels->rgba8;
                             app.scene().setEnvironmentPath("warm.hdr");
                         }
                         else if (frame == 8)
                         {
                             EXPECT_NE(pixels->rgba8, studio);
                             app.rebindProjectAssetRoot(sandbox_ / "other/assets");
                             app.setScene(std::make_unique<Scene::Scene>());
                             enableSkybox(app);
                         }
                         else
                         {
                             EXPECT_EQ(pixels->rgba8, studio);
                             app.requestExit();
                         }
                     },
                     {}, {}, {},
                     [](auto& app) {
                         ImGui::SetNextWindowSize({500, 360});
                         ImGui::Begin("Skybox", nullptr, ImGuiWindowFlags_NoSavedSettings);
                         app.drawSceneImage();
                         ImGui::End();
                     }});
        EXPECT_EQ(frame, 12);
    }

    TEST_F(EditorMaterialEnvWiringTest, CustomHdriSwitchesSkyboxAndRecoversMissingEnvironmentOnReopen)
    {
        copyShowcaseModels();
        constexpr std::string_view custom = "environments/studio/warm.hdr";
        constexpr std::string_view missing = "missing-environment.hdr";
        constexpr std::string_view scenePath = "hdri-reopen.json";
        const auto bytes = makeHdrFixture({192, 0, 0, 128}, {192, 0, 0, 128});
        const auto customPath = fs::path("assets") / custom;
        std::ostringstream logs;
        auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(logs);
        sink->set_pattern("%n|%l|%v");
        Log::Registry::addSink(sink);
        {
            Editor::EditorApp session(options(false, 1024, 768), userConfigDir());
            Editor::EditorView editor;
            std::vector<uint8_t> studio;
            std::vector<uint8_t> warm;
            Render::FrameExtent studioExtent{};
            int frames = 0;
            int step = 0;
            int pickerStep = 0;
            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/mixed.json");
                     ASSERT_TRUE(editor.controller().browseDirectory("models/avocado"));
                     app.scene().clear();
                     editor.debugOptions() = {false, false, false, false, false};
                     auto display = app.scene().display();
                     display.skyboxEnabled = true;
                     display.toneMapping = Render::ToneMappingMode::Off;
                     app.scene().setDisplay(display);
                     EXPECT_FALSE(app.iblEnabled());
                 },
                 [&](auto& app, const auto&) {
                     if (++frames > 75)
                     {
                         ADD_FAILURE() << "HDRI transition timed out at step " << step << ", picker " << pickerStep;
                         app.requestExit();
                         return;
                     }
                     // 等待默认停靠布局生效，再捕获稳态天空盒基线。
                     if (frames < 5)
                         return;
                     const auto pixels = app.renderer().captureLastSceneViewport();
                     if (!pixels)
                         return;
                     if (step == 0)
                     {
                         auto* inspector = ImGui::FindWindowByName("Properties");
                         ASSERT_NE(inspector, nullptr);
                         if (!selectInspectorTab(*inspector, InspectorTab::Scene))
                             return;
                         if (pickerStep == 0)
                         {
                             studio = pixels->rgba8;
                             studioExtent = pixels->extent;
                             ++pickerStep;
                             return;
                         }
                         if (pickerStep == 1)
                         {
                             ImGui::SetScrollY(inspector, inspector->ScrollMax.y);
                             ImGui::ActivateItemByID(
                                 inspectorItemId(*inspector, InspectorTab::Scene, "##display-environment"));
                             ++pickerStep;
                             return;
                         }
                         if (pickerStep < 4)
                         {
                             const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                             auto* popup = popups.empty() ? nullptr : popups.back().Window;
                             if (!popup || popup->Hidden)
                                 return;
                             if (pickerStep == 2)
                             {
                                 EXPECT_TRUE(editor.controller().hdriAssets(app.assetSource()).empty());
                                 fs::create_directories(customPath.parent_path());
                                 std::ofstream out(customPath, std::ios::binary);
                                 out.write(reinterpret_cast<const char*>(bytes.data()),
                                           static_cast<std::streamsize>(bytes.size()));
                                 ASSERT_TRUE(out.good());
                                 ImGui::ActivateItemByID(popup->GetID("Refresh HDRI"));
                             }
                             else
                             {
                                 EXPECT_EQ(editor.controller().hdriAssets(app.assetSource()),
                                           (std::vector<std::string>{std::string(custom)}));
                                 ImGui::ActivateItemByID(popup->GetID(custom.data()));
                             }
                             ++pickerStep;
                             return;
                         }
                         ASSERT_EQ(app.scene().environmentPath(), custom);
                         EXPECT_EQ(editor.controller().assetDirectory(), "models/avocado");
                         ++step;
                         return;
                     }
                     else if (step == 1)
                     {
                         if (pickerStep == 4)
                         {
                             ASSERT_GE(pixels->rgba8.size(), 4u);
                             EXPECT_GT(pixels->rgba8[0], 215u);
                             EXPECT_EQ(pixels->rgba8[1], 0u);
                             EXPECT_EQ(pixels->rgba8[2], 0u);
                             EXPECT_NE(pixels->rgba8, studio);
                             warm = pixels->rgba8;
                             auto* inspector = ImGui::FindWindowByName("Properties");
                             ASSERT_NE(inspector, nullptr);
                             ImGui::SetScrollY(inspector, inspector->ScrollMax.y);
                             ImGui::ActivateItemByID(inspectorItemId(*inspector, InspectorTab::Scene, "Restore studio"));
                             ++pickerStep;
                             return;
                         }
                         EXPECT_TRUE(app.scene().environmentPath().empty());
                         EXPECT_EQ(pixels->rgba8, studio);
                         EXPECT_TRUE(editor.controller().setEnvironmentPath(app, missing));
                         ASSERT_TRUE(editor.controller().save(app, scenePath));
                     }
                     else if (step <= 5)
                     {
                         EXPECT_EQ(pixels->extent, studioExtent);
                         EXPECT_EQ(pixels->rgba8, studio);
                         EXPECT_EQ(app.scene().environmentPath(), missing);
                         if (step == 5)
                         {
                             ASSERT_TRUE(fs::copy_file(customPath, "assets/missing-environment.hdr"));
                             ASSERT_TRUE(editor.controller().load(app, scenePath));
                         }
                     }
                     else
                     {
                         EXPECT_EQ(app.scene().environmentPath(), missing);
                         EXPECT_EQ(pixels->extent, studioExtent);
                         EXPECT_EQ(pixels->rgba8, warm);
                         app.requestExit();
                     }
                     ++step;
                 },
                 [&](auto& app) { editor.ui(app); },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_EQ(step, 7);
        }
        Log::Registry::removeSink(sink);
        const auto messages = logs.str();
        const auto marker = "resource|error|load: loader threw: '" + std::string(missing) + "'";
        const auto first = messages.find(marker);
        ASSERT_NE(first, std::string::npos);
        EXPECT_EQ(messages.find(marker, first + marker.size()), std::string::npos);
        cleanValidation();
    }

    TEST_F(EditorMaterialEnvWiringTest, CustomHdriShadowsAndPostprocessSurviveWireframeRoundTripUnderValidation)
    {
        copyShowcaseModels();
        const auto bytes = makeHdrFixture({192, 0, 0, 128}, {192, 0, 0, 128});
        {
            std::ofstream out("assets/combined.hdr", std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            ASSERT_TRUE(out.good());
        }

        {
            Editor::EditorApp session(options(false, 1024, 768), userConfigDir());
            Editor::EditorView editor;
            Render::CapturedViewportImage filled;
            int frame = 0;
            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/shadows.json");
                     ASSERT_FALSE(app.scene().entityCount() == 0);
                     editor.debugOptions() = {false, false, false, false, false};
                     ASSERT_TRUE(editor.controller().setEnvironmentPath(app, "combined.hdr"));

                     Scene::LightComponent spot;
                     spot.type = Render::LocalLightType::Spot;
                     spot.castShadow = true;
                     const auto spotId = app.scene().createEntity({}, Scene::Transform{}, true, "Spot");
                     ASSERT_TRUE(editor.controller().operations().setEntityLight(
                         app.scene(), app.clearColor(), spotId, spot));

                     auto display = app.scene().display();
                     display.skyboxEnabled = true;
                     display.ssaoEnabled = true;
                     display.bloomEnabled = true;
                     display.bloomThreshold = 0.5f;
                     display.toneMapping = Render::ToneMappingMode::AcesFilmic;
                     ASSERT_TRUE(editor.controller().setDisplay(app, display));
                     app.scene().setIblEnabled(true);
                     app.scene().setFxaaEnabled(true);
                     auto shadows = app.scene().shadows();
                     shadows.enabled = true;
                     shadows.cascadeCount = 3u;
                     shadows.cascadeBlendRatio = 0.25f;
                     app.scene().setShadows(shadows);
                 },
                 [&](auto& app, const auto&) {
                     // 等待停靠布局及两个帧槽稳定，每次切换后让两个帧槽都提交新状态。
                     if (++frame < 6 || frame % 2 != 0)
                         return;
                     const auto pixels = app.renderer().captureLastSceneViewport();
                     if (!pixels)
                     {
                         ADD_FAILURE() << "Missing combined viewport capture at frame " << frame;
                         app.requestExit();
                         return;
                     }
                     const auto& extent = pixels->extent;
                     EXPECT_EQ(extent, app.sceneExtent());
                     EXPECT_GT(extent.width, 0u);
                     EXPECT_GT(extent.height, 0u);
                     EXPECT_EQ(pixels->rgba8.size(), static_cast<size_t>(extent.width) * extent.height * 4u);
                     constexpr double filledTolerance = 0.01;
                     if (frame == 6)
                     {
                         ASSERT_GE(pixels->rgba8.size(), 4u);
                         EXPECT_GT(pixels->rgba8[0], 180u);
                         EXPECT_EQ(pixels->rgba8[1], 0u);
                         EXPECT_EQ(pixels->rgba8[2], 0u);
                         filled = *pixels;
                         app.wireframeEnabled() = true;
                     }
                     else
                     {
                         ASSERT_EQ(extent, filled.extent);
                         ASSERT_EQ(pixels->rgba8.size(), filled.rgba8.size());
                         // 允许填充帧有少量舍入差异，线框应使平均颜色变化明显大于该差异。
                         size_t distance = 0;
                         for (size_t i = 0; i < pixels->rgba8.size(); ++i)
                             distance += std::abs(int(pixels->rgba8[i]) - int(filled.rgba8[i]));
                         const double meanDifference = static_cast<double>(distance) / pixels->rgba8.size();
                         if (frame == 8 && app.renderer().wireframeSupported())
                             EXPECT_GT(meanDifference, 1.0);
                         else
                             EXPECT_LT(meanDifference, filledTolerance);
                         app.wireframeEnabled() = false;
                         if (frame == 10)
                             app.requestExit();
                     }
                 },
                 [&](auto& app) { editor.ui(app); },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_EQ(frame, 10);
        }
        cleanValidation();
    }

    TEST_F(EditorMaterialEnvWiringTest, StudioIblViewCheckboxDefaultOffLazyLoadSameFrameOutputAndCleanDocumentUnderValidation)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            Render::FrameExtent baseExtent{};
            std::vector<uint8_t> offPixels, onPixels, offAgainPixels;
            int frame = 0, step = 0, waitFrames = 0;
            bool done = false;
            auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            enableGlfwCallbacks(handle, false);

            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/pbr-showcase.json");
                     EXPECT_TRUE(app.shadowSettings().enabled);
                     EXPECT_FALSE(app.iblEnabled());
                     EXPECT_FALSE(ResourceRegistry::instance()
                                      .lookup(ResourceType::ENGINE_TEXTURE, "ibl/studio_irradiance.ktx")
                                      .valid());
                 },
                 [&](auto& app, const auto&) {
                     if (++frame > 180)
                     {
                         ADD_FAILURE() << "Studio IBL editor integration test timeout at step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* propsWin = ImGui::FindWindowByName("Properties");
                     if (frame < 5 || !propsWin || !app.sceneOutput().valid())
                         return;
                     if (!selectInspectorTab(*propsWin, InspectorTab::Scene))
                         return;

                     switch (step)
                     {
                         case 0:
                             EXPECT_FALSE(app.iblEnabled());
                             EXPECT_FALSE(ResourceRegistry::instance()
                                              .lookup(ResourceType::ENGINE_TEXTURE, "ibl/studio_irradiance.ktx")
                                              .valid());
                             baseExtent = app.sceneOutput().extent();
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                                     offPixels = TextureGpuReview::captureMip(
                                         device, image, 0, {baseExtent.width, baseExtent.height});
                                 });
                             ASSERT_FALSE(offPixels.empty());
                             ImGui::SetScrollY(propsWin, propsWin->ScrollMax.y);
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Scene, "##ibl"));
                             waitFrames = 0;
                             ++step;
                             break;
                         case 1:
                             EXPECT_TRUE(app.iblEnabled());
                             if (++waitFrames < 2)
                                 return;
                             for (const char* iblPath :
                                  {"ibl/studio_irradiance.ktx", "ibl/studio_prefiltered.ktx", "ibl/studio_brdf_lut.ktx"})
                             {
                                 const auto id =
                                     ResourceRegistry::instance().lookup(ResourceType::ENGINE_TEXTURE, iblPath);
                                 ASSERT_TRUE(id.valid());
                                 EXPECT_EQ(ResourceRegistry::instance().refCount(id), 0u);
                             }
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                                     onPixels = TextureGpuReview::captureMip(
                                         device, image, 0, {baseExtent.width, baseExtent.height});
                                 });
                             ASSERT_EQ(onPixels.size(), offPixels.size());
                             EXPECT_NE(onPixels, offPixels);
                             EXPECT_TRUE(editor.controller().isDirty());
                             EXPECT_TRUE(editor.controller().canUndo());

                             // 关闭开关后记录第二步撤销，并支持连续 Undo 恢复关闭与干净文档。
                             ImGui::SetScrollY(propsWin, propsWin->ScrollMax.y);
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Scene, "##ibl"));
                             waitFrames = 0;
                             ++step;
                             break;
                         case 2:
                             EXPECT_FALSE(app.iblEnabled());
                             if (++waitFrames < 2)
                                 return;
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                                     offAgainPixels = TextureGpuReview::captureMip(
                                         device, image, 0, {baseExtent.width, baseExtent.height});
                                 });
                             EXPECT_EQ(offAgainPixels, offPixels);
                             EXPECT_TRUE(editor.controller().isDirty());
                             EXPECT_TRUE(editor.controller().canUndo());
                             // 撤销至打开前，恢复未修改干净基线，并保留 Undo/Redo 语义。
                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_TRUE(app.iblEnabled());
                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_FALSE(app.iblEnabled());
                             EXPECT_FALSE(editor.controller().isDirty());
                             done = true;
                             app.requestExit();
                             break;
                     }
                 },
                 [&](auto& app) { editor.ui(app); },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(done);
        }
        cleanValidation();
    }

    TEST_F(EditorMaterialEnvWiringTest, MaterialPanelSlotSelectionContinuousTransactionUndoRedoResetAndSaveReopen12UnderValidation)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            Scene::EntityId cutId{}, peelId{};
            Render::FrameExtent extent{};
            std::vector<uint8_t> initialPixels, overriddenPixels, savedPixels, reopenedPixels, resetPixels;
            const std::string savePath = "saved-material-v12.json";
            int frame = 0, step = 0, waitFrames = 0;
            bool done = false;
            auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            enableGlfwCallbacks(handle, false);

            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/pbr-showcase.json");
                     EXPECT_TRUE(app.shadowSettings().enabled);
                     ASSERT_GE(app.scene().entityCount(), 2u);
                     cutId = app.scene().entityAt(0).id;
                     peelId = app.scene().entityAt(1).id;
                     editor.controller().select(app, cutId);
                 },
                 [&](auto& app, const auto&) {
                     if (++frame > 240)
                     {
                         ADD_FAILURE() << "Material panel test timeout at step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* matWin = ImGui::FindWindowByName("Properties");
                     if (frame < 6 || !matWin || !app.sceneOutput().valid())
                         return;

                     switch (step)
                     {
                         case 0:
                             // 在对象检查器中显示材质区块，再操作槽位控件。
                             ImGui::SetWindowFocus("Properties");
                             if (matWin->Hidden)
                                 return;
                             extent = app.sceneOutput().extent();
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& d, const auto& img) {
                                     initialPixels = TextureGpuReview::captureMip(d, img, 0, {extent.width, extent.height});
                                 });
                             ASSERT_FALSE(initialPixels.empty());
                             ImGui::SetScrollY(matWin, matWin->ScrollMax.y);
                             // 验证源槽位选择器存在并切到 Fixed value 金属度模式。
                             EXPECT_NE(inspectorItemId(*matWin, InspectorTab::Object, "##mat-slot"), 0u);
                             ImGui::ActivateItemByID(inspectorItemId(*matWin, InspectorTab::Object, "##mat-metallic-mode"));
                             ++step;
                             break;
                         case 1:
                             if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
                             {
                                 auto* popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
                                 if (popup)
                                 {
                                     ImGui::ActivateItemByID(ImHashStr("Fixed value", 0, popup->GetID(1)));
                                     ++step;
                                 }
                             }
                             break;
                         case 2:
                             // 验证模式切换记 1 步撤销，随后在 PanelTransactionKind::Material 内连续拖动三步折叠为 1 步。
                             ASSERT_EQ(app.scene().lookup(cutId)->materialOverrides.size(), 1u);
                             EXPECT_EQ(app.scene().lookup(cutId)->materialOverrides[0].value.metallicMode,
                                       Render::MaterialParameterMode::FixedValue);
                             EXPECT_TRUE(editor.controller().canUndo());
                             EXPECT_TRUE(editor.controller().undo(app));
                             EXPECT_TRUE(app.scene().lookup(cutId)->materialOverrides.empty());
                             EXPECT_TRUE(editor.controller().redo(app));
                             ASSERT_EQ(app.scene().lookup(cutId)->materialOverrides.size(), 1u);

                             // 开始连续拖动事务，模拟颜色+粗糙度+金属度连续调整（最后应仅压入 1 步 Undo）。
                             ASSERT_TRUE(editor.controller().beginPanelTransaction(
                                 app, Editor::PanelTransactionKind::Material));
                             for (const float rough : {0.4f, 0.25f, 0.12f})
                             {
                                 Scene::MaterialOverride ov{
                                     0u,
                                     {0.95f, 0.35f, 0.25f},
                                     Render::MaterialParameterMode::FixedValue,
                                     rough,
                                     Render::MaterialParameterMode::FixedValue,
                                     1.0f,
                                 };
                                 ASSERT_TRUE(editor.controller().operations().setMaterialOverride(
                                     app.scene(), app.clearColor(), ov));
                             }
                             editor.controller().commitPanelTransactions(app);
                             EXPECT_TRUE(editor.controller().isDirty());
                             // 再撤销 1 步即回退整次连续拖动，重做 1 步恢复到最终覆盖。
                             EXPECT_TRUE(editor.controller().undo(app));
                             EXPECT_FLOAT_EQ(app.scene().lookup(cutId)->materialOverrides[0].value.roughness, 1.0f);
                             EXPECT_TRUE(editor.controller().redo(app));
                             EXPECT_FLOAT_EQ(app.scene().lookup(cutId)->materialOverrides[0].value.roughness, 0.12f);
                             EXPECT_TRUE(app.scene().lookup(peelId)->materialOverrides.empty());
                             waitFrames = 0;
                             ++step;
                             break;
                         case 3:
                             if (++waitFrames < 2)
                                 return;
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& d, const auto& img) {
                                     overriddenPixels =
                                         TextureGpuReview::captureMip(d, img, 0, {extent.width, extent.height});
                                 });
                             EXPECT_NE(overriddenPixels, initialPixels);

                             // 测试实体复制保留覆盖、隔离编辑与 1.2 保存重开恢复 GPU 引用。
                             ASSERT_TRUE(editor.controller().save(app, savePath));
                             {
                                 std::ifstream in(savePath, std::ios::binary);
                                 const std::string savedText((std::istreambuf_iterator<char>(in)),
                                                             std::istreambuf_iterator<char>());
                                 EXPECT_NE(savedText.find("\"minorVersion\": 6"), std::string::npos);
                                 EXPECT_NE(savedText.find("\"materialOverrides\""), std::string::npos);
                             }
                             savedPixels = overriddenPixels;
                             ASSERT_TRUE(editor.controller().load(app, "assets/scenes/mixed.json"));
                             ASSERT_TRUE(editor.controller().load(app, savePath));
                             ASSERT_EQ(app.scene().entityCount(), 3u);
                             cutId = app.scene().entityAt(0).id;
                             peelId = app.scene().entityAt(1).id;
                             ASSERT_EQ(app.scene().lookup(cutId)->materialOverrides.size(), 1u);
                             EXPECT_TRUE(app.scene().lookup(peelId)->materialOverrides.empty());
                             editor.controller().select(app, cutId);
                             waitFrames = 0;
                             ++step;
                             break;
                         case 4:
                             if (++waitFrames < 2)
                                 return;
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& d, const auto& img) {
                                     reopenedPixels =
                                         TextureGpuReview::captureMip(d, img, 0, {extent.width, extent.height});
                                 });
                             EXPECT_EQ(reopenedPixels, savedPixels);

                             // 点击 Reset slot 按钮重置覆盖并验证恢复源材质（随后保存写回 minorVersion: 1）。
                             ImGui::SetWindowFocus("Properties");
                             if (matWin->Hidden)
                                 return;
                             ImGui::SetScrollY(matWin, matWin->ScrollMax.y);
                             ImGui::ActivateItemByID(inspectorItemId(*matWin, InspectorTab::Object,
                                                                    "Reset slot##mat-reset-slot"));
                             waitFrames = 0;
                             ++step;
                             break;
                         case 5:
                             EXPECT_TRUE(app.scene().lookup(cutId)->materialOverrides.empty());
                             if (++waitFrames < 2)
                                 return;
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& d, const auto& img) {
                                     resetPixels =
                                         TextureGpuReview::captureMip(d, img, 0, {extent.width, extent.height});
                                 });
                             EXPECT_EQ(resetPixels, initialPixels);
                             EXPECT_TRUE(editor.controller().undo(app));
                             EXPECT_EQ(app.scene().lookup(cutId)->materialOverrides.size(), 1u);
                             EXPECT_TRUE(editor.controller().redo(app));
                             EXPECT_TRUE(app.scene().lookup(cutId)->materialOverrides.empty());

                             // 复制实体与更换模型时正确处理覆盖，且源 Unlit 保留导入行为不被面板覆写。
                             ASSERT_TRUE(editor.controller().setMaterialOverride(
                                 app, {0u, {0.4f, 0.8f, 0.9f}, Render::MaterialParameterMode::FixedValue, 0.2f,
                                       Render::MaterialParameterMode::FixedValue, 0.9f}));
                             const auto dupId = editor.controller().duplicateSelected(app);
                             ASSERT_TRUE(dupId.valid());
                             EXPECT_EQ(app.scene().lookup(dupId)->materialOverrides.size(), 1u);
                             EXPECT_TRUE(editor.controller().setEntityShading(app, Render::ShadingMode::Lambert));
                             EXPECT_TRUE(app.scene().lookup(dupId)->materialOverrides.empty());
                             EXPECT_TRUE(editor.controller().setEntityShading(app, Render::ShadingMode::Unlit));
                             EXPECT_FALSE(editor.controller().setMaterialOverride(
                                 app, {0u, {1.0f, 1.0f, 1.0f}, Render::MaterialParameterMode::FixedValue, 0.5f,
                                       Render::MaterialParameterMode::FixedValue, 0.5f}));
                             EXPECT_TRUE(app.scene().lookup(dupId)->materialOverrides.empty());
                             EXPECT_EQ(app.scene().lookup(cutId)->materialOverrides.size(), 1u);
                             editor.controller().select(app, cutId);
                             EXPECT_TRUE(editor.controller().resetAllMaterialOverrides(app));
                             ASSERT_TRUE(editor.controller().save(app, savePath));
                             {
                                 std::ifstream in(savePath, std::ios::binary);
                                 const std::string savedNoOverride((std::istreambuf_iterator<char>(in)),
                                                                   std::istreambuf_iterator<char>());
                                 EXPECT_NE(savedNoOverride.find("\"minorVersion\": 6"), std::string::npos);
                             }
                             done = true;
                             app.requestExit();
                             break;
                     }
                 },
                 [&](auto& app) { editor.ui(app); },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(done);
        }
        cleanValidation();
    }
}  // namespace
