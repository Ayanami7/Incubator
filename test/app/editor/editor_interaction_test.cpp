#include "editor_test_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Resource;
    using namespace Incubator::Test;
    namespace fs = std::filesystem;
    namespace NativeIO = Incubator::FileIO;

    class EditorInteractionTest : public EditorAppTest
    {};

    TEST_F(EditorInteractionTest, PrecisionSelectionSnappedGroupEditingAndAssetReloadUnderValidation)
    {
        constexpr const char* MODEL = "models/picking/corner.obj";
        fs::create_directories("assets/models/picking");
        std::ofstream("assets/models/picking/corner.obj") << R"(v -0.7 -0.7 0
v 0.7 -0.7 0
v 0.7 0 0
v 0 0 0
v 0 0.7 0
v -0.7 0.7 0
f 1 2 3 4
f 1 4 5 6
)";
        Editor::EditorView editor;
        Editor::EditorApp session(options(false, 1440, 900), userConfigDir());
        auto& controller = editor.controller();
        const std::array origins{glm::vec3(-1.15f, 0, 0), glm::vec3(1.15f, 0, 0)};
        std::array<Scene::EntityId, 2> entities;
        std::array<glm::vec3, 2> moved;
        std::optional<Render::CapturedViewportImage> unselected;
        glm::vec2 boxEnd{}, dragEnd{};
        int step = 0, frames = 0;
        bool reloaded = false, done = false;
        session.run({
            [&](auto& app) {
                editor.initialize(app, "");
                editor.debugOptions() = {false, false, false, true};
                for (const auto& origin : origins)
                    ASSERT_TRUE(controller.addModel(app, MODEL, Scene::Transform(origin, {1, 0, 0, 0}, {1, 1, 1})));
                app.scene().setCamera(Scene::Camera({0, 0, 6}));
                ASSERT_TRUE(controller.save(app, "picking-session.json"));
                ASSERT_TRUE(controller.load(app, "picking-session.json"));
                ASSERT_EQ(app.scene().entities().size(), entities.size());
                for (size_t i = 0; i < entities.size(); ++i)
                    entities[i] = app.scene().entities()[i].id;
                controller.select(app, {});
                controller.setSnapSettings({true, 0.25f});
                ASSERT_TRUE(controller.browseDirectory("models/picking"));
                hookWindowCallbacks(static_cast<GLFWwindow*>(app.window().getNativeHandle()));
            },
            [&](auto& app, const auto&) {
                if (++frames > 100)
                {
                    ADD_FAILURE() << "编辑闭环超时，交互步骤 " << step << "，重载完成 " << reloaded;
                    app.requestExit();
                }
            },
            [&](auto& app) {
                editor.ui(app);
                if (step != 8)
                    return;
                ImGui::SetWindowFocus("Assets");
                using enum Editor::AssetThumbnailState;
                const auto preview = app.thumbnails().find(MODEL);
                if (preview.state != Ready)
                    return;
                if (!reloaded)
                {
                    ASSERT_TRUE(controller.reloadAsset(app, MODEL));
                    EXPECT_EQ(app.thumbnails().find(MODEL).state, Missing);
                    reloaded = true;
                    return;
                }
                EXPECT_NE(preview.textureId, 0u);
                done = true;
                app.requestExit();
            },
            [&](auto& app) { controller.cancelInteraction(app); },
            [&](auto& app, auto extent, const auto&) {
                const auto& region = app.viewportRegion();
                if (frames <= 3 || step >= 8 || !extent.width || !extent.height)
                    return;
                const auto camera = app.scene().camera().matrices(extent);
                const auto project = [&](const glm::vec3& point) {
                    const auto p = camera.projection * camera.view * glm::vec4(point, 1);
                    const glm::vec2 origin(region.origin.x, region.origin.y);
                    const glm::vec2 size(region.size.x, region.size.y);
                    return origin + (glm::vec2(p) / p.w * 0.5f + 0.5f) * size;
                };
                const auto send = [&](glm::vec2 position, bool pressed, bool down, bool released) {
                    editor.input(app, extent, makeViewportInput(region, position, false, pressed, down, released));
                };
                const auto checkSelection = [&] {
                    EXPECT_EQ(controller.selectedEntities().size(), entities.size());
                    for (const auto id : entities)
                        EXPECT_NE(std::ranges::find(controller.selectedEntities(), id),
                                  controller.selectedEntities().end());
                };
                switch (step)
                {
                    case 0: {
                        const auto notch = project(origins[0] + glm::vec3(0.4f, 0.4f, 0));
                        send(notch, true, true, false);
                        send(notch, false, false, true);
                        EXPECT_TRUE(controller.selectedEntities().empty());
                        break;
                    }
                    case 1: {
                        unselected = app.renderer().captureLastSceneViewport();
                        ASSERT_TRUE(unselected);
                        const auto surface = project(origins[0] + glm::vec3(-0.4f, 0.4f, 0));
                        send(surface, true, true, false);
                        send(surface, false, false, true);
                        EXPECT_EQ(controller.selected(), entities[0]);
                        break;
                    }
                    case 2: {
                        const auto boxStart = project({-2.15f, 1.0f, 0});
                        boxEnd = project({2.15f, -1.0f, 0});
                        send(boxStart, true, true, false);
                        send(boxEnd, false, true, false);
                        EXPECT_EQ(controller.selectedEntities().size(), 1u);
                        break;
                    }
                    case 3:
                        send(boxEnd, false, false, true);
                        checkSelection();
                        break;
                    case 4: {
                        const auto outlined = app.renderer().captureLastSceneViewport();
                        ASSERT_TRUE(outlined && outlined->extent == unselected->extent);
                        std::array<size_t, 2> outlinePixels{};
                        for (size_t i = 0; i < outlined->rgba8.size(); i += 4)
                        {
                            const auto* pixel = &outlined->rgba8[i];
                            if (pixel[0] > 240 && pixel[1] > 150 && pixel[1] < 225 && pixel[2] < 90 &&
                                !std::equal(pixel, pixel + 4, &unselected->rgba8[i]))
                                ++outlinePixels[i / 4 % extent.width >= extent.width / 2];
                        }
                        EXPECT_GT(outlinePixels[0], 20u);
                        EXPECT_GT(outlinePixels[1], 20u);
                        const auto gizmo = Editor::projectGizmo(app.scene(), controller.selectedEntities(),
                                                               controller.selected(), controller.gizmoMode(),
                                                               extent, region);
                        ASSERT_TRUE(gizmo.visible);
                        EXPECT_EQ(gizmo.origin, (origins[0] + origins[1]) / 2.0f);
                        const auto axis = std::ranges::find(gizmo.segments, Editor::GizmoAxis::X,
                                                            &Editor::GizmoSegment::axis);
                        ASSERT_NE(axis, gizmo.segments.end());
                        const auto start = (axis->segment.start + axis->segment.end) * 0.5f;
                        dragEnd = start + project({0.6f, 0, 0}) - project({0, 0, 0});
                        send(start, true, true, false);
                        EXPECT_TRUE(controller.gizmoDragging());
                        break;
                    }
                    case 5:
                        send(dragEnd, false, true, false);
                        for (size_t i = 0; i < entities.size(); ++i)
                        {
                            const auto* entity = app.scene().find(entities[i]);
                            ASSERT_NE(entity, nullptr);
                            moved[i] = entity->transform.position();
                            EXPECT_EQ(moved[i], origins[i] + glm::vec3(0.5f, 0, 0));
                        }
                        break;
                    case 6:
                        send(dragEnd, false, false, true);
                        ASSERT_TRUE(controller.undo(app));
                        EXPECT_FALSE(controller.canUndo());
                        checkSelection();
                        for (size_t i = 0; i < entities.size(); ++i)
                            EXPECT_EQ(app.scene().find(entities[i])->transform.position(), origins[i]);
                        ASSERT_TRUE(controller.redo(app));
                        checkSelection();
                        for (size_t i = 0; i < entities.size(); ++i)
                            EXPECT_EQ(app.scene().find(entities[i])->transform.position(), moved[i]);
                        break;
                    case 7:
                        controller.deleteSelected(app);
                        EXPECT_TRUE(app.scene().entities().empty());
                        ASSERT_TRUE(controller.undo(app));
                        checkSelection();
                        ASSERT_TRUE(controller.redo(app));
                        EXPECT_TRUE(app.scene().entities().empty());
                        break;
                }
                ++step;
            },
            [&](auto& app) { editor.layout(app); }});
        EXPECT_TRUE(done);
        EXPECT_EQ(session.thumbnails().size(), 0u);
        cleanValidation();
    }

    TEST_F(EditorInteractionTest, ViewportClickSelectsSharedInstancesAndPopupBlocksSelection)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
        Editor::EditorView editor;
        std::array<glm::vec2, 3> points{};
        std::array<bool, 3> found{};
        Scene::EntityId first, second;
        ImVec2 popupPoint{};
        int stage = 0, frames = 0;
        bool issued = false, opened = false, sceneTabEntered = false;
        session.run({[&](auto& app) {
                         editor.initialize(app, "assets/scenes/mixed.json");
                         EditorTest::setSharedEditorScene(app, editor, false);
                         first = app.scene().entities()[0].id;
                         second = app.scene().entities()[1].id;
                         editor.controller().select({});
                         enableGlfwCallbacks(static_cast<GLFWwindow*>(app.window().getNativeHandle()));
                     },
                     [&](auto& app, const auto&) {
                         if (frames == 3) ImGui::SetWindowFocus("Objects");
                         if (++frames > 180) { ADD_FAILURE() << "视口点选与弹窗拦截超时 stage=" << stage; app.requestExit(); return; }
                         const auto& reg = app.viewportRegion();
                         if (frames < 5 || issued || reg.size.x <= 0 || reg.size.y <= 0) return;
                         if (!sceneTabEntered)
                         {
                             auto* inspector = ImGui::FindWindowByName("Properties");
                             sceneTabEntered = inspector && selectInspectorTab(*inspector, InspectorTab::Scene);
                             if (!sceneTabEntered)
                                 return;
                         }
                         if (!found[0] || !found[1] || !found[2])
                         {
                             for (int y = 1; y < 20; ++y)
                                 for (int x = 1; x < 20; ++x)
                                 {
                                     const glm::vec2 p(x / 20.0f, y / 20.0f);
                                     const auto hit = app.scene().pick(app.sceneExtent(), p);
                                     const int idx = !hit ? 2 : hit->id == first ? 0 : hit->id == second ? 1 : -1;
                                     if (idx >= 0 && !found[idx]) { points[idx] = p; found[idx] = true; }
                                 }
                             if (!found[0] || !found[1] || !found[2]) return;
                         }
                         auto& io = ImGui::GetIO();
                         if (stage < 6)
                         {
                             const auto p = points[stage / 2];
                             io.AddMousePosEvent(float(reg.origin.x + p.x * reg.size.x), float(reg.origin.y + p.y * reg.size.y));
                             io.AddMouseButtonEvent(0, stage % 2 == 0);
                             issued = true;
                         }
                         else if (stage < 8 && popupPoint.x > 0)
                         {
                             io.AddMousePosEvent(popupPoint.x, popupPoint.y);
                             io.AddMouseButtonEvent(0, stage == 6);
                             issued = true;
                         }
                     },
                     [&](auto& app) {
                         editor.ui(app);
                         if (sceneTabEntered)
                         {
                             auto* inspector = ImGui::FindWindowByName("Properties");
                             EXPECT_TRUE(inspector && inspectorTabVisible(*inspector, InspectorTab::Scene));
                         }
                         if (stage >= 6)
                         {
                             if (!opened) { ImGui::OpenPopup("Selection blocker"); opened = true; }
                             if (ImGui::BeginPopupModal("Selection blocker", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
                             {
                                 ImGui::TextUnformatted("弹窗内点击不能选择场景");
                                 const auto pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
                                 popupPoint = {pos.x + size.x * 0.5f, pos.y + size.y * 0.5f};
                                 ImGui::EndPopup();
                             }
                         }
                     },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) {
                         editor.input(app, extent, input);
                         if (issued && ((stage % 2 == 0 && input.select.pressed) || (stage % 2 == 1 && input.select.released)))
                         {
                             if (stage == 1) EXPECT_EQ(editor.controller().selected(), first);
                             if (stage == 3) EXPECT_EQ(editor.controller().selected(), second);
                             if (stage == 5) { EXPECT_FALSE(editor.controller().selected().valid()); editor.controller().select(first); }
                             if (stage == 6 || stage == 7) { EXPECT_TRUE(input.captureMouse && editor.controller().selected() == first); }
                             issued = false;
                             if (++stage == 8)
                             {
                                 // 在同一会话收尾验证输入竞争拦截、DPI 逻辑坐标一致性与加载失败保留/成功清空语义。
                                 const auto reg = app.viewportRegion();
                                 const auto pt = points[1];
                                 const glm::vec2 screenPos{reg.origin.x + pt.x * reg.size.x, reg.origin.y + pt.y * reg.size.y};
                                 const auto press = makeViewportInput(reg, screenPos, false, true, true, false);
                                 const auto held = makeViewportInput(reg, screenPos, false, false, true, false);
                                 const auto release = makeViewportInput(reg, screenPos, false, false, false, true);
                                 const auto preserved = [&] { EXPECT_EQ(editor.controller().selected(), first); };
                                 const auto clickWithModifier = [&](glm::vec2 point, bool shift, bool ctrl) {
                                     const glm::vec2 position(reg.origin.x + point.x * reg.size.x,
                                                              reg.origin.y + point.y * reg.size.y);
                                     auto modifiedPress = makeViewportInput(reg, position, false, true, true, false);
                                     modifiedPress.keyShift = shift;
                                     modifiedPress.keyCtrl = ctrl;
                                     editor.controller().input(app, extent, modifiedPress, 6.0f);
                                     editor.controller().input(app, extent,
                                         makeViewportInput(reg, position, false, false, false, true), 6.0f);
                                 };
                                 editor.controller().select(first);
                                 clickWithModifier(points[1], true, false);
                                 EXPECT_TRUE(std::ranges::equal(editor.controller().selectedEntities(),
                                                                std::array{first, second}));
                                 EXPECT_EQ(editor.controller().selected(), second);
                                 clickWithModifier(points[0], false, true);
                                 EXPECT_TRUE(std::ranges::equal(editor.controller().selectedEntities(),
                                                                std::array{second}));
                                 editor.controller().select(first);

                                 auto outsidePress = press;
                                 outsidePress.captureMouse = true;
                                 editor.input(app, extent, outsidePress);
                                 editor.input(app, extent, release);
                                 preserved();
                                 editor.input(app, extent, press);
                                 auto outsideHeld = held;
                                 outsideHeld.captureMouse = true;
                                 editor.input(app, extent, outsideHeld);
                                 editor.input(app, extent, release);
                                 preserved();

                                 editor.input(app, extent, press);
                                 auto dragged = held;
                                 dragged.selectDragDistanceSquared = 10000;
                                 editor.input(app, extent, dragged);
                                 editor.input(app, extent, release);
                                 preserved();

                                 for (int b = 0; b < 2; ++b)
                                 {
                                     editor.input(app, extent, press);
                                     auto cam = held;
                                     (b == 0 ? cam.rotate : cam.pan) = {true, true, false};
                                     editor.input(app, extent, cam);
                                     editor.input(app, extent, release);
                                     preserved();
                                     editor.controller().cancelInteraction(app);
                                 }
                                 editor.input(app, extent, press);
                                 editor.controller().cancelInteraction(app);
                                 editor.input(app, extent, release);
                                 preserved();

                                 for (float dpi : {1.0f, 1.5f, 2.0f})
                                 {
                                     editor.controller().select(first);
                                     const Render::FrameExtent pixels{uint32_t(extent.width * dpi),
                                                                      uint32_t(extent.height * dpi)};
                                     editor.input(app, pixels, press);
                                     editor.input(app, pixels, release);
                                     EXPECT_EQ(editor.controller().selected(), second);
                                 }
                                 editor.controller().select(first);
                                 editor.input(app, extent, press);
                                 EXPECT_FALSE(editor.controller().load(app, "missing-scene.json"));
                                 EXPECT_EQ(editor.controller().selected(), first);
                                 editor.input(app, extent, release);
                                 EXPECT_EQ(editor.controller().selected(), second);
                                 editor.input(app, extent, press);
                                 EXPECT_TRUE(editor.controller().load(app, "assets/scenes/mixed.json"));
                                 EXPECT_FALSE(editor.controller().selected().valid());
                                 editor.input(app, extent, release);
                                 EXPECT_FALSE(editor.controller().selected().valid());
                                 app.requestExit();
                             }
                         }
                     },
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(stage, 8);
        cleanValidation();
    }

    TEST_F(EditorInteractionTest, SelectionOverlayFollowsSameFrameEditsOrderAndSavesReviewCaptures)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
        auto editor = std::make_shared<Editor::EditorView>();
        Render::SceneOutput previous;
        WindowCapture::Image unselectedScene, selectedScene;
        Render::Detail::RendererReviewAccess::ResourceCounts baseline{};
        Scene::EntityId target;
        int frame = 0;

        auto captureScene = [&](Editor::EditorApp& app) {
            WindowCapture::Image image;
            const auto extent = previous.extent();
            image.width = int(extent.width);
            image.height = int(extent.height);
            Render::Detail::RendererReviewAccess::withSceneOutput(
                app.renderer(), previous, [&](const auto& device, const auto& targetImage) {
                    image.rgba = TextureGpuReview::captureMip(device, targetImage, 0, {extent.width, extent.height});
                });
            return image;
        };

        session.run(
            {[&](auto& app) {
                 editor->initialize(app, "assets/scenes/shadows.json");
                 // 本用例专测 ImGui 二维选中叠加层不改写离屏场景图，显式关闭 3D 选中包围盒线框与选中轮廓描边。
                 editor->debugOptions().showSelectionBounds = false;
                 editor->debugOptions().showSelectionOutline = false;
                 EXPECT_TRUE(app.shadowSettings().enabled);
                 ASSERT_GE(app.scene().entities().size(), 2u);
                 target = app.scene().entities()[0].id;
                 baseline = Render::Detail::RendererReviewAccess::resourceCounts(app.renderer());
             },
             [&](auto& app, const auto&) {
                 ++frame;
                 if (frame == 4) unselectedScene = captureScene(app);
                 else if (frame == 5) { selectedScene = captureScene(app); EXPECT_EQ(selectedScene.rgba, unselectedScene.rgba); }
                 else if (frame >= 11) app.requestExit();
             },
             [&](auto& app) {
                 auto* sceneList = app.sceneDrawList();
                 const int beforeVtx = sceneList ? sceneList->VtxBuffer.Size : 0;
                 if (frame == 4) editor->controller().select(target);
                 else if (frame == 5)
                 {
                     auto pose = app.scene().find(target)->transform;
                     pose.setPosition(pose.position() + glm::vec3(0.45f, 0.25f, 0.15f));
                     pose.setRotation(glm::angleAxis(glm::radians(35.0f), glm::vec3(0, 1, 0)) * pose.rotation());
                     pose.setScale(pose.scale() * glm::vec3(1.25f, 0.9f, 1.15f));
                     ASSERT_TRUE(app.scene().setTransform(target, pose));
                 }
                 else if (frame == 6) { auto cam = app.scene().camera(); cam.setPosition(cam.position() + glm::vec3(0.8f, 0.4f, -0.8f)); app.scene().setCamera(cam); editor->controller().beginOpen(); }
                 else if (frame == 7) { editor->controller().cancelFileAction(); ASSERT_TRUE(app.scene().setVisible(target, false)); }
                 else if (frame == 8) { ASSERT_TRUE(app.scene().setVisible(target, true)); glfwSetWindowSize(static_cast<GLFWwindow*>(app.window().getNativeHandle()), 1024, 640); }
                 else if (frame == 10)
                 {
                     editor->controller().deleteSelected(app);
                     ASSERT_TRUE(editor->controller().save(app, "overlay-saved.json"));
                     std::ifstream file("overlay-saved.json");
                     const std::string json((std::istreambuf_iterator<char>(file)), {});
                     EXPECT_TRUE(json.find("selected") == std::string::npos && json.find("overlay") == std::string::npos);
                 }
                 editor->ui(app);
                 const int afterVtx = sceneList ? sceneList->VtxBuffer.Size : 0;
                 EXPECT_EQ(ImGui::GetForegroundDrawList()->VtxBuffer.Size, 0);
                 if (frame == 3 || frame == 7 || frame == 10)
                 {
                     EXPECT_EQ(afterVtx, beforeVtx);
                     if (frame == 7) EXPECT_EQ(editor->controller().selected(), target);
                     if (frame == 10) EXPECT_FALSE(editor->controller().selected().valid());
                 }
                 else if (frame == 4 || frame == 5 || frame == 6)
                 {
                     ASSERT_NE(sceneList, nullptr);
                     EXPECT_GT(afterVtx, beforeVtx);
                     EXPECT_FALSE(Editor::projectSelectionBox(app.scene(), editor->controller().selected(), app.sceneExtent(), app.viewportRegion()).empty());
                 }
                 const auto counts = Render::Detail::RendererReviewAccess::resourceCounts(app.renderer());
                 EXPECT_TRUE(counts.meshes == baseline.meshes && counts.textures == baseline.textures && counts.materials == baseline.materials);
                 previous = app.renderer().prepareSceneTarget(app.sceneExtent());
                 glfwWaitEventsTimeout(0.04);
             },
             [editor](auto& app) { editor->controller().cancelInteraction(app); },
             [editor](auto& app, auto extent, const auto& input) { editor->input(app, extent, input); },
             [editor](auto& app) { editor->layout(app); }});
        cleanValidation();
    }

    TEST_F(EditorInteractionTest, MultiInstanceClickRenameDuplicateDeleteSaveAndRestore)
    {
        copyShowcaseModels();
        auto state = std::make_shared<Lifetime>();
        Editor::EditorApp session(options(false, 1280, 800), std::make_unique<TrackedFileIO>(state), userConfigDir());
        Editor::EditorView editor;
        std::array<glm::vec2, 2> points{};
        std::array<bool, 2> found{};
        Scene::EntityId first, second, copy, uiCopy;
        std::shared_ptr<const Model::PreparedModel> sharedModel;
        size_t opensBeforeDuplicate = 0, uploadsBeforeDuplicate = 0;
        int stage = 0, frames = 0;
        bool issued = false;

        session.run(
            {[&](auto& app) {
                 // 验证旧 JSON v1（无 name 字段）可兼容加载且不保留选择。
                 editor.initialize(app, "assets/scenes/mixed.json");
                 EXPECT_FALSE(editor.controller().selected().valid());
                 EditorTest::setSharedEditorScene(app, editor, false);
                 first = app.scene().entities()[0].id;
                 second = app.scene().entities()[1].id;
                 sharedModel = app.scene().find(first)->model;
                 EXPECT_EQ(app.scene().find(second)->model, sharedModel);
                 editor.controller().select({});
                 enableGlfwCallbacks(static_cast<GLFWwindow*>(app.window().getNativeHandle()));
             },
             [&](auto& app, const auto&) {
                 if (++frames > 150)
                 {
                     ADD_FAILURE() << "多实例交互流程超时";
                     app.requestExit();
                     return;
                 }
                 const auto& region = app.viewportRegion();
                 if (frames < 5 || issued || region.size.x <= 0 || region.size.y <= 0)
                     return;
                 if (stage < 2 && (!found[0] || !found[1]))
                 {
                     // 底栏缩短视口后模型的屏幕投影更小，用更密的采样找到两个实例。
                     constexpr int samples = 48;
                     for (int y = 1; y < samples; ++y)
                         for (int x = 1; x < samples; ++x)
                         {
                             const glm::vec2 p(float(x) / samples, float(y) / samples);
                             const auto hit = app.scene().pick(app.sceneExtent(), p);
                             const int idx = hit && hit->id == first ? 0 : hit && hit->id == second ? 1 : -1;
                             if (idx >= 0 && !found[idx])
                             {
                                 points[idx] = p;
                                 found[idx] = true;
                             }
                         }
                     if (!found[0] || !found[1])
                         return;
                 }
                 if (stage == 0 || stage == 1 || stage == 4 || stage == 5)
                 {
                     const auto p = points[stage < 2 ? 0 : 1];
                     auto& io = ImGui::GetIO();
                     io.AddMousePosEvent(float(region.origin.x + p.x * region.size.x),
                                         float(region.origin.y + p.y * region.size.y));
                     io.AddMouseButtonEvent(0, stage == 0 || stage == 4);
                     issued = true;
                 }
             },
             [&](auto& app) {
                 if (stage == 2)
                 {
                     auto* inspector = ImGui::FindWindowByName("Properties");
                     ASSERT_NE(inspector, nullptr);
                     auto& ctx = *ImGui::GetCurrentContext();
                     ctx.NavActivateId = ctx.NavActivateDownId =
                         inspectorItemId(*inspector, InspectorTab::Object, "Duplicate");
                 }
                 editor.ui(app);
                 if (stage == 2)
                 {
                     // 独家边界 #2：通过 Properties Duplicate 按钮与 duplicateSelected 共享底层 PreparedModel 且 0 GPU 上传。
                     uiCopy = editor.controller().selected();
                     ASSERT_NE(uiCopy, first);
                     EXPECT_EQ(app.scene().find(uiCopy)->model, sharedModel);
                     stage = 3;
                 }
                 else if (stage == 3)
                 {
                     editor.controller().select(first);
                     ASSERT_TRUE(app.scene().setName(first, "主实例 ##"));
                     ASSERT_TRUE(app.scene().setVisible(first, false));
                     opensBeforeDuplicate = state->opens;
                     uploadsBeforeDuplicate = count("Uploaded mesh:");
                     copy = editor.controller().duplicateSelected(app);
                     ASSERT_TRUE(copy.valid() && copy != first);
                     EXPECT_EQ(editor.controller().selected(), copy);
                     EXPECT_EQ(app.scene().find(copy)->name, "主实例 ## 副本");
                     EXPECT_EQ(app.scene().find(copy)->model, sharedModel);
                     EXPECT_FALSE(app.scene().find(copy)->visible);
                     EXPECT_EQ(state->opens, opensBeforeDuplicate);
                     EXPECT_EQ(count("Uploaded mesh:"), uploadsBeforeDuplicate);
                     ASSERT_TRUE(app.scene().setTransform(
                         copy, Scene::Transform({0.0f, 1.8f, 0.0f}, {1, 0, 0, 0}, {-1, 0, 2})));
                     stage = 4;
                 }
                 else if (stage == 6)
                 {
                     ASSERT_EQ(editor.controller().selected(), second);
                     editor.controller().deleteSelected(app);
                     EXPECT_TRUE(!editor.controller().selected().valid() && app.scene().find(second) == nullptr);
                     ASSERT_TRUE(editor.controller().save(app, "multi-instance-saved.json"));
                     ASSERT_TRUE(editor.controller().load(app, "multi-instance-saved.json"));
                     EXPECT_FALSE(editor.controller().selected().valid());
                     ASSERT_EQ(app.scene().entities().size(), 3u);
                     const auto& es = app.scene().entities();
                     EXPECT_TRUE(es[1].model == sharedModel && es[2].model == sharedModel &&
                                 count("Uploaded mesh:") == uploadsBeforeDuplicate);
                     ASSERT_TRUE(editor.controller().load(app, "assets/scenes/mixed.json"));
                     EXPECT_TRUE(!editor.controller().selected().valid() && app.scene().entities().size() == 2u);
                     app.requestExit();
                 }
             },
             [&](auto& app) { editor.controller().cancelInteraction(app); },
             [&](auto& app, auto extent, const auto& input) {
                 editor.input(app, extent, input);
                 if (issued && (((stage == 0 || stage == 4) && input.select.pressed) ||
                                ((stage == 1 || stage == 5) && input.select.released)))
                 {
                     if (stage == 1) EXPECT_EQ(editor.controller().selected(), first);
                     if (stage == 5) EXPECT_EQ(editor.controller().selected(), second);
                     ++stage;
                     issued = false;
                 }
             },
             [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(stage, 6);
        cleanValidation();
    }

    TEST_F(EditorInteractionTest, UiInputAdapterAndOrbitCameraBatches)
    {
        auto native = Window::createPlatformWindow({"Input integration", 640, 480, true, false});
        auto* handle = static_cast<GLFWwindow*>(native->getNativeHandle());
        enableGlfwCallbacks(handle, false);
        {
            Render::Integration::ImGuiRenderer ui(*native);
            const auto sampled = [&] {
                return std::tuple{
                    glfwSetMouseButtonCallback(handle, nullptr), glfwSetCursorPosCallback(handle, nullptr),
                    glfwSetKeyCallback(handle, nullptr), glfwSetScrollCallback(handle, nullptr),
                    glfwSetCharCallback(handle, nullptr), glfwSetWindowFocusCallback(handle, nullptr)};
            }();
            const auto [mouse, position, key, scroll, character, uiFocus] = sampled;
            glfwSetMouseButtonCallback(handle, mouse);
            glfwSetCursorPosCallback(handle, position);
            glfwSetKeyCallback(handle, key);
            glfwSetScrollCallback(handle, scroll);
            glfwSetCharCallback(handle, character);
            glfwSetWindowFocusCallback(handle, uiFocus);

            auto& io = ImGui::GetIO();
            io.DisplaySize = {640, 480};
            io.DeltaTime = 1.0f / 60;
            unsigned char* pixels; int w, h;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
            App::UiInputAdapter adapter;
            App::OrbitCamera orbit;
            Scene::Camera camera({0, 0, 6});
            int characters = 0, focusPresses = 0;
            Input::PointerValue wheel;
            bool focusText = false;
            char text[32]{};
            const auto sample = [&](bool advanceFrame = false) {
                if (advanceFrame) native->beginInputFrame();
                ImGui::NewFrame();
                characters += io.InputQueueCharacters.Size;
                const auto result = adapter.sample(native->input());
                if (advanceFrame) orbit.apply(camera, result, {640, 480});
                focusPresses += result.focusPressed;
                wheel.x += result.scroll.x;
                wheel.y += result.scroll.y;
                ImGui::SetNextWindowPos({0, 0});
                ImGui::SetNextWindowSize({200, 200});
                ImGui::Begin("Panel");
                if (focusText) ImGui::SetKeyboardFocusHere();
                ImGui::InputText("Text", text, sizeof(text));
                ImGui::End();
                ImGui::EndFrame();
                return result;
            };

            position(handle, 100, 100);
            sample(); sample();
            mouse(handle, 0, GLFW_PRESS, 0);
            sample();
            native->beginInputFrame();
            mouse(handle, 0, GLFW_RELEASE, 0);
            position(handle, 300, 300);
            mouse(handle, 1, GLFW_PRESS, 0);
            EXPECT_TRUE(native->input().mouseButton(Input::MouseButton::Right).pressed && !sample().rotate.pressed);
            native->beginInputFrame();
            const auto delayed = sample();
            EXPECT_TRUE(delayed.rotate.pressed && !delayed.captureMouse);
            EXPECT_FALSE(orbit.apply(camera, delayed, {640, 480}));
            position(handle, 320, 300);
            EXPECT_TRUE(orbit.apply(camera, sample(), {640, 480}));
            const auto dragged = camera.position();
            mouse(handle, 1, GLFW_RELEASE, 0);
            key(handle, GLFW_KEY_F, 0, GLFW_PRESS, 0);
            scroll(handle, 1, 2);
            character(handle, 'x');
            for (int i = 0; i < 4; ++i) sample();
            EXPECT_TRUE(characters == 1 && focusPresses == 1 && wheel.x == 1 && wheel.y == 2);
            key(handle, GLFW_KEY_F, 0, GLFW_RELEASE, 0);
            adapter.cancel(); orbit.cancel();
            uiFocus(handle, GLFW_FALSE); uiFocus(handle, GLFW_TRUE);
            EXPECT_TRUE(native->input().focusLost());
            for (int i = 0; i < 5; ++i) EXPECT_FALSE(orbit.apply(camera, sample(), {640, 480}));
            EXPECT_EQ(camera.position(), dragged);

            // 验证三批排队（按下/释放/位移）不按帧数猜按住、平移手势及失焦排队边沿恢复。
            camera = Scene::Camera({0, 0, 6});
            position(handle, 300, 300);
            sample(true);
            mouse(handle, 2, GLFW_PRESS, 0);
            mouse(handle, 2, GLFW_RELEASE, 0);
            position(handle, 320, 300);
            const auto p1 = sample(true), p2 = sample(true), p3 = sample(true);
            EXPECT_TRUE(p1.pan.pressed && !p1.pan.released && p2.pan.released && p3.delta.x == 20);
            EXPECT_EQ(camera.position(), glm::vec3(0, 0, 6));
            mouse(handle, 2, GLFW_PRESS, 0);
            ASSERT_TRUE(sample(true).pan.pressed);
            position(handle, 340, 300);
            EXPECT_TRUE(sample(true).delta.x == 20 && camera.position() != glm::vec3(0, 0, 6));
            mouse(handle, 2, GLFW_RELEASE, 0);
            ASSERT_TRUE(sample(true).pan.released);

            const auto canceled = camera;
            adapter.cancel(); orbit.cancel();
            uiFocus(handle, GLFW_FALSE); uiFocus(handle, GLFW_TRUE);
            for (int i = 0; i < 2; ++i) { mouse(handle, 1, GLFW_PRESS, 0); mouse(handle, 1, GLFW_RELEASE, 0); }
            for (int i = 0; i < 4; ++i)
            {
                EXPECT_FALSE(sample(true).rotate.pressed);
                EXPECT_TRUE(camera.position() == canceled.position() && camera.rotation() == canceled.rotation());
            }
            EXPECT_FALSE(sample(true).rotate.down);
            mouse(handle, 1, GLFW_PRESS, 0);
            ASSERT_TRUE(sample(true).rotate.pressed);
            position(handle, 360, 310);
            EXPECT_TRUE(sample(true).delta.x == 20 && camera.rotation() != canceled.rotation());
            mouse(handle, 1, GLFW_RELEASE, 0);
            ASSERT_TRUE(sample(true).rotate.released);

            position(handle, 100, 100);
            sample(); sample();
            scroll(handle, 0, 1);
            EXPECT_TRUE(sample().captureMouse);
            focusText = true; sample();
            focusText = false; sample();
            key(handle, GLFW_KEY_F, 0, GLFW_PRESS, 0);
            const auto typing = sample();
            EXPECT_TRUE(typing.captureKeyboard && typing.focusPressed);
        }
    }

    TEST_F(EditorInteractionTest, SceneViewportLayoutOrbitDragPanAndFocus)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(), userConfigDir());
            int frame = 0;
            bool open = true;
            Render::FrameExtent first{};
            session.run({[&](auto& app) {
                             const auto model = Model::prepareModel(app.renderer(), GLTF);
                             app.scene().createEntity(model);
                             app.scene().setCamera(Scene::Camera({0, 0, 3}));
                             EXPECT_TRUE(app.shadowSettings().enabled);
                         },
                         [&](auto& app, const auto&) {
                             if (++frame >= 8) app.requestExit();
                         },
                         [&](auto& app) {
                             if (frame == 1) first = app.sceneExtent();
                             if (frame == 2) EXPECT_NE(app.sceneExtent(), first);
                             if (frame == 3 || frame == 4) EXPECT_EQ(app.sceneExtent(), Render::FrameExtent{});
                             if (frame >= 5) EXPECT_GT(app.sceneExtent().width, 0u);
                             app.scene().setTransform(app.scene().entities()[0].id,
                                                      Scene::Transform({float(frame) * 0.01f, 0, 0}));
                         },
                         {}, {},
                         [&](auto& app) {
                             open = frame != 3;
                             if (frame > 1) ImGui::SetWindowSize("Viewport", {float(400 + frame * 10), 300});
                             ImGui::SetWindowCollapsed("Viewport", frame == 4);
                             app.sceneViewport("Viewport", &open);
                         }});
            EXPECT_EQ(frame, 8);
            EXPECT_EQ(count("Created shadow target:"), 2u);
        }
        {
            Editor::EditorApp session(options(), userConfigDir());
            Editor::EditorView editor;
            GLFWmousebuttonfun mouse = nullptr;
            GLFWcursorposfun cursor = nullptr;
            GLFWwindowfocusfun focus = nullptr;
            App::ViewportRegion region;
            Scene::Camera replaced, canceled;
            glm::quat moved{};
            int frame = -1, cancellations = 0, beforeFocusLoss = 0;
            session.run({[&](auto& app) {
                             editor.initialize(app, "assets/scenes/mixed.json");
                             EditorTest::setSharedEditorScene(app, editor, false);
                             const auto id = editor.controller().selected();
                             const auto camPos = app.scene().camera().position();
                             App::UiInput in;
                             in.focusPressed = true;
                             in.captureKeyboard = true;
                             editor.input(app, {800, 600}, in);
                             EXPECT_EQ(app.scene().camera().position(), camPos);
                             editor.controller().select({});
                             EXPECT_FALSE(editor.controller().focusSelected(app, {800, 600}));
                             editor.controller().select(id);
                             in.captureKeyboard = false;
                             editor.input(app, {800, 600}, in);
                             EXPECT_NE(app.scene().camera().position(), camPos);
                             editor.controller().resetCamera(app);
                             EXPECT_EQ(app.scene().camera().position(), glm::vec3(0, 0, 6));
                             const auto hooks = hookWindowCallbacks(static_cast<GLFWwindow*>(app.window().getNativeHandle()));
                             mouse = hooks.mouse; cursor = hooks.cursor; focus = hooks.focus;
                         },
                         [&](auto& app, const auto&) {
                             auto* h = static_cast<GLFWwindow*>(app.window().getNativeHandle());
                             switch (++frame)
                             {
                                 case 1: cursor(h, region.origin.x + 40, region.origin.y + 40); break;
                                 case 2: mouse(h, 1, GLFW_PRESS, 0); break;
                                 case 3: cursor(h, region.origin.x + 60, region.origin.y + 40); break;
                                 case 4:
                                     EXPECT_NE(app.scene().camera().rotation(), glm::quat(1, 0, 0, 0));
                                     moved = app.scene().camera().rotation();
                                     cursor(h, region.origin.x - 30, region.origin.y + 40);
                                     break;
                                 case 5: EXPECT_NE(app.scene().camera().rotation(), moved); break;
                                 case 6: {
                                     auto s = std::make_unique<Scene::Scene>();
                                     s->setCamera(Scene::Camera({0, 0, 8}));
                                     app.setScene(std::move(s));
                                     replaced = app.scene().camera();
                                     break;
                                 }
                                 case 7: cursor(h, region.origin.x + 80, region.origin.y + 50); break;
                                 case 8: EXPECT_EQ(app.scene().camera().rotation(), replaced.rotation()); mouse(h, 1, GLFW_RELEASE, 0); break;
                                 case 9: cursor(h, 500, 300); break;
                                 case 10: mouse(h, 2, GLFW_PRESS, 0); break;
                                 case 11: cursor(h, 520, 300); break;
                                 case 12: EXPECT_NE(app.scene().camera().position(), replaced.position()); mouse(h, 2, GLFW_RELEASE, 0); break;
                                 case 13: canceled = app.scene().camera(); beforeFocusLoss = cancellations; focus(h, GLFW_FALSE); break;
                                 case 14: focus(h, GLFW_TRUE); break;
                                 case 15:
                                     cursor(h, 520, 300);
                                     EXPECT_TRUE(app.scene().camera().position() == canceled.position() &&
                                                 app.scene().camera().rotation() == canceled.rotation());
                                     break;
                                 case 16: mouse(h, 1, GLFW_PRESS, 0); break;
                                 case 17: cursor(h, 540, 310); break;
                                 case 18:
                                     EXPECT_NE(app.scene().camera().rotation(), canceled.rotation());
                                     mouse(h, 1, GLFW_RELEASE, 0);
                                     app.requestExit();
                                     break;
                             }
                         },
                         {}, [&](auto& app) { ++cancellations; editor.controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                         [&](auto& app) { app.sceneViewport("Scene"); region = app.viewportRegion(); }});
            EXPECT_EQ(frame, 18);
            EXPECT_GE(beforeFocusLoss, 1);
            EXPECT_EQ(cancellations - beforeFocusLoss, 1);
        }
        cleanValidation();
    }

    TEST_F(EditorInteractionTest, CameraBookmarksSaveFlyInterruptAndDoNotDirtyScene)
    {
        const fs::path projectRoot = sandbox_ / "bookmark_proj";
        fs::create_directories(projectRoot / "assets");
        fs::create_directories(projectRoot / "scenes");
        {
            auto io = FileIO::createPlatformFileIO();
            const Scene::Scene initial;
            const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(projectRoot / "scenes/main.json"),
                              Scene::captureScene(initial, clearColor));
        }

        auto cfg = options(false, 800, 600);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(projectRoot / "assets");

        Editor::EditorApp session(cfg, userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        bool done = false;
        glm::vec3 targetCameraPos{};
        session.run({[&](auto& app) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.projectRoot = projectRoot;
                         initCfg.startupScene = Utils::Utf8::toUtf8String(projectRoot / "scenes/main.json");
                         editor.initialize(app, initCfg);
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 30)
                         {
                             ADD_FAILURE() << "相机书签交互测试超时";
                             app.requestExit();
                             return;
                         }
                         if (frame == 2)
                         {
                             // 保存机位 1（不置脏场景），并写入项目 .incubator/camera_bookmarks.json。
                             app.scene().setCamera(Scene::Camera({4.0f, 2.0f, 6.0f}));
                             targetCameraPos = app.scene().camera().position();
                             ASSERT_TRUE(editor.controller().saveCameraBookmarkSlot(app, 0, "Wide"));
                             EXPECT_FALSE(editor.controller().isDirty());
                             EXPECT_TRUE(fs::is_regular_file(projectRoot / ".incubator/camera_bookmarks.json"));

                             // 复位相机后发起飞行切换，推进半程应处于起点与终点之间。
                             editor.controller().resetCamera(app);
                             const glm::vec3 startPos = app.scene().camera().position();
                             ASSERT_TRUE(editor.controller().flyToCameraBookmarkSlot(app, 0));
                             EXPECT_TRUE(editor.controller().cameraBookmarks().isFlying());
                             ASSERT_TRUE(editor.controller().updateCameraFlight(app, 0.125));
                             EXPECT_TRUE(editor.controller().cameraBookmarks().isFlying());
                             EXPECT_NE(app.scene().camera().position(), startPos);
                             EXPECT_NE(app.scene().camera().position(), targetCameraPos);

                             // 推进完结后到达目标机位且未污染 Scene 脏标记。
                             ASSERT_TRUE(editor.controller().updateCameraFlight(app, 0.2));
                             EXPECT_FALSE(editor.controller().cameraBookmarks().isFlying());
                             EXPECT_NEAR(app.scene().camera().position().x, targetCameraPos.x, 1e-2f);
                             EXPECT_FALSE(editor.controller().isDirty());

                             // 从磁盘重载书签应仍存在。
                             editor.controller().syncCameraBookmarkScene(&app.fileIO(), true);
                             ASSERT_NE(editor.controller().cameraBookmarks().slot(0), nullptr);
                             EXPECT_EQ(editor.controller().cameraBookmarks().slot(0)->name, "Wide");
                             done = true;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); },
                     [&](auto& app) { editor.controller().requestClose(app); }});
        EXPECT_TRUE(done);
        cleanValidation();
    }

    TEST_F(EditorInteractionTest, OrientationGizmoClickFliesAndRightClickDistinguishesDragFromContextMenu)
    {
        const fs::path projectRoot = sandbox_ / "orientation_proj";
        fs::create_directories(projectRoot / "assets");
        fs::create_directories(projectRoot / "scenes");
        {
            auto io = FileIO::createPlatformFileIO();
            const Scene::Scene initial;
            const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(projectRoot / "scenes/main.json"),
                              Scene::captureScene(initial, clearColor));
        }

        auto cfg = options(false, 1280, 720);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(projectRoot / "assets");

        Editor::EditorApp session(cfg, userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        bool done = false;
        glm::vec2 posXCenter{};
        session.run({[&](auto& app) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.projectRoot = projectRoot;
                         initCfg.startupScene = Utils::Utf8::toUtf8String(projectRoot / "scenes/main.json");
                         editor.initialize(app, initCfg);
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 30)
                         {
                             ADD_FAILURE() << "方向轴罗盘与右键菜单测试超时";
                             app.requestExit();
                             return;
                         }
                         const auto region = app.viewportRegion();
                         const Render::FrameExtent extent = app.sceneExtent();
                         if (!extent.width || !extent.height || region.size.x <= 1.0)
                             return;

                         if (frame == 3)
                         {
                             // 1. 点击方向轴罗盘 +X 轴球：触发平滑相机转向且不误选物体。
                             const float scale = app.window().getContentScale();
                             const auto layout = editor.controller().orientationGizmoLayout(app.scene(), region, scale);
                             ASSERT_TRUE(layout.has_value());
                             for (const auto& node : layout->nodes)
                             {
                                 if (node.axis == Editor::OrientationAxis::PosX)
                                     posXCenter = node.screenPos;
                             }
                             App::UiInput down{};
                             down.position = {posXCenter.x - region.origin.x, posXCenter.y - region.origin.y};
                             down.select.down = true;
                             down.select.pressed = true;
                             editor.controller().input(app, extent, down);

                             App::UiInput up = down;
                             up.select.down = false;
                             up.select.pressed = false;
                             up.select.released = true;
                             editor.controller().input(app, extent, up);

                             EXPECT_TRUE(editor.controller().cameraBookmarks().isFlying());
                             EXPECT_FALSE(editor.controller().selected().valid());
                             ASSERT_TRUE(editor.controller().updateCameraFlight(app, 0.3));
                             EXPECT_FALSE(editor.controller().cameraBookmarks().isFlying());
                             const glm::vec3 camDir = app.scene().camera().rotation() * glm::vec3(0.0f, 0.0f, 1.0f);
                             EXPECT_GT(camDir.x, 0.99f);

                             // 2. 右键拖动超过阈值：旋转相机且不触发上下文菜单请求。
                             App::UiInput rDown{};
                             rDown.position = {region.size.x * 0.5, region.size.y * 0.5};
                             rDown.rotate.down = true;
                             rDown.rotate.pressed = true;
                             editor.controller().input(app, extent, rDown);

                             App::UiInput rMove = rDown;
                             rMove.rotate.pressed = false;
                             rMove.position = {region.size.x * 0.5 + 40.0, region.size.y * 0.5};
                             rMove.delta = {40.0, 0.0};
                             editor.controller().input(app, extent, rMove);

                             App::UiInput rUp = rMove;
                             rUp.rotate.down = false;
                             rUp.rotate.released = true;
                             rUp.delta = {0.0, 0.0};
                             editor.controller().input(app, extent, rUp);
                             EXPECT_FALSE(editor.controller().consumeViewportContextRequest().has_value());

                             // 3. 右键轻点（位移小于阈值）：触发上下文菜单请求。
                             App::UiInput clickDown{};
                             clickDown.position = {region.size.x * 0.5, region.size.y * 0.5};
                             clickDown.rotate.down = true;
                             clickDown.rotate.pressed = true;
                             editor.controller().input(app, extent, clickDown);

                             App::UiInput clickUp = clickDown;
                             clickUp.rotate.down = false;
                             clickUp.rotate.pressed = false;
                             clickUp.rotate.released = true;
                             editor.controller().input(app, extent, clickUp);
                             const auto ctx = editor.controller().consumeViewportContextRequest();
                             EXPECT_TRUE(ctx.has_value());
                             done = true;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); },
                     [&](auto& app) { editor.controller().requestClose(app); }});
        EXPECT_TRUE(done);
        cleanValidation();
    }

    TEST_F(EditorInteractionTest, LocalLightViewportPickDragUndoRedoAndCancel)
    {
        const fs::path projectRoot = sandbox_ / "light_gizmo_proj";
        fs::create_directories(projectRoot / "assets");
        fs::create_directories(projectRoot / "scenes");
        {
            auto io = FileIO::createPlatformFileIO();
            Scene::Scene initial;
            initial.setCamera(Scene::Camera({0.0f, 0.0f, 8.0f}));
            Render::Lighting lighting;
            Render::LocalLight point;
            point.type = Render::LocalLightType::Point;
            point.position = {-6.0f, 0.0f, 0.0f};
            Render::LocalLight spot;
            spot.type = Render::LocalLightType::Spot;
            spot.position = {6.0f, 0.0f, 0.0f};
            spot.direction = {0.0f, -1.0f, 0.0f};
            lighting.localLights = {point, spot};
            initial.setLighting(lighting);
            const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(projectRoot / "scenes/main.json"),
                              Scene::captureScene(initial, clearColor));
        }

        auto cfg = options(false, 1280, 720);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(projectRoot / "assets");

        Editor::EditorApp session(cfg, userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        bool done = false;
        session.run({[&](auto& app) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.projectRoot = projectRoot;
                         initCfg.startupScene = Utils::Utf8::toUtf8String(projectRoot / "scenes/main.json");
                         editor.initialize(app, initCfg);
                         editor.debugOptions().showLightGizmos = true;
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 30)
                         {
                             ADD_FAILURE() << "局部光源视口操控交互测试超时";
                             app.requestExit();
                             return;
                         }
                         const auto region = app.viewportRegion();
                         const Render::FrameExtent extent = app.sceneExtent();
                         if (!extent.width || !extent.height || region.size.x <= 1.0)
                             return;

                         if (frame == 3)
                         {
                             const float scale = app.window().getContentScale();
                             const auto vp = glm::dmat4(app.scene().camera().matrices(extent).projection) *
                                             glm::dmat4(app.scene().camera().matrices(extent).view);
                             const auto projectLocal = [&](const glm::vec3& world) -> glm::vec2 {
                                 const glm::dvec4 clip = vp * glm::dvec4(world, 1.0);
                                 return {static_cast<float>((clip.x / clip.w + 1.0) * 0.5 * region.size.x),
                                         static_cast<float>((clip.y / clip.w + 1.0) * 0.5 * region.size.y)};
                             };

                             // 1. 视口点击点光源图标选中。
                             const glm::vec3 startPointPos = app.scene().lighting().localLights[0].position;
                             const glm::vec2 pointLocal = projectLocal(startPointPos);
                             App::UiInput down{};
                             down.position = {pointLocal.x, pointLocal.y};
                             down.select.down = true;
                             down.select.pressed = true;
                             editor.controller().input(app, extent, down);

                             App::UiInput up = down;
                             up.select.down = false;
                             up.select.pressed = false;
                             up.select.released = true;
                             editor.controller().input(app, extent, up);
                             ASSERT_EQ(editor.controller().selectedLocalLight(), 0u);
                             EXPECT_FALSE(editor.controller().selected().valid());

                             // 2. 沿 X 轴拖拽点光源，松键后折叠为单步 Undo/Redo。
                             editor.controller().setGizmoMode(Editor::GizmoMode::Translate);
                             const auto pointGizmo = Editor::projectLocalLightGizmo(
                                 app.scene(), 0u, Editor::GizmoMode::Translate, extent, region, 90.0f * scale);
                             ASSERT_TRUE(pointGizmo.visible);
                             glm::vec2 xStart{};
                             glm::vec2 xTip{};
                             for (const auto& seg : pointGizmo.segments)
                             {
                                 if (seg.axis == Editor::GizmoAxis::X)
                                 {
                                     xStart = seg.segment.start;
                                     xTip = seg.segment.end;
                                     break;
                                 }
                             }
                             const glm::vec2 dragStart = (xStart + xTip) * 0.5f;
                             const glm::vec2 dragEnd = dragStart + glm::vec2(50.0f * scale, 0.0f);

                             App::UiInput gDown{};
                             gDown.position = {dragStart.x - region.origin.x, dragStart.y - region.origin.y};
                             gDown.select.down = true;
                             gDown.select.pressed = true;
                             editor.controller().input(app, extent, gDown);
                             ASSERT_TRUE(editor.controller().lightGizmoDragging());

                             App::UiInput gMove = gDown;
                             gMove.select.pressed = false;
                             gMove.position = {dragEnd.x - region.origin.x, dragEnd.y - region.origin.y};
                             editor.controller().input(app, extent, gMove);

                             App::UiInput gUp = gMove;
                             gUp.select.down = false;
                             gUp.select.released = true;
                             editor.controller().input(app, extent, gUp);
                             EXPECT_FALSE(editor.controller().lightGizmoDragging());

                             const glm::vec3 movedPos = app.scene().lighting().localLights[0].position;
                             EXPECT_GT(movedPos.x, startPointPos.x + 0.1f);
                             EXPECT_NEAR(movedPos.y, startPointPos.y, 1e-3f);
                             EXPECT_NEAR(movedPos.z, startPointPos.z, 1e-3f);

                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_NEAR(app.scene().lighting().localLights[0].position.x, startPointPos.x, 1e-4f);
                             ASSERT_TRUE(editor.controller().redo(app));
                             EXPECT_NEAR(app.scene().lighting().localLights[0].position.x, movedPos.x, 1e-4f);

                             // 3. 选中聚光灯并切换 Rotate，拖拽后方向归一化并支持单步 Undo/Redo。
                             const glm::vec3 startSpotDir = app.scene().lighting().localLights[1].direction;
                             const glm::vec2 spotLocal = projectLocal(app.scene().lighting().localLights[1].position);
                             App::UiInput sDown{};
                             sDown.position = {spotLocal.x, spotLocal.y};
                             sDown.select.down = true;
                             sDown.select.pressed = true;
                             editor.controller().input(app, extent, sDown);
                             App::UiInput sUp = sDown;
                             sUp.select.down = false;
                             sUp.select.pressed = false;
                             sUp.select.released = true;
                             editor.controller().input(app, extent, sUp);
                             ASSERT_EQ(editor.controller().selectedLocalLight(), 1u);

                             editor.controller().setGizmoMode(Editor::GizmoMode::Rotate);
                             const auto spotGizmo = Editor::projectLocalLightGizmo(
                                 app.scene(), 1u, Editor::GizmoMode::Rotate, extent, region, 90.0f * scale);
                             ASSERT_TRUE(spotGizmo.visible);
                             const glm::vec2 rStart =
                                 spotGizmo.screenOrigin + glm::vec2(25.0f * scale, -10.0f * scale);
                             const glm::vec2 rEnd = rStart + glm::vec2(45.0f * scale, 20.0f * scale);

                             App::UiInput rgDown{};
                             rgDown.position = {rStart.x - region.origin.x, rStart.y - region.origin.y};
                             rgDown.select.down = true;
                             rgDown.select.pressed = true;
                             editor.controller().input(app, extent, rgDown);
                             ASSERT_TRUE(editor.controller().lightGizmoDragging());

                             App::UiInput rgMove = rgDown;
                             rgMove.select.pressed = false;
                             rgMove.position = {rEnd.x - region.origin.x, rEnd.y - region.origin.y};
                             editor.controller().input(app, extent, rgMove);

                             App::UiInput rgUp = rgMove;
                             rgUp.select.down = false;
                             rgUp.select.released = true;
                             editor.controller().input(app, extent, rgUp);

                             const glm::vec3 movedDir = app.scene().lighting().localLights[1].direction;
                             EXPECT_NEAR(glm::length(movedDir), 1.0f, 1e-4f);
                             EXPECT_GT(glm::distance(movedDir, startSpotDir), 0.1f);

                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_NEAR(glm::distance(app.scene().lighting().localLights[1].direction, startSpotDir),
                                         0.0f, 1e-4f);
                             ASSERT_TRUE(editor.controller().redo(app));
                             EXPECT_NEAR(glm::distance(app.scene().lighting().localLights[1].direction, movedDir), 0.0f,
                                         1e-4f);

                             // 4. 拖拽期间失焦（cancelInteraction）自动回滚至起点。
                             EXPECT_FALSE(editor.controller().selectedLocalLight());
                             editor.controller().selectLocalLight(app, 1u);
                             const glm::vec3 beforeCancelDir = app.scene().lighting().localLights[1].direction;
                             editor.controller().input(app, extent, rgDown);
                             ASSERT_TRUE(editor.controller().lightGizmoDragging());
                             editor.controller().input(app, extent, rgMove);
                             EXPECT_GT(
                                 glm::distance(app.scene().lighting().localLights[1].direction, beforeCancelDir), 0.1f);
                             editor.controller().cancelInteraction(app);
                             EXPECT_FALSE(editor.controller().lightGizmoDragging());
                             EXPECT_NEAR(
                                 glm::distance(app.scene().lighting().localLights[1].direction, beforeCancelDir), 0.0f,
                                 1e-4f);

                             // 5. 拖拽期间按 Esc 自动回滚至起点且不产生脏历史。
                             const uint64_t revBeforeEsc = editor.controller().operations().currentRevision();
                             editor.controller().input(app, extent, rgDown);
                             ASSERT_TRUE(editor.controller().lightGizmoDragging());
                             editor.controller().input(app, extent, rgMove);
                             EXPECT_GT(
                                 glm::distance(app.scene().lighting().localLights[1].direction, beforeCancelDir), 0.1f);
                             Editor::ShortcutInput esc{};
                             esc.focused = true;
                             esc.escapePressed = true;
                             editor.controller().handleShortcuts(app, esc);
                             EXPECT_FALSE(editor.controller().lightGizmoDragging());
                             EXPECT_NEAR(
                                 glm::distance(app.scene().lighting().localLights[1].direction, beforeCancelDir), 0.0f,
                                 1e-4f);
                             EXPECT_EQ(editor.controller().operations().currentRevision(), revBeforeEsc);

                             done = true;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); },
                     [&](auto& app) { editor.controller().requestClose(app); }});
        EXPECT_TRUE(done);
        cleanValidation();
    }
}  // namespace
