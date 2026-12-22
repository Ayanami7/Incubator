#include "runtime/game/game_session.h"

#include <gtest/gtest.h>

#include <limits>

#include "runtime/core/error/error.h"

namespace
{
    using namespace Incubator;
    constexpr std::array<float, 4> BACKGROUND{0.1f, 0.2f, 0.3f, 1};

    TEST(GameSessionTest, PauseAndResumeKeepOneCopyAndDiscardIdleIntervals)
    {
        Scene::Scene source;
        source.createEntity();
        std::optional<Game::GameSession> game;
        game.emplace(source, BACKGROUND);
        const auto id = game->scene().entityAt(0).id;
        EXPECT_FALSE(game->paused());
        game->tick(30);
        EXPECT_EQ(game->elapsedSeconds(), 0);
        game->tick(0.25);
        game->tick(0.125);
        game->pause();
        EXPECT_TRUE(game->paused());
        game->tick(3600);
        EXPECT_EQ(game->elapsedSeconds(), 0.375);
        game->resume();
        game->tick(120);
        EXPECT_EQ(game->elapsedSeconds(), 0.375);
        game->resume();
        game->tick(0.5);
        EXPECT_EQ(game->elapsedSeconds(), 0.875);
        EXPECT_EQ(game->scene().entityAt(0).id, id);

        game.reset();
        game.emplace(source, BACKGROUND);
        EXPECT_NE(game->scene().entityAt(0).id, id);
        EXPECT_EQ(game->elapsedSeconds(), 0);
        game->tick(45);
        game->tick(0.25);
        EXPECT_EQ(game->elapsedSeconds(), 0.25);
        game->pause();
        game.reset();
        EXPECT_FALSE(game);
    }

    TEST(GameSessionTest, FollowsHierarchyOnFirstAndResumedFramesThenRestoresInitialView)
    {
        Scene::Scene source;
        source.setCamera(Scene::Camera({0, 1, 9}));
        const auto root = source.createEntity({}, Scene::Transform({1, 0, 0}));
        const auto camera = source.createEntity({}, Scene::Transform({0, 2, 3}));
        ASSERT_TRUE(source.setParent(camera, root));
        const Scene::Perspective lens{1.2f, 0.2f, 80};
        ASSERT_TRUE(source.setCameraComponent(camera, {lens, true}));
        Game::GameSession game(source, BACKGROUND);
        auto& scene = game.scene();
        const auto player = scene.entityAt(0).id;
        EXPECT_EQ(scene.camera().position(), glm::vec3(1, 2, 3));
        EXPECT_EQ(scene.camera().perspective(), lens);
        ASSERT_TRUE(scene.setTransform(player, Scene::Transform({2, 0, 0})));
        game.tick(5);
        EXPECT_EQ(scene.camera().position(), glm::vec3(2, 2, 3));
        game.pause();
        ASSERT_TRUE(scene.setTransform(player, Scene::Transform({3, 0, 0})));
        game.tick(10);
        EXPECT_EQ(scene.camera().position(), glm::vec3(2, 2, 3));
        game.resume();
        game.tick(15);
        EXPECT_EQ(scene.camera().position(), glm::vec3(3, 2, 3));
        EXPECT_EQ(game.elapsedSeconds(), 0);
        ASSERT_TRUE(scene.removeCameraComponent(scene.entityAt(1).id));
        game.tick(0.25);
        EXPECT_EQ(scene.camera().position(), glm::vec3(0, 1, 9));
        EXPECT_EQ(scene.camera().perspective(), source.camera().perspective());
        EXPECT_TRUE(source.primaryCamera());
    }

    TEST(GameSessionTest, NoPrimaryUsesInitialObserverAndStopDiscardsChanges)
    {
        Scene::Scene source;
        source.setCamera(Scene::Camera({2, 3, 4}));
        const auto id = source.createEntity();
        auto color = BACKGROUND;
        {
            Game::GameSession game(source, color);
            EXPECT_EQ(game.scene().camera().position(), glm::vec3(2, 3, 4));
            game.clearColor()[0] = 1;
            const auto copyId = game.scene().entityAt(0).id;
            ASSERT_TRUE(game.scene().setCameraComponent(copyId, {{}, true}));
            game.tick(1);
            EXPECT_EQ(game.scene().camera().position(), glm::vec3(0));
            ASSERT_TRUE(game.scene().destroyEntity(copyId));
            game.tick(0.5);
            EXPECT_EQ(game.scene().camera().position(), glm::vec3(2, 3, 4));
        }
        EXPECT_EQ(color, BACKGROUND);
        EXPECT_EQ(source.camera().position(), glm::vec3(2, 3, 4));
        ASSERT_TRUE(source.lookup(id));
        EXPECT_FALSE(source.lookup(id)->camera);
    }

    TEST(GameSessionTest, FailedStartLeavesNoSessionAndCanRetry)
    {
        Scene::Scene source;
        const auto stale = source.createEntity();
        ASSERT_TRUE(source.destroyEntity(stale));
        std::optional<Game::GameSession> game;
        EXPECT_THROW(game.emplace(source, BACKGROUND, stale), Error::Exception);
        EXPECT_FALSE(game);
        const auto live = source.createEntity();
        game.emplace(source, BACKGROUND, live);
        EXPECT_TRUE(game);
        EXPECT_TRUE(source.lookup(live));
    }

    TEST(GameSessionTest, InvalidIntervalsDoNotCorruptElapsedTime)
    {
        Scene::Scene source;
        Game::GameSession game(source, BACKGROUND);
        game.tick(0);
        game.tick(-1);
        game.tick(std::numeric_limits<double>::infinity());
        game.tick(std::numeric_limits<double>::quiet_NaN());
        game.tick(0.5);
        EXPECT_EQ(game.elapsedSeconds(), 0.5);
    }
}  // namespace
