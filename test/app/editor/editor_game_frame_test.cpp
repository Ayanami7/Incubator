#include "editor_test_fixture.h"

#include "runtime/game/game_session.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Test;

    class EditorGameFrameTest : public EditorAppTest
    {};

    // 在下一帧准备目标之前读取已提交的图像，区分相机移出视锥和正常绘制。
    void checkGameImage(Editor::EditorApp& app, bool visible)
    {
        const auto& output = app.sceneOutput();
        const auto extent = output.extent();
        ASSERT_TRUE(output.valid());
        EXPECT_TRUE(output.fxaaEnabled());
        Render::Detail::RendererReviewAccess::withShadowOutput(
            app.renderer(), output, [](const auto&, const auto& image) {
                EXPECT_EQ(image.extent().width, 512u);
            });
        Render::Detail::RendererReviewAccess::withSceneOutput(
            app.renderer(), output, [&](const auto& device, const auto& image) {
                const auto pixels = TextureGpuReview::captureMip(device, image, 0, {extent.width, extent.height});
                ASSERT_EQ(pixels.size(), size_t(extent.width) * extent.height * 4);
                EXPECT_GT(pixels[1], 240);
                size_t foreground = 0;
                for (size_t i = 1; i < pixels.size(); i += 4)
                    foreground += pixels[i] < 240;
                if (visible)
                    EXPECT_GT(foreground, 500u);
                else
                    EXPECT_EQ(foreground, 0u);
            });
    }

    TEST_F(EditorGameFrameTest, RoutesOneSessionFromInputToSubmissionAndReturnsToEdit)
    {
        Editor::EditorApp app(options(), userConfigDir());
        std::optional<Game::GameSession> game;
        int frame = 0, selections = 0, lines = 0;
        std::string order;
        double elapsed = 0;
        Render::FrameExtent first{};
        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            session.scene().createEntity(Model::prepareModel(session.renderer(), GLTF));
            session.scene().setFxaaEnabled(false);
            session.scene().setShadows({});
            session.wireframeEnabled() = true;
            session.setSelectedEntitiesProvider([&] {
                ++selections;
                return std::span<const Scene::EntityId>{};
            });
            session.setDebugLineBuilder([&](const auto&, auto&) { ++lines; });
        };
        callbacks.beginFrame = [&](auto& session) -> Game::GameSession* {
            ++frame;
            order = "B";
            auto* window = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            const auto hooks = hookWindowCallbacks(window, false);
            hooks.focus(window, frame == 6 ? GLFW_FALSE : GLFW_TRUE);
            if (frame == 1)
            {
                game.emplace(session.scene(), session.clearColor());
                game->clearColor() = {0, 1, 0, 1};
                game->scene().setFxaaEnabled(true);
                auto shadows = Scene::defaultSceneShadows();
                shadows.resolution = 512;
                game->scene().setShadows(shadows);
                const auto camera = game->scene().createEntity();
                EXPECT_TRUE(game->scene().setCameraComponent(camera, {{}, true}));
            }
            if (frame == 2 || frame == 3 || frame == 5 || frame == 6)
                checkGameImage(session, frame != 3);
            if (frame == 2 || frame == 3)
                ImGui::GetIO().AddKeyEvent(ImGuiKey_D, frame == 2);
            if (frame == 5)
                game->resume();
            if (frame == 8)
            {
                EXPECT_EQ(selections, 0);
                EXPECT_EQ(lines, 0);
                game.reset();
            }
            return game ? &*game : nullptr;
        };
        callbacks.update = [&](auto& session, const auto&) {
            EXPECT_EQ(order, "B");
            order += 'U';
            if (frame == 9)
                session.requestExit();
        };
        callbacks.layout = [&](auto& session) {
            EXPECT_EQ(order, "BU");
            order += 'L';
            if (frame == 3)
                return;
            if (frame > 1)
                ImGui::SetWindowSize("Viewport", frame == 2 ? ImVec2(100, 420) : ImVec2(420, 280));
            if (frame == 2)
                ImGui::SetWindowFocus("Viewport");
            session.sceneViewport("Viewport");
            EXPECT_EQ(session.sceneOutput().fxaaEnabled(), game.has_value());
            EXPECT_EQ(session.sceneDrawList() == nullptr, game.has_value());
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) {
            EXPECT_EQ(order, "BUL");
            EXPECT_EQ(input.keyD, frame == 2);
            order += 'I';
            if (frame == 1)
                first = extent;
            if (frame == 2)
            {
                EXPECT_NE(extent, first);
                elapsed = session.lastFrameTime().deltaSeconds();
                EXPECT_GT(elapsed, 0);
            }
            if (game && !game->paused())
            {
                const auto camera = game->scene().entityAt(1).id;
                // 窄视口下模型完全在视锥外，沿用上一帧的宽高比仍可看到模型。
                const float x = input.keyD ? 2.8f : 0.0f;
                EXPECT_TRUE(game->scene().setTransform(camera, Scene::Transform({x, 0, 4})));
            }
        };
        callbacks.ui = [&](auto& session) {
            EXPECT_EQ(order, frame == 3 || frame == 6 ? "BUL" : "BULI") << frame;
            EXPECT_FALSE(session.scene().fxaaEnabled());
            EXPECT_TRUE(session.wireframeEnabled());
            EXPECT_EQ(session.scene().entityCount(), 1u);
            EXPECT_NE(session.clearColor()[1], 1.0f);
            if (!game)
                return;
            EXPECT_EQ(game->paused(), frame == 3 || frame == 4 || frame >= 6);
            EXPECT_DOUBLE_EQ(game->elapsedSeconds(), elapsed);
            EXPECT_EQ(game->scene().camera().position(), glm::vec3(frame >= 2 && frame <= 4 ? 2.8f : 0, 0, 4));
        };
        app.run(std::move(callbacks));
        EXPECT_EQ(frame, 9);
        EXPECT_EQ(selections, 1);
        EXPECT_EQ(lines, 1);
        cleanValidation();
    }
}  // namespace
