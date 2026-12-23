#include "editor_test_fixture.h"

#include <chrono>
#include <fstream>
#include <thread>

#include "support/script_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Test;

    class EditorMovementTest : public EditorAppTest
    {};

    // 绿色背景上唯一的模型是旋转方块，按像素中心验证实际画面中的相对移动。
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

    TEST_F(EditorMovementTest, ScriptsMoveAndSpinWithoutSelectionAndRestartFromEdit)
    {
        const auto projectAssets = fs::temp_directory_path() / "incubator_editor_movement_script_assets";
        fs::remove_all(projectAssets);
        fs::create_directories(projectAssets);
        Incubator::Test::writeTestScript(projectAssets, "scripts/player.lua", R"lua(
local Player = {}
function Player:start(entity)
    self.speed = 3
end
function Player:update(dt)
    local x, z = Input.movement()
    self.entity:translate(x * self.speed * dt, 0, z * self.speed * dt)
end
return Player
)lua");
        Incubator::Test::writeTestScript(projectAssets, "scripts/spin.lua", R"lua(
local Spin = {}
function Spin:update(dt)
    self.entity:rotateY(dt)
end
return Spin
)lua");

        auto config = options(false, 960, 640);
        config.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
        config.projectAssetRoot = Utils::Utf8::toUtf8String(projectAssets);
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
        glm::quat expectedSpin(1, 0, 0, 0);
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
            ASSERT_TRUE(edits.setEntityScript(session.scene(), session.clearColor(), root, "scripts/player.lua"));
            ASSERT_TRUE(edits.setEntityScript(session.scene(), session.clearColor(), cube, "scripts/spin.lua"));
            ASSERT_TRUE(controller.save(session, "movement.json"));
            saved = savedFile();
            EXPECT_FALSE(saved.empty());
            controller.setGizmoMode(Editor::GizmoMode::Rotate);
            edits.clearSelection();  // 清空选择后普通 Play 仍须生效。
            revision = edits.currentRevision();
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            hooks.focus(window, GLFW_TRUE);
            auto* game = view.beginFrame(session);
            const bool active = (frame >= 4 && frame <= 12) || (frame >= 14 && frame <= 15);
            EXPECT_EQ(game != nullptr, active) << frame;
            if (game)
            {
                if (frame == 14)
                {
                    expected = glm::vec3(0);
                    expectedSpin = glm::quat(1, 0, 0, 0);
                }
                const auto& scene = game->scene();
                EXPECT_EQ(scene.entityAt(0).transform.position(), session.scene().lookup(cube)->transform.position());
                EXPECT_NEAR(std::abs(glm::dot(scene.entityAt(0).transform.rotation(), expectedSpin)), 1.0f, 1e-3f)
                    << frame;
                EXPECT_NEAR(glm::length(scene.entityAt(1).transform.position() - expected), 0.0f, 1e-4f) << frame;
                EXPECT_EQ(scene.entityAt(2).transform.matrix(), local.matrix());
                EXPECT_NEAR(glm::length(scene.camera().position() - (expected + local.position())), 0.0f, 1e-4f)
                    << frame;
                EXPECT_EQ(game->paused(), frame == 9 || frame == 10);
            }
            if (frame == 6)
                initialX = cubeCenterX(session);
            if (frame == 7)
                EXPECT_LT(cubeCenterX(session), initialX - 5);
            return game;
        };
        callbacks.update = [&](auto& session, const auto&) {
            auto& io = ImGui::GetIO();
            if (frame == 6)
                io.AddKeyEvent(ImGuiKey_D, true);
            if (frame == 7)
            {
                io.AddKeyEvent(ImGuiKey_D, false);
                io.AddKeyEvent(ImGuiKey_W, true);
            }
            if (frame == 8)
            {
                io.AddKeyEvent(ImGuiKey_W, false);
                io.AddKeyEvent(ImGuiKey_A, true);
            }
            if (frame == 9)
                io.AddKeyEvent(ImGuiKey_A, false);
            if (frame == 16)
            {
                session.requestExit();
                EXPECT_EQ(controller.gizmoMode(), Editor::GizmoMode::Rotate);
                EXPECT_FALSE(controller.selected().valid());
                EXPECT_EQ(session.scene().lookup(root)->transform.position(), glm::vec3(0));
                EXPECT_EQ(session.scene().lookup(cube)->transform.rotation(), glm::quat(1, 0, 0, 0));
                EXPECT_EQ(session.scene().lookup(camera)->transform.matrix(), local.matrix());
                EXPECT_EQ(edits.currentRevision(), revision);
                EXPECT_FALSE(controller.isDirty());
                EXPECT_EQ(savedFile(), saved);
            }
        };
        callbacks.layout = [&](auto& session) {
            if (frame == 3 || frame == 13)
                activateWindowButton("##toolbar", "Play");
            if (frame == 12 || frame == 15)
                activateWindowButton("##play", "Stop");
            if (frame == 8)
            {
                ImGui::GetIO().WantTextInput = true;
                activateWindowButton("##play", "Pause");
            }
            if (frame == 10)
                activateWindowButton("##play", "Resume");
            view.layout(session);
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) {
            if (frame >= 5 && frame <= 7)
            {
                const float dt = float(session.lastFrameTime().deltaSeconds());
                if (dt > 0.0f)
                    expectedSpin = expectedSpin * glm::angleAxis(dt, glm::vec3(0, 1, 0));
            }
            if (frame == 6)
            {
                EXPECT_TRUE(input.keyD);
                expected.x += 3.0f * float(session.lastFrameTime().deltaSeconds());
            }
            if (frame == 7)
            {
                EXPECT_TRUE(input.keyW);
                expected.z -= 3.0f * float(session.lastFrameTime().deltaSeconds());
            }
            if (frame == 8)
                EXPECT_EQ(input.movement(), glm::vec2(0));
            view.input(session, extent, input);
        };
        callbacks.ui = [&](auto& session) {
            view.ui(session);
            // 给下一帧留出足够的实际间隔，使像素位移不依赖机器帧率。
            if (frame == 5)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
        };
        callbacks.cancelInteraction = [&](auto& session) { view.cancelInteraction(session); };
        app.run(std::move(callbacks));
        EXPECT_EQ(frame, 16);

        std::error_code ec;
        fs::remove_all(projectAssets, ec);
        cleanValidation();
    }
}  // namespace
