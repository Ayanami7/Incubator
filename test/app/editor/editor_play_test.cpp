#include "editor_test_fixture.h"

#include "app/editor/assets/editor_asset_drag.h"
#include "runtime/scene/scene_file.h"
#include "support/script_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Test;

    class EditorPlayTest : public EditorAppTest
    {};

    TEST_F(EditorPlayTest, CameraFileAndRepeatedPlayPreserveDirtyDocumentAndRedo)
    {
        Editor::EditorApp app(options(false, 1280, 720), userConfigDir());
        Editor::EditorView view;
        auto& controller = view.controller();
        auto& edits = controller.operations();
        constexpr auto path = "assets/cameras.json";
        Scene::EntityId camera;
        std::weak_ptr<const Model::PreparedModel> loadedModel;
        Scene::Scene* original = nullptr;
        uint64_t revision = 0;
        int frame = 0;
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        const auto hooks = hookWindowCallbacks(window);
        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            view.initialize(session, "");
            const auto id = edits.createCamera(session.scene(), session.clearColor());
            const Scene::CameraComponent lens{{0.9f, 0.2f, 120}, true};
            ASSERT_TRUE(edits.setEntityCamera(session.scene(), session.clearColor(), id, lens));
            ASSERT_TRUE(controller.addModel(session, GLTF));
            ASSERT_TRUE(controller.save(session, path));
            ASSERT_TRUE(controller.load(session, path));
            ASSERT_TRUE(controller.browseDirectory("models/minimal_gltf"));
            original = &session.scene();
            loadedModel = original->entityAt(1).model;
            ASSERT_FALSE(loadedModel.expired());
            camera = original->entityAt(0).id;
            EXPECT_EQ(original->lookup(camera)->camera, lens);
            controller.select(camera);
            ASSERT_TRUE(controller.renameEntity(session, camera, "Unsaved"));
            ASSERT_TRUE(controller.setVisible(session, camera, false));
            ASSERT_TRUE(controller.undo(session));
            revision = edits.currentRevision();
            original->setCamera(Scene::Camera({4, 5, 6}));
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            hooks.focus(window, frame == 7 ? GLFW_FALSE : GLFW_TRUE);
            auto* game = view.beginFrame(session);
            const bool playing = (frame >= 4 && frame <= 10) || (frame >= 13 && frame <= 14);
            EXPECT_EQ(game != nullptr, playing) << frame;
            if (game)
            {
                EXPECT_NE(&game->scene(), original);
                if (frame == 4 || frame == 13)
                {
                    EXPECT_EQ(game->scene().entityAt(0).name, "Unsaved");
                    EXPECT_EQ(game->scene().camera().position(), glm::vec3(0));
                    game->scene().clear();
                }
                if (frame == 6 || frame == 8 || frame == 9)
                    EXPECT_TRUE(game->paused());
                if (frame == 5 || frame == 10)
                    EXPECT_FALSE(game->paused());
            }
            return game;
        };
        callbacks.update = [&](auto& session, const auto&) {
            if (frame == 4 || frame == 5)
            {
                const bool down = frame == 4;
                for (auto key : {ImGuiKey_S, ImGuiKey_Z, ImGuiKey_O, ImGuiKey_Delete, ImGuiKey_1})
                    ImGui::GetIO().AddKeyEvent(key, down);
                ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, down);
            }
            if (frame == 13)
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
            if (frame == 14)
            {
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
                PostMessageW(glfwGetWin32Window(window), WM_CLOSE, 0, 0);
            }
            if (frame == 18)
            {
                session.requestExit();
                EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
                EXPECT_FALSE(session.window().shouldClose());
                EXPECT_EQ(&session.scene(), original);
                EXPECT_EQ(edits.currentRevision(), revision);
                EXPECT_TRUE(controller.isDirty());
                EXPECT_EQ(controller.cameraBookmarks().slot(0), nullptr);
                EXPECT_EQ(controller.selected(), camera);
                EXPECT_EQ(edits.currentFile(), path);
                EXPECT_EQ(session.scene().entityCount(), 2u);
                EXPECT_EQ(session.scene().entityAt(1).model, loadedModel.lock());
                EXPECT_EQ(session.scene().camera().position(), glm::vec3(4, 5, 6));
                EXPECT_EQ(Scene::readScene(session.fileIO(), path).entities.at(0).name, "Camera");
                ASSERT_TRUE(controller.redo(session));
                EXPECT_FALSE(session.scene().lookup(camera)->visible);
                ASSERT_TRUE(controller.undo(session));
                EXPECT_TRUE(session.scene().lookup(camera)->visible);
            }
        };
        callbacks.layout = [&](auto& session) {
            if (frame == 3 || frame == 12)
                activateWindowButton("##toolbar", "Play");
            if (frame == 5)
                activateWindowButton("##play", "Pause");
            if (frame == 6 || frame == 9)
                activateWindowButton("##play", "Resume");
            if (frame == 10)
                activateWindowButton("##play", "Stop");
            if (frame == 8)
            {
                view.openProjectsDialog();
                ASSERT_TRUE(ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern));
                ImGui::SetDragDropPayload(Editor::MODEL_ASSET_PAYLOAD, GLTF, std::strlen(GLTF));
                ImGui::EndDragDropSource();
            }
            view.layout(session);
            if (frame == 8)
                EXPECT_EQ(ImGui::GetCurrentContext()->DragDropAcceptIdCurr, 0u);
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) { view.input(session, extent, input); };
        callbacks.ui = [&](auto& session) {
            if (frame == 6)
            {
                auto* panel = ImGui::FindWindowByName("Assets");
                ASSERT_NE(panel, nullptr);
                ImGui::ActivateItemByID(assetRowAction(*panel, GLTF, "Reload"));
            }
            if (frame == 16)
                activateWindowButton("Unsaved changes", "Cancel");
            view.ui(session);
            if (frame == 11)
                EXPECT_FALSE(ImGui::IsPopupOpen("Projects"));
            if (frame == 15)
                EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::Exit);
            if (frame >= 4 && frame <= 14)
            {
                EXPECT_EQ(edits.currentRevision(), revision);
                EXPECT_TRUE(controller.canRedo());
                EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
                EXPECT_EQ(controller.fileAction(), Editor::FileAction::None);
            }
        };
        callbacks.closeRequested = [&](auto& session) { view.requestClose(session); };
        callbacks.cancelInteraction = [&](auto& session) { view.cancelInteraction(session); };
        app.run(std::move(callbacks));
        EXPECT_EQ(frame, 18);
        cleanValidation();
    }

    TEST_F(EditorPlayTest, OutlinerCameraAndInspectorAreUndoableAndOpenDialogBlocksPlay)
    {
        Editor::EditorApp app(options(false, 1280, 900), userConfigDir());
        Editor::EditorView view;
        auto& controller = view.controller();
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        const auto hooks = hookWindowCallbacks(window);
        int frame = 0;
        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) { view.initialize(session, ""); };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            hooks.focus(window, GLFW_TRUE);
            auto* game = view.beginFrame(session);
            EXPECT_EQ(game, nullptr);
            return game;
        };
        callbacks.update = [&](auto& session, const auto&) {
            if (frame == 10)
                session.requestExit();
        };
        callbacks.layout = [&](auto& session) {
            if (frame == 8)
            {
                controller.beginOpen();
                activateWindowButton("##toolbar", "Play");
            }
            view.layout(session);
        };
        callbacks.ui = [&](auto& session) {
            if (frame == 3)
                activateWindowButton("Objects", "###outliner-add");
            if (frame == 4)
            {
                auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                ASSERT_FALSE(popups.empty());
                ASSERT_NE(popups.back().Window, nullptr);
                activateWindowButton(popups.back().Window->Name, "Camera");
            }
            if (frame == 6 || frame == 7)
            {
                auto* panel = ImGui::FindWindowByName("Properties");
                ASSERT_NE(panel, nullptr);
                auto& ctx = *ImGui::GetCurrentContext();
                const auto* label = frame == 6 ? "Primary camera" : "Remove Camera##remove-camera-component";
                ctx.NavActivateId = ctx.NavActivateDownId = inspectorItemId(*panel, InspectorTab::Object, label);
            }
            view.ui(session);
            if (frame == 5)
            {
                EXPECT_EQ(session.scene().entityCount(), 1u);
                EXPECT_TRUE(session.scene().primaryCamera());
            }
            if (frame == 6)
                EXPECT_FALSE(session.scene().primaryCamera());
            if (frame == 7)
            {
                ASSERT_EQ(session.scene().entityCount(), 1u);
                EXPECT_FALSE(session.scene().entityAt(0).camera);
                EXPECT_TRUE(controller.undo(session));
                EXPECT_TRUE(session.scene().entityAt(0).camera);
                EXPECT_TRUE(controller.undo(session));
                EXPECT_TRUE(session.scene().primaryCamera());
            }
            if (frame == 9)
                EXPECT_EQ(controller.fileAction(), Editor::FileAction::Open);
        };
        app.run(std::move(callbacks));
        EXPECT_EQ(frame, 10);
        cleanValidation();
    }

    TEST_F(EditorPlayTest, BuiltInStudioUsesObserverAndReleasesPlayOnException)
    {
        const auto root = appDir_ / "assets/templates/studio";
        auto config = options(false, 1280, 720);
        config.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
        config.projectAssetRoot = Utils::Utf8::toUtf8String(root / "assets");
        Editor::EditorApp app(config, userConfigDir());
        auto callbacks = Editor::makeCallbacks(Utils::Utf8::toUtf8String(root / "scenes/studio.json"));
        const auto hooks = hookWindowCallbacks(static_cast<GLFWwindow*>(app.window().getNativeHandle()));
        int frame = 0;
        std::weak_ptr<const Model::PreparedModel> model;
        struct EndPlay {};
        callbacks.beginFrame = [&, begin = std::move(callbacks.beginFrame)](auto& session) {
            ++frame;
            hooks.focus(static_cast<GLFWwindow*>(session.window().getNativeHandle()), GLFW_TRUE);
            auto* game = begin(session);
            if (frame >= 4)
            {
                EXPECT_NE(game, nullptr);
                if (game)
                {
                    EXPECT_FALSE(game->scene().primaryCamera());
                    EXPECT_EQ(game->scene().camera().position(), session.scene().camera().position());
                    for (size_t i = 0; i < game->scene().entityCount(); ++i)
                        if (auto m = game->scene().entityAt(i).model)
                            model = m;
                    EXPECT_FALSE(model.expired());
                }
            }
            return game;
        };
        callbacks.layout = [&, layout = std::move(callbacks.layout)](auto& session) {
            if (frame == 3)
                activateWindowButton("##toolbar", "Play");
            layout(session);
        };
        callbacks.update = [&](auto& session, const auto&) {
            if (frame == 6)
            {
                EXPECT_TRUE(session.sceneOutput().valid());
                throw EndPlay{};
            }
        };
        EXPECT_THROW(app.run(std::move(callbacks)), EndPlay);
        EXPECT_EQ(frame, 6);
        EXPECT_TRUE(model.expired());
        cleanValidation();
    }

    TEST_F(EditorPlayTest, ScriptUpdateErrorStopsSessionReturnsToEditAndPreservesHistory)
    {
        const auto scriptRoot = fs::temp_directory_path() / "incubator_editor_play_script_err";
        fs::remove_all(scriptRoot);
        fs::create_directories(scriptRoot);
        Incubator::Test::writeTestScript(scriptRoot, "scripts/ok.lua",
                              "return { update = function(self, dt) self.entity:translate(dt, 0, 0) end }\n");
        Incubator::Test::writeTestScript(scriptRoot, "scripts/boom.lua",
                              "return { update = function(self, dt) error('editor update boom') end }\n");

        auto config = options(false, 1280, 720);
        config.projectAssetRoot = Utils::Utf8::toUtf8String(scriptRoot);
        Editor::EditorApp app(config, userConfigDir());
        Editor::EditorView view;
        auto& controller = view.controller();
        auto& edits = controller.operations();
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        const auto hooks = hookWindowCallbacks(window);

        int frame = 0;
        uint64_t savedRevision = 0;
        bool sawError = false;
        bool thirdEntityMoved = false;
        bool returnedToEditAfterError = false;
        Game::GameSession* activeGame = nullptr;
        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            view.initialize(session, "");
            const auto e1 = edits.createEmpty(session.scene(), session.clearColor(), "First");
            const auto e2 = edits.createEmpty(session.scene(), session.clearColor(), "Second");
            const auto e3 = edits.createEmpty(session.scene(), session.clearColor(), "Third");
            ASSERT_TRUE(session.scene().setScriptComponent(e1, "scripts/ok.lua"));
            ASSERT_TRUE(session.scene().setScriptComponent(e2, "scripts/boom.lua"));
            ASSERT_TRUE(session.scene().setScriptComponent(e3, "scripts/ok.lua"));
            ASSERT_TRUE(controller.renameEntity(session, e1, "UnsavedFirst"));
            savedRevision = edits.currentRevision();
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            hooks.focus(window, GLFW_TRUE);
            if (activeGame && !activeGame->scriptError().empty())
            {
                sawError = true;
                thirdEntityMoved = std::abs(activeGame->scene().entityAt(2).transform.position().x) > 1e-6f;
            }
            activeGame = view.beginFrame(session);
            if (sawError)
            {
                EXPECT_EQ(activeGame, nullptr);
                returnedToEditAfterError = activeGame == nullptr;
            }
            return activeGame;
        };
        callbacks.update = [&](auto& session, const auto&) {
            if (frame == 10)
            {
                EXPECT_TRUE(sawError);
                EXPECT_TRUE(returnedToEditAfterError);
                EXPECT_FALSE(thirdEntityMoved);
                EXPECT_EQ(activeGame, nullptr);
                EXPECT_EQ(edits.currentRevision(), savedRevision);
                EXPECT_TRUE(controller.canUndo());
                EXPECT_EQ(session.scene().entityAt(0).name, "UnsavedFirst");
                EXPECT_NE(edits.message().find("editor update boom"), std::string::npos) << edits.message();
                session.requestExit();
            }
        };
        callbacks.layout = [&](auto& session) {
            if (frame == 3)
                activateWindowButton("##toolbar", "Play");
            view.layout(session);
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) { view.input(session, extent, input); };
        callbacks.ui = [&](auto& session) { view.ui(session); };
        callbacks.closeRequested = [&](auto& session) { view.requestClose(session); };
        callbacks.cancelInteraction = [&](auto& session) { view.cancelInteraction(session); };
        app.run(std::move(callbacks));

        std::error_code ec;
        fs::remove_all(scriptRoot, ec);
        cleanValidation();
    }
}  // namespace
