#include "editor_test_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Resource;
    using namespace Incubator::Test;
    namespace fs = std::filesystem;
    namespace NativeIO = Incubator::FileIO;

    class EditorWorkspaceLayoutTest : public EditorAppTest
    {};

    TEST_F(EditorWorkspaceLayoutTest, InspectorTabSwitchCommitsEditsAcrossViewportToolbarAndUndo)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        Scene::EntityId selected;
        Scene::EntityId other;
        Scene::Transform originalTransform;
        Render::DisplaySettings originalDisplay;
        int step = 0;
        int frame = 0;
        auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
        auto hooks = hookWindowCallbacks(handle);
        session.run({[&](auto& app) {
                         editor.initialize(app, "assets/scenes/shadows.json");
                         selected = app.scene().entities().front().id;
                         other = app.scene().entities()[1].id;
                         editor.controller().select(app, selected);
                         originalTransform = app.scene().find(selected)->transform;
                         originalDisplay = app.scene().display();
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 40)
                         {
                             ADD_FAILURE() << "检查器切页超时 step=" << step;
                             app.requestExit();
                             return;
                         }
                         auto* inspector = ImGui::FindWindowByName("Properties");
                         if (!inspector || frame < 5)
                             return;
                         hooks.focus(handle, GLFW_TRUE);
                         auto& controller = editor.controller();
                         auto& operations = controller.operations();
                         if (step == 0 && inspectorTabVisible(*inspector, InspectorTab::Object))
                         {
                             EXPECT_EQ(ImGui::FindWindowByName("Material"), nullptr);
                             ASSERT_TRUE(controller.beginPanelTransaction(app, Editor::PanelTransactionKind::Entity));
                             auto edited = originalTransform;
                             for (float offset : {0.125f, 0.25f})
                             {
                                 edited.setPosition(originalTransform.position() + glm::vec3(offset, 0.0f, 0.0f));
                                 ASSERT_TRUE(operations.setTransform(app.scene(), app.clearColor(), edited));
                             }
                             EXPECT_FALSE(controller.canUndo());
                             EXPECT_FALSE(selectInspectorTab(*inspector, InspectorTab::Scene));
                             ++step;
                         }
                         else if (step == 1 && inspectorTabVisible(*inspector, InspectorTab::Scene))
                         {
                             EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::None);
                             EXPECT_TRUE(controller.isDirty());
                             ImGui::ActivateItemByID(ImGui::FindWindowByName("Scene")->GetID("###viewport-rotate"));
                             ASSERT_TRUE(controller.beginPanelTransaction(app, Editor::PanelTransactionKind::Display));
                             auto edited = originalDisplay;
                             for (float ev : {0.5f, 1.0f})
                             {
                                 edited.exposureEv = ev;
                                 ASSERT_TRUE(operations.setDisplay(app.scene(), app.clearColor(), edited));
                             }
                             EXPECT_FALSE(selectInspectorTab(*inspector, InspectorTab::Object));
                             ++step;
                         }
                         else if (step == 2 && inspectorTabVisible(*inspector, InspectorTab::Object))
                         {
                             EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::None);
                             EXPECT_EQ(controller.gizmoMode(), Editor::GizmoMode::Rotate);
                             EXPECT_FLOAT_EQ(app.scene().display().exposureEv, 1.0f);
                             ASSERT_TRUE(controller.undo(app));
                             EXPECT_EQ(app.scene().display(), originalDisplay);
                             EXPECT_NE(app.scene().find(selected)->transform.position(), originalTransform.position());
                             ASSERT_TRUE(controller.undo(app));
                             EXPECT_EQ(app.scene().find(selected)->transform.position(), originalTransform.position());
                             EXPECT_FALSE(controller.isDirty());
                             ASSERT_TRUE(controller.redo(app));
                             ASSERT_TRUE(controller.redo(app));
                             EXPECT_FLOAT_EQ(app.scene().display().exposureEv, 1.0f);
                             ASSERT_TRUE(controller.beginPanelTransaction(app, Editor::PanelTransactionKind::Entity));
                             ASSERT_TRUE(operations.setTransform(app.scene(), app.clearColor(), originalTransform));
                             operations.selectMany(std::array{selected, other}, selected);
                             ++step;
                         }
                         else if (step == 3)
                         {
                             EXPECT_TRUE(inspectorTabVisible(*inspector, InspectorTab::Object));
                             EXPECT_EQ(controller.selectedEntities().size(), 2u);
                             EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::None);
                             ASSERT_TRUE(controller.undo(app));
                             EXPECT_NE(app.scene().find(selected)->transform.position(), originalTransform.position());
                             ++step;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 4);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceLayoutTest, WorkspacePersistsDockingResetAndStartupCustomScene)
    {
        copyShowcaseModels();
        float savedRightWidth = 0.0f;
        for (int pass = 0; pass < 2; ++pass)
        {
            Editor::EditorApp session(options(false, pass ? 1280 : 1920, pass ? 720 : 1080), userConfigDir());
            auto editor = std::make_shared<Editor::EditorView>();
            int frame = 0;
            session.run({[editor](auto& app) { editor->initialize(app, "assets/scenes/mixed.json"); editor->controller().select(app.scene().entities()[0].id); },
                         [&](auto& app, const auto&) { if (++frame >= 8) app.requestExit(); },
                         [&, editor](auto& app) {
                             editor->ui(app);
                             if (frame == 2) ImGui::SetWindowFocus("Assets");
                             for (const char* name : {"Objects", "Assets", "Console", "Properties", "Scene"})
                             { const auto* p = ImGui::FindWindowByName(name); ASSERT_NE(p, nullptr); EXPECT_NE(p->DockId, 0u) << name; }
                             EXPECT_TRUE(ImGui::FindWindowByName("Files") == nullptr && ImGui::FindWindowByName("Status") == nullptr);
                             if (frame == 5 || (pass && frame > 5))
                             {
                                 const auto size = ImGui::GetMainViewport()->Size;
                                 const auto* left = ImGui::FindWindowByName("Objects")->DockNode;
                                 const auto* right = ImGui::FindWindowByName("Properties")->DockNode;
                                 const auto* scene = ImGui::FindWindowByName("Scene")->DockNode;
                                 const auto* bottom = ImGui::FindWindowByName("Assets")->DockNode;
                                 ASSERT_TRUE(left && right && scene && bottom);
                                 EXPECT_EQ(bottom, ImGui::FindWindowByName("Console")->DockNode);
                                 EXPECT_EQ(scene->ParentNode, bottom->ParentNode);
                                 EXPECT_LT(left->Pos.x, scene->Pos.x);
                                 EXPECT_GT(right->Pos.x, scene->Pos.x);
                                 EXPECT_GT(bottom->Pos.y, scene->Pos.y);
                                 const auto workSize = ImGui::GetMainViewport()->WorkSize;
                                 const auto split = Editor::defaultWorkspaceSplit(workSize.x, workSize.y);
                                 EXPECT_NEAR(left->Size.x, workSize.x * split.left, 4.0f);
                                 EXPECT_NEAR(right->Size.x, (workSize.x - left->Size.x) * split.right, 4.0f);
                                 EXPECT_NEAR(bottom->Size.y, workSize.y * split.bottom, 4.0f);
                                 const float minHeightRatio = pass ? 0.24f : 0.39f;
                                 EXPECT_TRUE(app.viewportRegion().size.y > size.y * minHeightRatio &&
                                             app.viewportRegion().size.x > size.x * 0.32f);
                             }
                             if (frame == 3)
                             {
                                 if (pass)
                                     EXPECT_NEAR(ImGui::FindWindowByName("Properties")->DockNode->Size.x,
                                                 savedRightWidth, 2.0f);
                                 const auto n = app.scene().entities().size();
                                 editor->restoreLayout();
                                 EXPECT_EQ(app.scene().entities().size(), n);
                             }
                             if (!pass && frame == 6)
                                 ImGui::FindWindowByName("Properties")->DockNode->SizeRef.x += 48.0f;
                             if (frame == 7)
                             {
                                 if (!pass)
                                     savedRightWidth = ImGui::FindWindowByName("Properties")->DockNode->Size.x;
                                 ASSERT_NE(ImGui::GetIO().IniFilename, nullptr);
                                 ImGui::SaveIniSettingsToDisk(ImGui::GetIO().IniFilename);
                             }
                             glfwWaitEventsTimeout(0.04);
                         },
                         {}, {}, [editor](auto& app) { editor->layout(app); }});
            EXPECT_TRUE(fs::exists(userConfigDir() / "layout.ini"));
            EXPECT_FALSE(fs::exists("incubator-editor-layout.ini"));
        }

        ResourceRegistry::instance().clear();
        auto io = NativeIO::createPlatformFileIO();
        Scene::SceneDescription content;
        content.entities = {{Model::ModelReference(GLTF), Scene::Transform({1, 2, 0}), false},
                            {std::nullopt, Scene::Transform({4, 5, 6}), true}};
        content.camera = Scene::Camera({0, 1, 9});
        content.lighting = {{0, -2, -3}, {0.2f, 0.6f, 0.8f}, 2, 0.3f};
        content.clearColor = {0.2f, 0.3f, 0.4f, 1};
        Scene::writeScene(*io, "custom-scene.json", content);
        std::ofstream("incubator.json") << R"({"window":{"title":"配置窗口","width":640,"height":480},"startupScene":"custom-scene.json"})";
        auto cfg = App::readStartupConfig(*io);
        cfg.options.window.visible = false;
        cfg.options.validation = Render::RendererValidationMode::Required;
        Editor::EditorApp session(cfg.options, std::move(io), userConfigDir());
        session.run({[&](auto& app) {
                         Editor::EditorView editor;
                         editor.initialize(app, cfg.startupScene);
                         EXPECT_TRUE(editor.controller().scenePath() == "custom-scene.json" && app.scene().entities().size() == 2u &&
                                     !app.scene().entities()[0].visible && app.scene().entities()[1].model == nullptr &&
                                     app.scene().camera().position() == content.camera.position() &&
                                     app.scene().lighting() == content.lighting && app.clearColor() == content.clearColor);
                         EXPECT_FALSE(ResourceRegistry::instance().lookup(ResourceType::MODEL, DEMO_GLTF).valid() ||
                                      ResourceRegistry::instance().lookup(ResourceType::MODEL, DEMO_OBJ).valid());
                         editor.controller().select(app.scene().entities()[0].id);
                         EXPECT_FALSE(editor.controller().load(app, "missing-scene.json"));
                         EXPECT_TRUE(editor.controller().scenePath() == "custom-scene.json" && editor.controller().selected().valid());
                         ASSERT_TRUE(editor.controller().save(app, "另存场景.json"));
                         EXPECT_EQ(editor.controller().scenePath(), "另存场景.json");
                         EXPECT_FALSE(editor.controller().save(app, "missing-directory/scene.json"));
                         EXPECT_EQ(editor.controller().scenePath(), "另存场景.json");
                         ASSERT_TRUE(editor.controller().load(app, "custom-scene.json"));
                         EXPECT_TRUE(editor.controller().scenePath() == "custom-scene.json" && !editor.controller().selected().valid());
                         app.requestExit();
                     },
                     {}, {}});
        cleanValidation();
    }

    TEST_F(EditorWorkspaceLayoutTest, DetachingPanelsSizesFloatingWindowsOnceAndKeepsGroupedTabs)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1920, 1080), userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        session.run({[&](auto& app) { editor.initialize(app, "assets/scenes/mixed.json"); },
                     [&](auto& app, const auto&) { if (++frame == 14) app.requestExit(); },
                     [&](auto& app) {
                         editor.ui(app);
                         auto* objects = ImGui::FindWindowByName("Objects");
                         auto* assets = ImGui::FindWindowByName("Assets");
                         auto* console = ImGui::FindWindowByName("Console");
                         if (frame == 5)
                         {
                             ASSERT_TRUE(objects && objects->DockNode && assets && assets->DockNode && console);
                             ASSERT_EQ(assets->DockNode, console->DockNode);
                             ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(), objects);
                             ImGui::DockContextQueueUndockNode(ImGui::GetCurrentContext(), assets->DockNode);
                         }
                         if (frame == 8)
                         {
                             EXPECT_EQ(objects->DockId, 0u);
                             EXPECT_NEAR(objects->SizeFull.x / objects->SizeFull.y, 19.0f / 20.0f, 0.02f);
                             ASSERT_TRUE(assets->DockNode && assets->DockNode->HostWindow);
                             EXPECT_EQ(assets->DockNode, console->DockNode);
                             EXPECT_TRUE(assets->DockNode->IsFloatingNode());
                             EXPECT_NEAR(assets->DockNode->Size.x / assets->DockNode->Size.y, 32.0f / 23.0f, 0.03f);
                             ImGui::SetWindowSize(objects, {410.0f, 330.0f});
                         }
                         if (frame == 11)
                         {
                             EXPECT_FLOAT_EQ(objects->SizeFull.x, 410.0f);
                             EXPECT_FLOAT_EQ(objects->SizeFull.y, 330.0f);
                             editor.restoreLayout();
                         }
                         if (frame == 13)
                         {
                             EXPECT_NE(objects->DockId, 0u);
                             EXPECT_NE(assets->DockId, 0u);
                             EXPECT_EQ(assets->DockId, console->DockId);
                         }
                     }, {}, {}, [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(frame, 14);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceLayoutTest, NarrowDockedViewportFitsToolbarAndKeepsDisplayActionsReachable)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        constexpr std::array actions{"Rotate (E)", "World (X)###gizmo-space", "Snap off###toolbar-snap",
                                     "Grid", "Selection bounds", "Shadow bounds", "Wireframe"};
        size_t action = 0;
        int frame = 0;
        bool narrowed = false;
        bool activated = false;
        bool verified = false;
        session.run({[&](auto& app) { editor.initialize(app, "assets/scenes/mixed.json"); },
                     [&](auto& app, const auto&) {
                         if (++frame > 55)
                         {
                             ADD_FAILURE() << "窄视口工具条测试超时，当前菜单项 " << action;
                             app.requestExit();
                             return;
                         }
                         auto* scene = ImGui::FindWindowByName("Scene");
                         if (frame < 5 || !scene || !scene->DockNode || !app.sceneOutput().valid())
                             return;

                         const auto& region = app.viewportRegion();
                         EXPECT_GT(region.size.x, 0.0);
                         EXPECT_GT(region.size.y, 0.0);
                         EXPECT_GT(region.origin.y, scene->WorkRect.Min.y + ImGui::GetFrameHeight() * 0.5f);
                         EXPECT_LE(region.origin.x + region.size.x, scene->InnerRect.Max.x + 0.5f);
                         EXPECT_EQ(app.sceneOutput().extent(), app.sceneExtent());
                         if (!narrowed)
                         {
                             auto* properties = ImGui::FindWindowByName("Properties")->DockNode;
                             ASSERT_NE(properties, nullptr);
                             EXPECT_GT(scene->Size.x, 430.0f);
                             // 将右栏的参照宽度增至拖动分隔条后的位置，观察停靠树重新分配中央剩余宽度。
                             properties->SizeRef.x += scene->Size.x - 220.0f;
                             narrowed = true;
                             return;
                         }
                         if (scene->Size.x > 240.0f)
                             return;
                         if (activated)
                         {
                             activated = false;
                             ++action;
                         }
                         if (action == actions.size())
                         {
                             EXPECT_FLOAT_EQ(scene->ScrollMax.x, 0.0f);
                             EXPECT_FLOAT_EQ(scene->ScrollMax.y, 0.0f);
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Rotate);
                             EXPECT_EQ(editor.controller().gizmoSpace(), Editor::GizmoSpace::Local);
                             EXPECT_TRUE(editor.controller().snapSettings().enabled);
                             EXPECT_FALSE(editor.debugOptions().showGrid);
                             EXPECT_TRUE(editor.debugOptions().showSelectionBounds);
                             EXPECT_TRUE(editor.debugOptions().showShadowBounds);
                             EXPECT_EQ(app.wireframeEnabled(), app.renderer().wireframeSupported());
                             verified = true;
                             app.requestExit();
                             return;
                         }
                         auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                         if (popups.empty())
                         {
                             ImGui::ActivateItemByID(scene->GetID("###viewport-display"));
                         }
                         else if (auto* popup = popups.back().Window; popup && !popup->Hidden)
                         {
                             EXPECT_EQ(popups.back().PopupId, scene->GetID("Viewport display"));
                             ImGui::ActivateItemByID(ImHashStr("", 0, popup->GetID(actions[action])));
                             activated = true;
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {},
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_TRUE(verified);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceLayoutTest, LocateSourceReopensAssetsAndScrollsOnlyOnce)
    {
        copyShowcaseModels();
        for (int i = 10; i < 42; ++i)
            std::ofstream(fs::path("assets/models/avocado/gltf") / (std::to_string(i) + "-fixture.txt"));
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        std::string sourcePath;
        int step = 0;
        int frame = 0;
        session.run({[&](auto& app) {
                         editor.initialize(app, "assets/scenes/mixed.json");
                         const auto& target = app.scene().entities().front();
                         sourcePath = target.model->source().path();
                         editor.controller().select(app, target.id);
                         EXPECT_TRUE(editor.controller().browseDirectory("models/utah_teapot"));
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 55)
                         {
                             ADD_FAILURE() << "定位源资产测试超时 step=" << step;
                             app.requestExit();
                             return;
                         }
                         auto* assets = ImGui::FindWindowByName("Assets");
                         auto* props = ImGui::FindWindowByName("Properties");
                         if (frame < 5 || !assets || !props)
                             return;
                         const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                         if (step == 0)
                         {
                             auto* bar = ImGui::FindWindowByName("##MainMenuBar");
                             ImGui::ActivateItemByID(ImHashStr("", 0, ImHashStr("View", 0, bar->GetID("##MenuBar"))));
                             ++step;
                         }
                         else if (step == 1)
                         {
                             auto* popup = popups.empty() ? nullptr : popups.back().Window;
                             if (!popup || popup->Hidden)
                                 return;
                             ImGui::ActivateItemByID(ImHashStr("", 0, popup->GetID("Assets")));
                             ++step;
                         }
                         else if (step == 2)
                         {
                             EXPECT_FALSE(assets->Active);
                             ImGui::ActivateItemByID(inspectorItemId(*props, InspectorTab::Object, "###model-locate"));
                             ++step;
                         }
                         else
                         {
                             auto* table = ImGui::TableFindByID(assets->GetID("##assets"));
                             if (!assets->Active || assets->Hidden || !table || !table->InnerWindow)
                                 return;
                             EXPECT_EQ(editor.controller().focusedAssetPath(), sourcePath);
                             EXPECT_EQ(editor.controller().assetDirectory(), "models/avocado/gltf");
                             if (step == 3)
                             {
                                 if (table->InnerWindow->Scroll.y <= 0.0f)
                                     return;
                                 EXPECT_EQ(assets->DockNode->VisibleWindow, assets);
                                 ImGui::SetScrollY(table->InnerWindow, 0.0f);
                                 ++step;
                             }
                             else
                             {
                                 EXPECT_FLOAT_EQ(table->InnerWindow->Scroll.y, 0.0f);
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 ++step;
                                 app.requestExit();
                             }
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {}, [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 5);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceLayoutTest, ViewMenuClosesAndRestoresDockedBottomPanels)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        constexpr std::array actions{"Assets", "Console", "Assets", "Restore default layout"};
        size_t action = 0;
        int frame = 0;
        bool dispatched = false;
        session.run({[&](auto& app) { editor.initialize(app, "assets/scenes/mixed.json"); },
                     [&](auto& app, const auto&) {
                         if (++frame > 50)
                         {
                             ADD_FAILURE() << "底栏开关测试超时，当前菜单项 " << action;
                             app.requestExit();
                             return;
                         }
                         auto* bar = ImGui::FindWindowByName("##MainMenuBar");
                         auto* assets = ImGui::FindWindowByName("Assets");
                         auto* console = ImGui::FindWindowByName("Console");
                         if (frame < 5 || !bar || !assets || !console)
                             return;
                         if (dispatched)
                         {
                             dispatched = false;
                             ++action;
                             EXPECT_EQ(assets->Active, action >= 3);
                             EXPECT_EQ(console->Active, action == 1 || action == 4);
                         }
                         if (action == actions.size())
                         {
                             EXPECT_NE(assets->DockId, 0u);
                             EXPECT_EQ(assets->DockId, console->DockId);
                             app.requestExit();
                             return;
                         }
                         auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                         if (popups.empty())
                             ImGui::ActivateItemByID(ImHashStr("", 0, ImHashStr("View", 0, bar->GetID("##MenuBar"))));
                         else if (auto* popup = popups.back().Window; popup && !popup->Hidden)
                         {
                             ImGui::ActivateItemByID(ImHashStr("", 0, popup->GetID(actions[action])));
                             dispatched = true;
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {}, [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(action, actions.size());
        cleanValidation();
    }

    TEST_F(EditorWorkspaceLayoutTest, InitializeUpdateUiCallbacksMinimizedAndExitLifecycle)
    {
        for (int phase = 0; phase < 3; ++phase)
        {
            auto state = std::make_shared<Lifetime>();
            Editor::EditorApp session(options(), std::make_unique<TrackedFileIO>(state), userConfigDir());
            auto hold = std::make_shared<CallbackHold>(state);
            int updates = 0, uis = 0;
            Editor::Callbacks cb{[&, hold](auto& app) {
                                     auto m = Model::prepareModel(app.renderer(), GLTF);
                                     track(app, m, state);
                                     app.scene().createEntity(m);
                                     hold->cpu = ResourceManager::instance().hold<TextureResource>(ResourceType::TEXTURE, PNG);
                                     if (phase == 0) throw std::runtime_error("init fail");
                                 },
                                 [&, hold](auto&, const auto&) { ++updates; if (phase == 1) throw std::runtime_error("update fail"); },
                                 [&, hold](auto&) { ++uis; throw std::runtime_error("ui fail"); }};
            hold.reset();
            EXPECT_THROW(session.run(std::move(cb)), std::runtime_error);
            EXPECT_TRUE(!session.isOpen() && updates == (phase == 0 ? 0 : 1) && uis == (phase == 2 ? 1 : 0));
            closed(state);
            unloaded(ResourceType::MODEL, GLTF);
            unloaded(ResourceType::TEXTURE, PNG);
        }

        for (const int mode : {1, 2, 3})
        {
            auto state = std::make_shared<Lifetime>();
            int updates = 0, uis = 0;
            {
                Editor::EditorApp session(options(), std::make_unique<TrackedFileIO>(state), userConfigDir());
                auto m = Model::prepareModel(session.renderer(), GLTF);
                track(session, m, state);
                session.scene().createEntity(m);
                m.reset();
                if (mode < 3)
                    session.run({{},
                                 [&](auto& app, const auto&) { if (++updates == 3 && mode == 1) app.window().setShouldClose(true); },
                                 [&](auto& app) { ++uis; if (mode == 2) app.requestExit(); }});
                else session.requestExit();
            }
            EXPECT_TRUE(updates == (mode == 1 ? 3 : mode == 2 ? 1 : 0) && uis == (mode == 1 ? 2 : mode == 2 ? 1 : 0));
            closed(state);
        }

        // 独家边界 #5：窗口最小化 (0x0) 期间持续推进 update(dt) 与逻辑，跳过 ui/layout，恢复新尺寸后重建交换链。
        {
            auto state = std::make_shared<Lifetime>();
            Editor::EditorApp session(options(true), std::make_unique<TrackedFileIO>(state), userConfigDir());
            std::vector<Editor::FrameTime> times;
            std::vector<int> uiUpdates;
            int updates = 0, cancellations = 0;
            session.run({[&](auto& app) {
                             const auto m = Model::prepareModel(app.renderer(), GLTF);
                             track(app, m, state);
                             app.scene().setCamera(Scene::Camera({0, 0, 1}, {1, 0, 0, 0}, {glm::radians(90.0f), 0.1f, 10}));
                             app.scene().createEntity(m, Scene::Transform({0, 0, 0}, {1, 0, 0, 0}, glm::vec3(0.5f)));
                         },
                         [&](auto& app, const Editor::FrameTime& time) {
                             const int frame = updates++;
                             if (frame >= 30)
                             {
                                 ADD_FAILURE() << "Minimized lifecycle timeout";
                                 app.requestExit();
                                 return;
                             }
                             times.push_back(time);
                             EXPECT_GE(time.delta, Clock::Duration::zero());
                             if (times.size() > 1) EXPECT_EQ(time.delta, time.now - times[times.size() - 2].now);
                             app.scene().createEntity();
                             auto* handle = static_cast<GLFWwindow*>(app.window().getNativeHandle());
                             if (frame == 1)
                             {
                                 glfwIconifyWindow(handle);
                                 for (int i = 0; i < 100 && !app.window().isIconified(); ++i, glfwWaitEventsTimeout(0.005)) app.window().pollEvents();
                                 ASSERT_TRUE(app.window().isIconified());
                             }
                             else if (frame == 5)
                             {
                                 EXPECT_TRUE(uiUpdates == (std::vector<int>{0}) && app.scene().entities().size() == 7u);
                                 glfwRestoreWindow(handle);
                                 for (int i = 0; i < 100 && app.window().isIconified(); ++i, glfwWaitEventsTimeout(0.005)) app.window().pollEvents();
                                 ASSERT_FALSE(app.window().isIconified());
                                 glfwSetWindowSize(handle, 800, 400);
                             }
                             else if (frame == 10)
                             {
                                 int w = 0, h = 0;
                                 app.window().getFramebufferSize(w, h);
                                 EXPECT_TRUE(w == 800 && h == 400);
                                 const auto restored = Scene::extractSceneFrame(app.scene(), {uint32_t(w), uint32_t(h)});
                                 ASSERT_TRUE(restored && !restored->draws.empty());
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) { uiUpdates.push_back(updates - 1); EXPECT_FALSE(app.window().isIconified()); glfwWaitEventsTimeout(0.04); },
                         [&](auto&) { ++cancellations; }});
            EXPECT_TRUE(updates == 11 && cancellations >= 4 && uiUpdates == (std::vector<int>{0, 5, 6, 7, 8, 9}));
            closed(state);
        }
        cleanValidation();
    }

    TEST_F(EditorWorkspaceLayoutTest, ToolbarBreadcrumbsTransformResetAndSceneFileBrowserUnderValidation)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            Scene::EntityId firstId, secondId;
            int step = 0, totalFrames = 0;
            bool done = false;

            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/mixed.json");
                     EXPECT_TRUE(app.shadowSettings().enabled);
                     ASSERT_GE(app.scene().entities().size(), 2u);
                     firstId = app.scene().entities()[0].id;
                     secondId = app.scene().entities()[1].id;
                     editor.controller().select(app, firstId);
                     editor.controller().operations().setTransform(
                         app.scene(), app.clearColor(),
                         Scene::Transform({2.0f, 3.0f, 4.0f},
                                          glm::angleAxis(0.6f, glm::vec3(0.0f, 1.0f, 0.0f)),
                                          {2.0f, 2.0f, 2.0f}));
                 },
                 [&](auto& app, const auto&) {
                     if (++totalFrames > 160)
                     {
                         ADD_FAILURE() << "Task04 UI test timeout step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* toolbarWin = ImGui::FindWindowByName("##toolbar");
                     auto* viewportWin = ImGui::FindWindowByName("Scene");
                     auto* propsWin = ImGui::FindWindowByName("Properties");
                     auto* objectsWin = ImGui::FindWindowByName("Objects");
                     auto* assetsWin = ImGui::FindWindowByName("Assets");
                     if (!toolbarWin || !viewportWin || !propsWin || !objectsWin || !assetsWin)
                         return;

                     switch (step)
                     {
                         case 0:
                             // 点击视口工具条的旋转按钮。
                             ImGui::ActivateItemByID(viewportWin->GetID("###viewport-rotate"));
                             ++step;
                             break;
                         case 1:
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Rotate);
                             ImGui::ActivateItemByID(viewportWin->GetID("###viewport-scale"));
                             ++step;
                             break;
                         case 2:
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Scale);
                             // 验证 Properties 的整行重置按钮。
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Object, "###position-reset"));
                             ++step;
                             break;
                         case 3:
                             EXPECT_EQ(app.scene().find(firstId)->transform.position(), glm::vec3(0.0f));
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Object, "###rotation-reset"));
                             ++step;
                             break;
                         case 4:
                             EXPECT_NEAR(std::abs(app.scene().find(firstId)->transform.rotation().w), 1.0f, 1e-4f);
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Object, "###scale-reset"));
                             ++step;
                             break;
                         case 5:
                             EXPECT_EQ(app.scene().find(firstId)->transform.scale(), glm::vec3(1.0f));
                             // 验证 Objects 列表行内可见性按钮不抢占当前选中实体。
                             if (!objectsWin->DC.ChildWindows.empty())
                             {
                                 auto* listChild = objectsWin->DC.ChildWindows[0];
                                 const ImGuiID secondVisId = ImHashStr(
                                     "###vis", 0, listChild->GetID(std::to_string(secondId.value()).c_str()));
                                 ImGui::ActivateItemByID(secondVisId);
                                 ++step;
                             }
                             break;
                         case 6:
                             EXPECT_EQ(editor.controller().selected(), firstId);
                             EXPECT_FALSE(app.scene().find(secondId)->visible);
                             // 验证 Assets 进入子目录后切换标签页焦点并通过面包屑导航跳回根 "/"。
                             editor.controller().browseDirectory("models/avocado/glTF");
                             ImGui::SetWindowFocus("Assets");
                             ++step;
                             break;
                         case 7:
                             EXPECT_EQ(editor.controller().assetDirectory(), "models/avocado/glTF");
                             {
                                 const ImGuiID rootCrumb =
                                     ImHashStr("###asset-root", 0, assetsWin->GetID("breadcrumb"));
                                 ImGui::ActivateItemByID(rootCrumb);
                             }
                             ++step;
                             break;
                         case 8:
                             EXPECT_TRUE(editor.controller().assetDirectory().empty());
                             // 验证工具栏固定 ID 保存按钮与 Open... 弹窗场景文件列表。
                             ImGui::ActivateItemByID(toolbarWin->GetID("###toolbar-save"));
                             ++step;
                             break;
                         case 9:
                             EXPECT_FALSE(editor.controller().isDirty());
                             ImGui::ActivateItemByID(toolbarWin->GetID("###toolbar-open"));
                             ++step;
                             break;
                         case 10:
                             if (auto* openWin = ImGui::FindWindowByName("Open scene");
                                 openWin && !openWin->DC.ChildWindows.empty())
                             {
                                 auto* filesChild = openWin->DC.ChildWindows[0];
                                 const auto& files = editor.controller().sceneFiles();
                                 EXPECT_FALSE(files.empty());
                                 if (!files.empty())
                                 {
                                     ImGui::ActivateItemByID(filesChild->GetID(files.front().c_str()));
                                     ++step;
                                 }
                             }
                             break;
                         case 11:
                             EXPECT_EQ(std::string(editor.controller().pathBufferData().data()),
                                       editor.controller().sceneFiles().front());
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

    TEST_F(EditorWorkspaceLayoutTest, FocusViewportModeTogglesAndRestoresPanelsWithoutBreakingLayout)
    {
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        bool done = false;
        session.run({[&](auto& app) { editor.initialize(app, ""); },
                     [&](auto& app, const auto&) {
                         if (++frame > 30)
                         {
                             ADD_FAILURE() << "专注视口模式测试超时";
                             app.requestExit();
                             return;
                         }
                         if (frame == 4)
                         {
                             EXPECT_FALSE(editor.focusViewportActive());
                             editor.toggleFocusViewport();
                             EXPECT_TRUE(editor.focusViewportActive());
                         }
                         else if (frame == 7)
                         {
                             EXPECT_TRUE(editor.focusViewportActive());
                             EXPECT_GT(app.sceneExtent().width, 1000u);
                             editor.toggleFocusViewport();
                             EXPECT_FALSE(editor.focusViewportActive());
                         }
                         else if (frame == 10)
                         {
                             EXPECT_LT(app.sceneExtent().width, 1000u);
                             done = true;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {},
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_TRUE(done);
        cleanValidation();
    }
}  // namespace
