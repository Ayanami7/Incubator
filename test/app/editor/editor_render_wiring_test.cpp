#include "editor_test_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Resource;
    using namespace Incubator::Test;
    namespace fs = std::filesystem;
    namespace NativeIO = Incubator::FileIO;

    class EditorRenderWiringTest : public EditorAppTest
    {};

    TEST_F(EditorRenderWiringTest, ShadowPreviewUsesCurrentFrameAndSurvivesFilesAndWindowRecovery)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(true, 1920, 1080), userConfigDir());
        auto editor = std::make_shared<Editor::EditorView>();
        Render::SceneOutput previous;
        std::array<std::shared_ptr<const Model::PreparedModel>, 3> models;
        WindowCapture::Image on, off, changedLight;
        std::set<VkImage> shadowImages;
        float previewBias = 0;
        int frame = 0, uiCallsWhileMinimized = 0;
        const auto difference = [](const WindowCapture::Image& a, const WindowCapture::Image& b) {
            size_t changed = 0;
            for (size_t i = 0; i + 3 < std::min(a.rgba.size(), b.rgba.size()); i += 4)
                changed += (std::abs(int(a.rgba[i]) - int(b.rgba[i])) > 2 ||
                            std::abs(int(a.rgba[i + 1]) - int(b.rgba[i + 1])) > 2 ||
                            std::abs(int(a.rgba[i + 2]) - int(b.rgba[i + 2])) > 2);
            return changed;
        };
        const auto capture = [&](Editor::EditorApp& app) {
            WindowCapture::Image image;
            const auto ex = previous.extent();
            image.width = int(ex.width);
            image.height = int(ex.height);
            Render::Detail::RendererReviewAccess::withSceneOutput(app.renderer(), previous, [&](const auto& d, const auto& t) {
                image.rgba = TextureGpuReview::captureMip(d, t, 0, {ex.width, ex.height});
            });
            Render::Detail::RendererReviewAccess::withShadowOutput(app.renderer(), previous, [&](const auto&, const auto& t) {
                shadowImages.insert(t.handle());
                EXPECT_TRUE(t.extent().width == 1024u && t.extent().height == 1024u);
            });
            return image;
        };
        session.run({[&](auto& app) {
                         editor->initialize(app, "assets/scenes/shadows.json");
                         ASSERT_EQ(app.scene().entityCount(), 3u);
                         for (size_t i = 0; i < 3; ++i) models[i] = app.scene().entityAt(i).model;
                         EXPECT_TRUE(app.shadowSettings().enabled);
                         previewBias = app.shadowSettings().depthBias;
                     },
                     [&](auto& app, const auto&) {
                         ++frame;
                         if (frame == 5) on = capture(app);
                         else if (frame == 6)
                         {
                             off = capture(app);
                             EXPECT_GT(difference(on, off), 500u);
                             size_t darker = 0;
                             for (size_t i = 0; i + 3 < on.rgba.size(); i += 4)
                                 darker += int(off.rgba[i]) - int(on.rgba[i]) > 8;
                             EXPECT_GT(darker, 500u);
                         }
                         else if (frame == 7 || frame == 12) EXPECT_EQ(capture(app).rgba, on.rgba);
                         else if (frame == 8) { changedLight = capture(app); EXPECT_GT(difference(on, changedLight), 500u); }
                         else if (frame == 9) EXPECT_GT(difference(changedLight, capture(app)), 500u);
                         auto* h = static_cast<GLFWwindow*>(app.window().getNativeHandle());
                         if (frame == 13)
                         {
                             glfwIconifyWindow(h);
                             for (int i = 0; i < 100 && !app.window().isIconified(); ++i) glfwWaitEventsTimeout(0.005);
                             ASSERT_TRUE(app.window().isIconified());
                         }
                         else if (frame == 16)
                         {
                             EXPECT_EQ(uiCallsWhileMinimized, 0);
                             glfwRestoreWindow(h);
                             for (int i = 0; i < 100 && app.window().isIconified(); ++i) glfwWaitEventsTimeout(0.005);
                             ASSERT_FALSE(app.window().isIconified());
                             glfwSetWindowSize(h, 1280, 720);
                             editor->restoreLayout();
                         }
                         else if (frame >= 19) { if (frame == 19) { EXPECT_TRUE(previous.valid()); capture(app); } app.requestExit(); }
                     },
                     [&](auto& app) {
                         if (frame >= 13 && frame < 16) ++uiCallsWhileMinimized;
                         editor->ui(app);
                         if (frame == 5)
                         {
                             auto s = app.scene().shadows();
                             s.enabled = false;
                             app.scene().setShadows(s);
                         }
                         else if (frame == 6)
                         {
                             auto s = app.scene().shadows();
                             s.enabled = true;
                             app.scene().setShadows(s);
                         }
                         else if (frame == 7) { auto l = app.scene().lighting(); l.direction = {-1, -0.9f, -0.2f}; app.scene().setLighting(l); }
                         else if (frame == 8) { auto pose = app.scene().entityAt(0).transform; pose.setPosition(pose.position() + glm::vec3(0.4f, 0, 0.3f)); app.scene().setTransform(app.scene().entityAt(0).id, pose); }
                         else if (frame == 9)
                         {
                             auto savedShadows = app.scene().shadows();
                             savedShadows.enabled = false;
                             savedShadows.depthBias = 0.002f;
                             ASSERT_TRUE(editor->controller().setShadows(app, savedShadows));
                             ASSERT_TRUE(editor->controller().save(app, "shadow-saved.json"));
                             { std::ifstream file("shadow-saved.json"); const std::string json((std::istreambuf_iterator<char>(file)), {}); EXPECT_NE(json.find("\"minorVersion\": 6"), std::string::npos); EXPECT_NE(json.find("\"shadows\""), std::string::npos); }
                             ASSERT_TRUE(editor->controller().load(app, "assets/scenes/mixed.json"));
                             EXPECT_TRUE(app.shadowSettings().enabled && app.shadowSettings().depthBias == 0.003f);
                             ASSERT_TRUE(editor->controller().load(app, "shadow-saved.json"));
                             EXPECT_TRUE(editor->controller().scenePath() == "shadow-saved.json" && !app.shadowSettings().enabled && app.shadowSettings().depthBias == 0.002f);
                         }
                         else if (frame == 10)
                         {
                             ASSERT_TRUE(editor->controller().load(app, "assets/scenes/mixed.json"));
                             ASSERT_EQ(app.scene().entityCount(), 2u);
                             EXPECT_TRUE(app.scene().entityAt(0).model == models[0] && app.scene().entityAt(1).model == models[1]);
                             ASSERT_TRUE(editor->controller().save(app, "mixed-copy.json") && editor->controller().load(app, "mixed-copy.json"));
                             EXPECT_TRUE(app.shadowSettings().enabled);
                         }
                         else if (frame == 11)
                         {
                             ASSERT_TRUE(editor->controller().load(app, "assets/scenes/shadows.json"));
                             ASSERT_EQ(app.scene().entityCount(), 3u);
                             for (size_t i = 0; i < 3; ++i) EXPECT_EQ(app.scene().entityAt(i).model, models[i]);
                             EXPECT_TRUE(app.shadowSettings().enabled);
                             EXPECT_FLOAT_EQ(app.shadowSettings().depthBias, previewBias);
                         }
                         previous = app.renderer().prepareSceneTarget(app.sceneExtent());
                         glfwWaitEventsTimeout(0.04);
                     },
                     [editor](auto& app) { editor->controller().cancelInteraction(app); },
                     [editor](auto& app, auto extent, const auto& input) { editor->input(app, extent, input); },
                     [editor](auto& app) { editor->layout(app); }});
        EXPECT_TRUE(shadowImages.size() == 2u && count("Created shadow target:") == 2u);
        cleanValidation();
    }

    TEST_F(EditorRenderWiringTest, DisplayControlsHdrComparisonUndoRedoSaveAndRestoreUnderValidation)
    {
        copyShowcaseModels();
        std::filesystem::create_directories("assets/models/shadows");
        std::filesystem::copy_file(Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "models/shadows/receiver.obj",
                                   "assets/models/shadows/receiver.obj",
                                   std::filesystem::copy_options::overwrite_existing);
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            int step = -1, frame = 0;
            bool done = false;
            WindowCapture::Image offShot{}, reinhardShot{};
            auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            auto hooks = hookWindowCallbacks(handle);
            float scanY = 0.0f;
            double foundX = 0.0, foundY = 0.0;
            const auto scanSlider = [&](ImGuiWindow* props, ImGuiID target, int nextStep) {
                if (ImGui::GetHoveredID() == target)
                {
                    foundX = ImGui::GetIO().MousePos.x;
                    foundY = ImGui::GetIO().MousePos.y;
                    scanY = 0.0f;
                    step = nextStep;
                    return;
                }
                if (scanY <= props->InnerRect.Min.y)
                    scanY = props->InnerRect.Min.y + 4.0f;
                else
                    scanY += 8.0f;
                if (scanY > props->InnerRect.Max.y)
                    scanY = props->InnerRect.Min.y + 4.0f;
                const float availW = props->WorkRect.GetWidth();
                const float fontSz = ImGui::GetFontSize();
                const float labelW = std::clamp(availW * 0.34f, fontSz * 5.5f, fontSz * 8.0f);
                hooks.cursor(handle, double(props->WorkRect.Min.x + (availW + labelW) * 0.5f), double(scanY));
            };

            session.run(
                {[&](auto& app) {
                     // 1. 打开仓库自带场景 mixed.json，验证采用文件中显式显示设置。
                     editor.initialize(app, "assets/scenes/mixed.json");
                     EXPECT_EQ(app.scene().display(), (Render::DisplaySettings{Render::ToneMappingMode::Reinhard, 0.0f}));

                     // 验证读取显式 Off / +1.5 EV 的场景文件后直接采用文件中的设置。
                     auto explicitScene = Scene::captureScene(app.scene(), app.clearColor());
                     explicitScene.display = {Render::ToneMappingMode::Off, 1.5f};
                     Scene::writeScene(app.fileIO(), "assets/scenes/explicit_display.json", explicitScene);
                     ASSERT_TRUE(editor.controller().load(app, "assets/scenes/explicit_display.json"));
                     EXPECT_EQ(app.scene().display(), (Render::DisplaySettings{Render::ToneMappingMode::Off, 1.5f}));

                     // 切回 mixed.json（默认 Reinhard / 0 EV，且清空历史），再搭建 Avocado + Teapot + 地面 + 高强方向光场景。
                     ASSERT_TRUE(editor.controller().load(app, "assets/scenes/mixed.json"));
                     const Scene::EntityId avocadoId = app.scene().entityAt(0).id;
                     editor.controller().select(app, avocadoId);
                     ASSERT_TRUE(editor.controller().setEntityShading(app, Render::ShadingMode::Pbr));
                     editor.controller().selectModel(true);
                     const Scene::EntityId teapotId = editor.controller().createEntity(app);
                     app.scene().setTransform(teapotId,
                                              Scene::Transform({0.25f, 0.0f, 0.0f}, {1, 0, 0, 0}, {0.1f, 0.1f, 0.1f}));
                     ASSERT_TRUE(editor.controller().setEntityShading(app, Render::ShadingMode::Pbr));
                     ASSERT_TRUE(editor.controller().addModel(
                         app, "models/shadows/receiver.obj",
                         Scene::Transform({0.0f, -0.18f, 0.0f},
                                          glm::angleAxis(-glm::half_pi<float>(), glm::vec3(1, 0, 0)),
                                          {1.5f, 1.5f, 1.0f})));
                     editor.controller().select(app, avocadoId);
                     EXPECT_TRUE(app.shadowSettings().enabled);
                     app.scene().setLighting({{-0.4f, -0.8f, -0.6f}, {1.0f, 0.98f, 0.92f}, 3.5f, 0.1f});
                     app.scene().setDisplay({Render::ToneMappingMode::Reinhard, 0.0f});
                     hooks = hookWindowCallbacks(handle);
                     enableGlfwCallbacks(handle);
                     hooks.focus(handle, GLFW_TRUE);
                 },
                 [&](auto& app, const auto&) {
                     if (++frame > 400)
                     {
                         ADD_FAILURE() << "DisplayControls test timeout at step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* propWin = ImGui::FindWindowByName("Properties");
                     if (frame < 5 || !propWin || !app.sceneOutput().valid())
                         return;
                     if (!selectInspectorTab(*propWin, InspectorTab::Scene))
                         return;
                     hooks.focus(handle, GLFW_TRUE);

                     switch (step)
                     {
                         case -1:
                             // 等场景页提交一帧后再读取该页的滚动范围。
                             ++step;
                             break;
                         case 0:
                             // 将色调映射与曝光滚入视区，保留面板末尾的 HDRI 和 SSAO 设置所占空间。
                             ImGui::SetScrollY(propWin,
                                 std::max(0.0f, propWin->ScrollMax.y - 10.0f * ImGui::GetFrameHeightWithSpacing()));
                             ++step;
                             break;
                         case 1: {
                             // 采集同机位 Reinhard 截图并激活 ##display-tone-mapping Combo。
                             const auto extent = app.sceneOutput().extent();
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                                     auto pixels = TextureGpuReview::captureMip(
                                         device, image, 0, {extent.width, extent.height});
                                     reinhardShot = {int(extent.width), int(extent.height), std::move(pixels)};
                                 });
                             WindowCapture::save(reinhardShot, "review/hdr-reinhard.ppm");
                             ImGui::ActivateItemByID(inspectorItemId(*propWin, InspectorTab::Scene, "##display-tone-mapping"));
                             ++step;
                             break;
                         }
                         case 2:
                             if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
                             {
                                 auto* popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
                                 if (popup && !popup->Hidden)
                                 {
                                     ImGui::ActivateItemByID(ImHashStr("Off", 0, popup->GetID(int(0))));
                                     ++step;
                                 }
                             }
                             break;
                         case 3:
                             if (app.scene().display().toneMapping == Render::ToneMappingMode::Off)
                             {
                                 EXPECT_FLOAT_EQ(app.scene().display().exposureEv, 0.0f);
                                 EXPECT_TRUE(editor.controller().canUndo());
                                 ++step;
                             }
                             break;
                         case 4: {
                             // 等待一帧渲染后采集同机位 Off 截图。
                             const auto extent = app.sceneOutput().extent();
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                                     auto pixels = TextureGpuReview::captureMip(
                                         device, image, 0, {extent.width, extent.height});
                                     offShot = {int(extent.width), int(extent.height), std::move(pixels)};
                                 });
                             WindowCapture::save(offShot, "review/hdr-off.ppm");
                             EXPECT_GT(offShot.width, 0);
                             EXPECT_NE(offShot.rgba, reinhardShot.rgba);
                             // 撤销回到 Reinhard 并扫描定位 ##display-exposure-ev。
                             EXPECT_TRUE(editor.controller().undo(app));
                             EXPECT_EQ(app.scene().display().toneMapping, Render::ToneMappingMode::Reinhard);
                             EXPECT_FLOAT_EQ(app.scene().display().exposureEv, 0.0f);
                             ++step;
                             break;
                         }
                         case 5:
                             scanSlider(propWin, inspectorItemId(*propWin, InspectorTab::Scene, "##display-exposure-ev"), 6);
                             break;
                         case 6:
                             // 在 Reinhard 下通过实际 ImGui SliderFloat 连续拖动曝光，验证仅记 1 步撤销历史。
                             hooks.mouse(handle, 0, GLFW_PRESS, 0);
                             ++step;
                             break;
                         case 7:
                             hooks.cursor(handle, foundX + (propWin->WorkRect.Max.x - foundX) * 0.3, foundY);
                             ++step;
                             break;
                         case 8:
                             hooks.cursor(handle, foundX + (propWin->WorkRect.Max.x - foundX) * 0.6, foundY);
                             ++step;
                             break;
                         case 9:
                             hooks.mouse(handle, 0, GLFW_RELEASE, 0);
                             ++step;
                             break;
                         case 10: {
                             const float draggedEv = app.scene().display().exposureEv;
                             EXPECT_GT(draggedEv, 0.5f);
                             // 连续拖动仅增加 1 条历史，撤销一次应直接回到 0 EV。
                             EXPECT_TRUE(editor.controller().undo(app));
                             EXPECT_FLOAT_EQ(app.scene().display().exposureEv, 0.0f);
                             EXPECT_TRUE(editor.controller().redo(app));
                             EXPECT_FLOAT_EQ(app.scene().display().exposureEv, draggedEv);

                             // 切到 Off 并切回 Reinhard，确认 EV 保留。
                             EXPECT_TRUE(editor.controller().setDisplay(app, {Render::ToneMappingMode::Off, draggedEv}));
                             EXPECT_TRUE(editor.controller().setDisplay(
                                 app, {Render::ToneMappingMode::Reinhard, draggedEv}));

                             // 保存到新文件并加载恢复显示模式与 EV。
                             ASSERT_TRUE(editor.controller().save(app, "assets/scenes/hdr_roundtrip.json"));
                             ASSERT_TRUE(editor.controller().load(app, "assets/scenes/hdr_roundtrip.json"));
                             EXPECT_EQ(app.scene().display().toneMapping, Render::ToneMappingMode::Reinhard);
                             EXPECT_NEAR(app.scene().display().exposureEv, draggedEv, 1e-4f);
                             ++step;
                             break;
                         }
                         case 11:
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

    TEST_F(EditorRenderWiringTest, FxaaViewCheckboxNextFrameOutputResizeOverlayAndCleanDocumentUnderValidation)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            Scene::EntityId targetId{};
            Render::FrameExtent baseExtent{};
            std::vector<uint8_t> offPixels, onPixels;
            int frame = 0, step = 0, resizeWaitFrames = 0;
            bool done = false;
            bool checkedSameFrameOn = false, checkedSameFrameOff = false;
            auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            enableGlfwCallbacks(handle, false);

            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/mixed.json");
                     ASSERT_FALSE(app.scene().entityCount() == 0);
                     targetId = app.scene().entityAt(0).id;
                     editor.controller().select(app, targetId);
                     EXPECT_FALSE(app.fxaaEnabled());
                     EXPECT_FALSE(Resource::ResourceRegistry::instance()
                                      .lookup(Resource::ResourceType::SHADER, "shaders/fxaa.frag.spv")
                                      .valid());
                 },
                 [&](auto& app, const auto&) {
                     if (++frame > 180)
                     {
                         ADD_FAILURE() << "FXAA editor integration test timeout at step=" << step;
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
                         case 0: {
                             // 默认关闭且不加载 FXAA Shader；抓取原 LDR 输出基线，并在本帧 UI 阶段点击复选框开启 FXAA。
                             EXPECT_FALSE(app.fxaaEnabled());
                             EXPECT_FALSE(app.sceneOutput().fxaaEnabled());
                             EXPECT_FALSE(Resource::ResourceRegistry::instance()
                                              .lookup(Resource::ResourceType::SHADER, "shaders/fxaa.frag.spv")
                                              .valid());
                             baseExtent = app.sceneOutput().extent();
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                                     offPixels = TextureGpuReview::captureMip(
                                         device, image, 0, {baseExtent.width, baseExtent.height});
                                 });
                             ASSERT_FALSE(offPixels.empty());
                             ImGui::SetScrollY(propsWin, propsWin->ScrollMax.y);
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Scene, "##fxaa"));
                             ++step;
                             break;
                         }
                         case 1:
                             // 上一帧（触发复选框的同一帧）仍输出原 LDR；等待当前帧（已用开启状态提交）完成绘制。
                             EXPECT_TRUE(app.fxaaEnabled());
                             EXPECT_FALSE(app.sceneOutput().fxaaEnabled());
                             ++step;
                             break;
                         case 2: {
                             // 下一有效视口帧已按 FXAA 输出；验证按需加载并已释放 CPU 持有、边缘与原图存在差异、纯背景一致。
                             EXPECT_TRUE(app.sceneOutput().fxaaEnabled());
                             EXPECT_EQ(app.sceneOutput().extent(), baseExtent);
                             const auto fxaaId = Resource::ResourceRegistry::instance().lookup(
                                 Resource::ResourceType::SHADER, "shaders/fxaa.frag.spv");
                             ASSERT_TRUE(fxaaId.valid());
                             EXPECT_EQ(Resource::ResourceRegistry::instance().refCount(fxaaId), 0u);
                             Render::Detail::RendererReviewAccess::withSceneOutput(
                                 app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                                     onPixels = TextureGpuReview::captureMip(
                                         device, image, 0, {baseExtent.width, baseExtent.height});
                                 });
                             ASSERT_EQ(onPixels.size(), offPixels.size());
                             EXPECT_NE(onPixels, offPixels);
                             for (int c = 0; c < 4; ++c)
                                 EXPECT_EQ(onPixels[size_t(4 * baseExtent.width + 4) * 4u + c],
                                           offPixels[size_t(4 * baseExtent.width + 4) * 4u + c]);

                             // 验证拾取仍沿用原图像区域，且切换 FXAA 记入脏状态与撤销历史并可随 1.5 场景保存。
                             const auto region = app.viewportRegion();
                             bool picked = false;
                             for (int y = 1; y < 20 && !picked; ++y)
                                 for (int x = 1; x < 20 && !picked; ++x)
                                     if (const auto hit = app.scene().pick(baseExtent, {x / 20.0f, y / 20.0f});
                                         hit && hit->id == targetId)
                                         picked = true;
                             EXPECT_TRUE(picked && region.size.x > 0 && region.size.y > 0);
                             EXPECT_TRUE(editor.controller().isDirty());
                             EXPECT_TRUE(editor.controller().canUndo());
                             ASSERT_TRUE(editor.controller().save(app, "fxaa-saved.json"));
                             std::ifstream savedFile("fxaa-saved.json");
                             const std::string json((std::istreambuf_iterator<char>(savedFile)), {});
                             EXPECT_NE(json.find("\"minorVersion\": 6"), std::string::npos);
                             EXPECT_NE(json.find("\"fxaaEnabled\": true"), std::string::npos);

                             glfwSetWindowSize(handle, 960, 560);
                             ++step;
                             break;
                         }
                         case 3:
                             if (app.sceneOutput().extent() != baseExtent)
                             {
                                 std::vector<uint8_t> resizedPixels;
                                 EXPECT_TRUE(app.sceneOutput().fxaaEnabled());
                                 const auto resizedExtent = app.sceneOutput().extent();
                                 Render::Detail::RendererReviewAccess::withSceneOutput(
                                     app.renderer(), app.sceneOutput(), [&](const auto& device, const auto& image) {
                                         resizedPixels = TextureGpuReview::captureMip(
                                             device, image, 0, {resizedExtent.width, resizedExtent.height});
                                     });
                                 EXPECT_EQ(resizedPixels.size(),
                                           size_t(resizedExtent.width) * resizedExtent.height * 4u);
                                 ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Scene, "##fxaa"));
                                 ++step;
                             }
                             else if (++resizeWaitFrames > 40)
                             {
                                 ADD_FAILURE() << "Viewport resize did not propagate";
                                 app.requestExit();
                             }
                             break;
                         case 4:
                             EXPECT_FALSE(app.fxaaEnabled());
                             EXPECT_TRUE(app.sceneOutput().fxaaEnabled());
                             ++step;
                             break;
                         case 5:
                             EXPECT_FALSE(app.sceneOutput().fxaaEnabled());
                             EXPECT_TRUE(editor.controller().isDirty());
                             EXPECT_TRUE(editor.controller().canUndo());
                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_TRUE(app.fxaaEnabled());
                             EXPECT_FALSE(editor.controller().isDirty());
                             done = true;
                             app.requestExit();
                             break;
                     }
                 },
                 [&](auto& app) {
                     auto* sceneList = app.sceneDrawList();
                     const int beforeVtx = sceneList ? sceneList->VtxBuffer.Size : 0;
                     editor.ui(app);
                     const int afterVtx = sceneList ? sceneList->VtxBuffer.Size : 0;
                     // 文字、选中框与 Gizmo 仍在 FXAA 之后经 UI 绘制列表叠加。
                     if (sceneList && app.sceneOutput().valid())
                         EXPECT_GT(afterVtx, beforeVtx);
                     if (step == 1 && !checkedSameFrameOn)
                     {
                         EXPECT_TRUE(app.fxaaEnabled());
                         EXPECT_FALSE(app.sceneOutput().fxaaEnabled());
                         checkedSameFrameOn = true;
                     }
                     if (step == 4 && !checkedSameFrameOff)
                     {
                         EXPECT_FALSE(app.fxaaEnabled());
                         EXPECT_TRUE(app.sceneOutput().fxaaEnabled());
                         checkedSameFrameOff = true;
                     }
                 },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(done && checkedSameFrameOn && checkedSameFrameOff);
        }
        cleanValidation();
    }

    TEST_F(EditorRenderWiringTest, SsaoShadersAndTargetsArePreparedWhenEnabledInSession)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1024, 768), userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool enabled = false;
            bool observed = false;
            session.run(
                {[&](auto& app) { editor.initialize(app, "assets/scenes/mixed.json"); },
                 [&](auto& app, const auto&) {
                     if (++frame > 60)
                     {
                         ADD_FAILURE() << "SSAO targets were not created after enabling SSAO";
                         app.requestExit();
                         return;
                     }
                     if (!app.viewportStats().hasCompletedSample)
                         return;
                     if (!enabled)
                     {
                         EXPECT_EQ(count("Created SSAO targets:"), 0u);
                         EXPECT_FALSE(ResourceRegistry::instance().lookup(ResourceType::SHADER, "shaders/ssao.frag.spv")
                                          .valid());
                         auto display = app.scene().display();
                         display.ssaoEnabled = true;
                         app.scene().setDisplay(display);
                         enabled = true;
                     }
                     else if (count("Created SSAO targets:") > 0u)
                     {
                         unloaded(ResourceType::SHADER, "shaders/ssao.frag.spv");
                         unloaded(ResourceType::SHADER, "shaders/ssao_blur.frag.spv");
                         observed = true;
                         app.requestExit();
                     }
                 },
                 [&](auto& app) { editor.ui(app); },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(observed);
        }
        cleanValidation();
    }

    TEST_F(EditorRenderWiringTest, SpotShadowPreparesDepthShadersWithDirectionalPreviewDisabled)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1024, 768), userConfigDir());
            Editor::EditorView editor;
            int frames = 0;
            bool done = false;
            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/mixed.json");
                     auto lighting = app.scene().lighting();
                     lighting.intensity = 0.0f;
                     Scene::LightComponent spot;
                     spot.type = Render::LocalLightType::Spot;
                     spot.castShadow = true;
                     const auto spotId = app.scene().createEntity({}, Scene::Transform{}, true, "Spot");
                     ASSERT_TRUE(app.scene().setLight(spotId, spot));
                     app.scene().setLighting(lighting);
                     auto shadows = app.scene().shadows();
                     shadows.enabled = false;
                     shadows.spotShadowResolution = 256u;
                     app.scene().setShadows(shadows);
                 },
                 [&](auto& app, const auto&) {
                     EXPECT_FALSE(app.shadowSettings().enabled);
                     const auto stats = app.viewportStats();
                     if (stats.hasCompletedSample && stats.shadowDrawCount > 0u)
                     {
                         done = true;
                         app.requestExit();
                     }
                     else if (++frames > 60)
                     {
                         ADD_FAILURE() << "No spot shadow draws reached the viewport";
                         app.requestExit();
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

    TEST_F(EditorRenderWiringTest, ViewStatsPanelCpuGpuAndDrawCountsTrackShadowToggle)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            int step = 0;
            int waitCounter = 0;
            uint32_t expectedSceneDraws = 0;
            bool done = false;
            auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            enableGlfwCallbacks(handle, false);

            session.run(
                {[&](auto& app) {
                     auto noShadowDesc = Scene::readScene(app.fileIO(), "assets/scenes/mixed.json");
                     noShadowDesc.shadows.enabled = false;
                     Scene::writeScene(app.fileIO(), "mixed-no-shadow.json", noShadowDesc);
                     editor.initialize(app, "mixed-no-shadow.json");
                     EXPECT_FALSE(app.shadowSettings().enabled);
                     EXPECT_FALSE(app.viewportStats().hasCompletedSample);
                 },
                 [&](auto& app, const auto&) {
                     if (++frame > 180)
                     {
                         ADD_FAILURE() << "View stats editor integration test timeout at step=" << step;
                         app.requestExit();
                         return;
                     }
                     EXPECT_TRUE(std::isfinite(app.lastFrameTime().deltaSeconds()));
                     EXPECT_GE(app.lastFrameTime().deltaSeconds(), 0.0);

                     auto* propsWin = ImGui::FindWindowByName("Properties");
                     if (frame < 6 || !propsWin || !app.sceneOutput().valid())
                         return;
                     if (!selectInspectorTab(*propsWin, InspectorTab::Scene))
                         return;

                     const auto stats = app.viewportStats();
                     switch (step)
                     {
                         case 0:
                             if (stats.hasCompletedSample)
                             {
                                 EXPECT_GT(stats.sceneDrawCount, 0u);
                                 EXPECT_GT(stats.sceneDrawCallCount, 0u);
                                 EXPECT_LE(stats.sceneDrawCallCount, stats.sceneDrawCount);
                                 EXPECT_EQ(stats.shadowDrawCount, 0u);
                                 EXPECT_EQ(stats.shadowDrawCallCount, 0u);
                                 if (stats.gpuTimestampAvailable)
                                 {
                                     ASSERT_TRUE(stats.gpuTimeMs.has_value());
                                     EXPECT_GE(*stats.gpuTimeMs, 0.0);
                                 }
                                 expectedSceneDraws = stats.sceneDrawCount;
                                 ImGui::SetScrollY(propsWin, 0.0f);
                                 ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Scene, "##shadows"));
                                 waitCounter = 0;
                                 ++step;
                             }
                             break;
                         case 1:
                             EXPECT_TRUE(app.shadowSettings().enabled);
                             if (++waitCounter >= 4 && stats.hasCompletedSample && stats.shadowDrawCount > 0u)
                             {
                                 EXPECT_EQ(stats.sceneDrawCount, expectedSceneDraws);
                                 EXPECT_EQ(stats.shadowDrawCount, expectedSceneDraws);
                                 EXPECT_GT(stats.shadowDrawCallCount, 0u);
                                 EXPECT_LE(stats.shadowDrawCallCount, stats.shadowDrawCount);
                                 ImGui::SetScrollY(propsWin, 0.0f);
                                 ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Scene, "##shadows"));
                                 waitCounter = 0;
                                 ++step;
                             }
                             break;
                         case 2:
                             EXPECT_FALSE(app.shadowSettings().enabled);
                             if (++waitCounter >= 4 && stats.hasCompletedSample && stats.shadowDrawCount == 0u)
                             {
                                 EXPECT_EQ(stats.sceneDrawCount, expectedSceneDraws);
                                 EXPECT_EQ(stats.shadowDrawCallCount, 0u);
                                 EXPECT_TRUE(editor.controller().isDirty());
                                 EXPECT_TRUE(editor.controller().canUndo());
                                 ASSERT_TRUE(editor.controller().undo(app));
                                 EXPECT_TRUE(app.shadowSettings().enabled);
                                 ASSERT_TRUE(editor.controller().undo(app));
                                 EXPECT_FALSE(app.shadowSettings().enabled);
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 done = true;
                                 app.requestExit();
                             }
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

    TEST_F(EditorRenderWiringTest, LocalLightsViewControlsDebugLinesAndScreenshotPngUnderValidation)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            int step = 0;
            bool done = false;
            constexpr std::string_view pngName = "视口截图-🚀.png";
            const auto pngPath = Utils::Utf8::toFsPath(pngName);
            fs::remove(pngPath);

            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/shadows.json");
                     ASSERT_FALSE(app.scene().entityCount() == 0);
                     editor.controller().select(app.scene().entityAt(0).id);
                 },
                 [&](auto& app, const auto&) {
                     auto* propsWin = ImGui::FindWindowByName("Properties");
                     if (!propsWin || app.sceneExtent().width == 0u || app.sceneExtent().height == 0u)
                         return;
                     if (!selectInspectorTab(*propsWin, InspectorTab::Scene))
                         return;
                     switch (step)
                     {
                         case 0:
                         {
                             // 确认新面板控件 ID 存在，且切换本地阴影与辅助线开关不标脏文档。
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##shadow-csm"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##shadow-res"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##shadow-fit"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##shadow-normal-bias"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##display-skybox"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##display-bloom"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##display-bloom-threshold"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##display-bloom-intensity"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##local-light-add-point"), 0u);
                             EXPECT_NE(inspectorItemId(*propsWin, InspectorTab::Scene, "##local-light-add-spot"), 0u);

                             EXPECT_FALSE(editor.controller().isDirty());
                             editor.debugOptions().showGrid = true;
                             editor.debugOptions().showSelectionBounds = true;
                             editor.debugOptions().showLightGizmos = true;
                             editor.debugOptions().showShadowBounds = true;
                             EXPECT_FALSE(app.wireframeEnabled());
                             app.wireframeEnabled() = true;
                             EXPECT_FALSE(editor.controller().isDirty());
                             EXPECT_FALSE(editor.controller().canUndo());

                             auto cascadeShadows = app.scene().shadows();
                             cascadeShadows.enabled = true;
                             cascadeShadows.cascadeCount = 3u;
                             cascadeShadows.cascadeBlendRatio = 0.25f;
                             cascadeShadows.resolution = 2048u;
                             cascadeShadows.fitToBounds = true;
                             cascadeShadows.normalBias = 0.02f;
                             ASSERT_TRUE(editor.controller().setShadows(app, cascadeShadows));

                             const auto dbgLines =
                                 Editor::buildViewportDebugLines(app.scene(), editor.controller().selected(), editor.debugOptions());
                             EXPECT_GE(dbgLines.size(), 42u + 12u + 3u);

                             // 通过控制器添加点光/聚光并切换 ACES + Skybox + Bloom，等待下一帧完成渲染再截图。
                             ASSERT_TRUE(editor.controller().addLocalLight(app, Render::LocalLightType::Point));
                             ASSERT_TRUE(editor.controller().addLocalLight(app, Render::LocalLightType::Spot));
                             ASSERT_TRUE(editor.controller().setDisplay(
                                 app, {Render::ToneMappingMode::AcesFilmic, 0.2f, true, true, 1.0f, 0.4f}));
                             EXPECT_TRUE(editor.controller().isDirty());
                             ++step;
                             break;
                         }
                         case 1:
                         {
                             // 额外等待一帧让启用多光源、CSM 与后处理的视口图像完整提交。
                             ++step;
                             break;
                         }
                         case 2:
                         {
                             ASSERT_TRUE(editor.exportScreenshot(app, pngPath)) << editor.controller().message();
                             ASSERT_TRUE(fs::exists(pngPath));
                             EXPECT_FALSE(editor.controller().messageError());
                             EXPECT_NE(editor.controller().message().find(pngName), std::string::npos);
                             auto io = FileIO::createPlatformFileIO();
                             Resource::AssetSource cwdSource(*io, fs::current_path());
                             Resource::TextureLoader loader(cwdSource);
                             const auto loaded = loader.load(
                                 Resource::ResourceId::fromPath(Resource::ResourceType::TEXTURE, pngName), pngName);
                             const auto* tex = dynamic_cast<const Resource::TextureResource*>(loaded.get());
                             ASSERT_NE(tex, nullptr);
                             EXPECT_EQ(tex->width(), app.sceneExtent().width);
                             EXPECT_EQ(tex->height(), app.sceneExtent().height);
                             const auto& px = tex->pixels();
                             bool hasVariance = false;
                             for (size_t i = 4; i + 3 < px.size(); i += 4)
                             {
                                 if (px[i] != px[0] || px[i + 1] != px[1] || px[i + 2] != px[2])
                                 {
                                     hasVariance = true;
                                     break;
                                 }
                             }
                             EXPECT_TRUE(hasVariance);

                             const auto missingPath = "missing-screenshot-directory" / pngPath;
                             EXPECT_FALSE(editor.exportScreenshot(app, missingPath));
                             EXPECT_TRUE(editor.controller().messageError());
                             EXPECT_NE(editor.controller().message().find(pngName), std::string::npos);
                             EXPECT_TRUE(app.isOpen());

                             // 验证 Undo 连续恢复 Display 与局部光源并保持工作区可保存。
                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_EQ(app.scene().display().toneMapping, Render::ToneMappingMode::Reinhard);
                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_EQ(app.scene().lightCount(), 1u);
                             EXPECT_TRUE(app.wireframeEnabled());
                             EXPECT_TRUE(editor.debugOptions().showShadowBounds);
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
            fs::remove(pngPath);
            EXPECT_TRUE(done);
        }
        cleanValidation();
    }

    TEST_F(EditorRenderWiringTest, DisplayPopupDiagnosticsAndMemoryStatsRenderAt1280x720ReadOnly)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            int step = 0;
            bool verified = false;
            auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            enableGlfwCallbacks(handle, false);

            session.run(
                {[&](auto& app) { editor.initialize(app, "assets/scenes/mixed.json"); },
                 [&](auto& app, const auto&) {
                     if (++frame > 180)
                     {
                         ADD_FAILURE() << "Display popup diagnostics test timeout at step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* sceneWin = ImGui::FindWindowByName("Scene");
                     if (frame < 6 || !sceneWin || !app.sceneOutput().valid())
                         return;
                     if (!app.viewportStats().hasCompletedSample)
                         return;

                     const auto stats = app.viewportStats();
                     EXPECT_GT(stats.sceneDrawCount, 0u);
                     EXPECT_GT(stats.sceneDrawCallCount, 0u);
                     EXPECT_LE(stats.sceneDrawCallCount, stats.sceneDrawCount);

                     const auto mem = app.gpuMemoryStats();
                     EXPECT_GT(mem.meshCount, 0u);
                     EXPECT_GT(mem.textureCount, 0u);
                     EXPECT_GT(mem.meshBytes, 0u);
                     EXPECT_GT(mem.textureBytes, 0u);
                     EXPECT_GT(mem.renderTargetBytes, 0u);
                     EXPECT_GT(mem.uniformAndMiscBytes, 0u);
                     EXPECT_EQ(mem.totalAllocatedBytes,
                               mem.meshBytes + mem.textureBytes + mem.renderTargetBytes + mem.uniformAndMiscBytes);
                     EXPECT_EQ(mem.deviceUsageBytes.has_value(), mem.deviceBudgetBytes.has_value());

                     auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                     switch (step)
                     {
                         case 0:
                             if (popups.empty())
                                 ImGui::ActivateItemByID(sceneWin->GetID("###viewport-display"));
                             else if (auto* popup = popups.back().Window; popup && !popup->Hidden)
                             {
                                 EXPECT_EQ(popups.back().PopupId, sceneWin->GetID("Viewport display"));
                                 // 弹窗在 1280x720 下保持紧凑且不超出窗口边界。
                                 EXPECT_GE(popup->Pos.x, 0.0f);
                                 EXPECT_GE(popup->Pos.y, 0.0f);
                                 EXPECT_LE(popup->Pos.x + popup->Size.x, 1280.0f);
                                 EXPECT_LE(popup->Pos.y + popup->Size.y, 720.0f);
                                 ImGui::ActivateItemByID(popup->GetID("Pass timings"));
                                 ++step;
                             }
                             break;
                         case 1:
                             if (popups.size() >= 2 && popups.back().Window && !popups.back().Window->Hidden)
                             {
                                 auto* sub = popups.back().Window;
                                 EXPECT_LE(sub->Pos.y + sub->Size.y, 720.0f);
                                 ImGui::ClosePopupToLevel(1, true);
                                 ++step;
                             }
                             break;
                         case 2:
                             if (popups.size() == 1 && popups.back().Window && !popups.back().Window->Hidden)
                             {
                                 ImGui::ActivateItemByID(popups.back().Window->GetID("GPU memory"));
                                 ++step;
                             }
                             break;
                         case 3:
                             if (popups.size() >= 2 && popups.back().Window && !popups.back().Window->Hidden)
                             {
                                 auto* sub = popups.back().Window;
                                 EXPECT_LE(sub->Pos.y + sub->Size.y, 720.0f);
                                 ImGui::ClosePopupToLevel(1, true);
                                 ++step;
                             }
                             break;
                         case 4:
                             if (popups.size() == 1 && popups.back().Window && !popups.back().Window->Hidden)
                             {
                                 EXPECT_FALSE(editor.statsOverlayVisible());
                                 ImGui::ActivateItemByID(ImHashStr("", 0, popups.back().Window->GetID("Stats overlay")));
                                 ++step;
                             }
                             break;
                         case 5:
                             if (auto* overlayWin = ImGui::FindWindowByName("##viewport-stats-overlay");
                                 overlayWin && !overlayWin->Hidden && overlayWin->Size.x > 0.0f &&
                                 overlayWin->Size.y > 0.0f)
                             {
                                 EXPECT_TRUE(editor.statsOverlayVisible());
                                 const auto& reg = app.viewportRegion();
                                 EXPECT_GE(overlayWin->Pos.x, static_cast<float>(reg.origin.x));
                                 EXPECT_GE(overlayWin->Pos.y, static_cast<float>(reg.origin.y));
                                 EXPECT_LE(overlayWin->Pos.x + overlayWin->Size.x,
                                           static_cast<float>(reg.origin.x + reg.size.x) + 1.0f);
                                 EXPECT_LE(overlayWin->Pos.y + overlayWin->Size.y,
                                           static_cast<float>(reg.origin.y + reg.size.y) + 1.0f);
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 EXPECT_FALSE(editor.controller().canUndo());
                                 verified = true;
                                 app.requestExit();
                             }
                             break;
                     }
                 },
                 [&](auto& app) { editor.ui(app); },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(verified);
        }
        cleanValidation();
    }
}  // namespace
