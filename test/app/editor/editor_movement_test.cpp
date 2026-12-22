#include "editor_test_fixture.h"

#include <chrono>
#include <fstream>
#include <thread>

namespace
{
    using namespace Incubator;
    using namespace Incubator::Test;

    class EditorMovementTest : public EditorAppTest
    {};

    // 绿色背景上唯一的模型是静止方块，按像素中心验证实际画面中的相对移动。
    double cubeCenterX(Editor::EditorApp& app)
    {
        const auto& output = app.sceneOutput();
        const auto extent = output.extent();
        double sum = 0;
        size_t count = 0;
        Render::Detail::RendererReviewAccess::withSceneOutput(
            app.renderer(), output, [&](const auto& device, const auto& image) {
                const auto pixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                for (size_t i = 0; i < pixels.size() / 4; ++i)
                {
                    if (pixels[i * 4] < 20 && pixels[i * 4 + 1] > 240 && pixels[i * 4 + 2] < 20)
                        continue;
                    sum += i % extent.width;
                    ++count;
                }
            });
        EXPECT_GT(count, 500u);
        return count ? sum / count : 0;
    }

    TEST_F(EditorMovementTest, OnlySelectedRootMovesWithChildCameraAndRestartsFromEdit)
    {
        auto config = options(false, 960, 640);
        config.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
        config.clearColor = {0, 1, 0, 1};
        Editor::EditorApp app(config, userConfigDir());
        Editor::EditorView view;
        auto& controller = view.controller();
        auto& edits = controller.operations();
        const Scene::Transform local({0, 2, 5}, glm::angleAxis(glm::radians(-20.0f), glm::vec3(1, 0, 0)));
        Scene::EntityId root, camera, cube;
        uint64_t revision = 0;
        const auto savedFile = [] {
            std::ifstream file("movement.json", std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(file), {});
        };
        std::string saved;
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        const auto hooks = hookWindowCallbacks(window);
        int frame = 0;
        glm::vec3 expected(0);
        double initialX = 0;
        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            view.initialize(session, "");
            session.scene().setShadows({});
            cube = controller.createPrimitive(session, Editor::PrimitiveKind::Cube);
            ASSERT_TRUE(cube.valid());
            root = controller.createEmptyObject(session);
            camera = edits.createCamera(session.scene(), session.clearColor());
            ASSERT_TRUE(controller.setParent(session, camera, root));
            ASSERT_TRUE(edits.setTransform(session.scene(), session.clearColor(), local));
            ASSERT_TRUE(controller.save(session, "movement.json"));
            saved = savedFile();
            EXPECT_FALSE(saved.empty());
            controller.setGizmoMode(Editor::GizmoMode::Rotate);
            edits.clearSelection();
            revision = edits.currentRevision();
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            hooks.focus(window, GLFW_TRUE);
            auto* game = view.beginFrame(session);
            const bool active = (frame >= 7 && frame <= 9) || (frame >= 11 && frame <= 18) ||
                                frame == 20 || frame == 21;
            EXPECT_EQ(game != nullptr, active) << frame;
            if (game)
            {
                if (frame == 20)
                    expected = glm::vec3(0);
                const auto& scene = game->scene();
                EXPECT_EQ(scene.entityAt(0).transform.position(), session.scene().lookup(cube)->transform.position());
                EXPECT_EQ(scene.entityAt(1).transform.position(), expected) << frame;
                EXPECT_EQ(scene.entityAt(2).transform.matrix(), local.matrix());
                EXPECT_EQ(scene.camera().position(), expected + local.position()) << frame;
                EXPECT_EQ(game->paused(), frame == 15 || frame == 16);
            }
            if (frame == 12)
                initialX = cubeCenterX(session);
            if (frame == 13)
                EXPECT_LT(cubeCenterX(session), initialX - 5);
            return game;
        };
        callbacks.update = [&](auto& session, const auto&) {
            if (frame == 4)
                controller.select(camera);
            if (frame == 5)
                edits.addSelection(root);
            if (frame == 6)
                controller.select(root);
            auto& io = ImGui::GetIO();
            if (frame == 8 || frame == 12)
                io.AddKeyEvent(ImGuiKey_D, true);
            if (frame == 9 || frame == 13)
                io.AddKeyEvent(ImGuiKey_D, false);
            if (frame == 13 || frame == 15)
                io.AddKeyEvent(ImGuiKey_W, true);
            if (frame == 14 || frame == 17)
                io.AddKeyEvent(ImGuiKey_W, false);
            if (frame == 14)
                io.AddKeyEvent(ImGuiKey_A, true);
            if (frame == 15)
                io.AddKeyEvent(ImGuiKey_A, false);
            if (frame == 22)
            {
                session.requestExit();
                EXPECT_EQ(controller.gizmoMode(), Editor::GizmoMode::Rotate);
                EXPECT_EQ(controller.selected(), root);
                EXPECT_EQ(session.scene().lookup(root)->transform.position(), glm::vec3(0));
                EXPECT_EQ(session.scene().lookup(camera)->transform.matrix(), local.matrix());
                EXPECT_EQ(edits.currentRevision(), revision);
                EXPECT_FALSE(controller.isDirty());
                EXPECT_EQ(savedFile(), saved);
            }
        };
        callbacks.layout = [&](auto& session) {
            if ((frame >= 3 && frame <= 5) || frame == 10 || frame == 19)
                activateWindowButton("##toolbar", "Move selected (WASD)");
            if (frame == 6)
                activateWindowButton("##toolbar", "Play");
            if (frame == 9 || frame == 18 || frame == 21)
                activateWindowButton("##play", "Stop");
            if (frame == 14)
            {
                ImGui::GetIO().WantTextInput = true;
                activateWindowButton("##play", "Pause");
            }
            if (frame == 16)
                activateWindowButton("##play", "Resume");
            view.layout(session);
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) {
            if (frame == 8 || frame == 12)
                EXPECT_TRUE(input.keyD);
            if (frame == 12)
                expected.x += 3.0f * float(session.lastFrameTime().deltaSeconds());
            if (frame == 13)
            {
                EXPECT_TRUE(input.keyW);
                expected.z -= 3.0f * float(session.lastFrameTime().deltaSeconds());
            }
            if (frame == 14)
                EXPECT_EQ(input.movement(), glm::vec2(0));
            view.input(session, extent, input);
        };
        callbacks.ui = [&](auto& session) {
            view.ui(session);
            // 给下一帧留出足够的实际间隔，使像素位移不依赖机器帧率。
            if (frame == 11)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
        };
        callbacks.cancelInteraction = [&](auto& session) { view.cancelInteraction(session); };
        app.run(std::move(callbacks));
        EXPECT_EQ(frame, 22);
        cleanValidation();
    }
}  // namespace
