#include "runtime/game/game_session.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <limits>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_source.h"
#include "support/script_fixture.h"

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

    TEST(GameSessionTest, MovesOnlyMappedRootAtConstantWorldSpeedAcrossFrameRates)
    {
        Scene::Scene source;
        const auto rotation = glm::angleAxis(0.7f, glm::vec3(0, 1, 0));
        const Scene::Transform start({1, 2, 3}, rotation, {-1, 2, 3});
        source.createEntity({}, start, true, "Twin");
        const auto target = source.createEntity({}, start, true, "Twin");
        for (const int fps : {30, 60, 144})
        {
            Game::GameSession game(source, BACKGROUND, target);
            game.tick(3, {1, 1});
            for (int i = 0; i < fps; ++i)
                game.tick(1.0 / fps, {1, -1});
            const auto& scene = game.scene();
            const auto moved = scene.entityAt(1).transform;
            const auto offset = moved.position() - start.position();
            EXPECT_NEAR(glm::length(offset), 3.0f, 0.0001f);
            EXPECT_NEAR(offset.x, 3.0f / std::sqrt(2.0f), 0.0001f);
            EXPECT_NEAR(offset.z, -offset.x, 0.0001f);
            EXPECT_EQ(offset.y, 0.0f);
            EXPECT_EQ(moved.rotation(), start.rotation());
            EXPECT_EQ(moved.scale(), start.scale());
            EXPECT_EQ(scene.entityAt(0).transform.matrix(), start.matrix());
        }
        EXPECT_EQ(source.lookup(target)->transform.matrix(), start.matrix());
    }

    TEST(GameSessionTest, MovementPrecedesCameraSyncAndSkipsIdleIntervals)
    {
        Scene::Scene source;
        const auto root = source.createEntity();
        const Scene::Transform local({0, 2, 5}, glm::angleAxis(-0.3f, glm::vec3(1, 0, 0)));
        const auto camera = source.createEntity({}, local);
        ASSERT_TRUE(source.setParent(camera, root));
        ASSERT_TRUE(source.setCameraComponent(camera, {{}, true}));
        Game::GameSession game(source, BACKGROUND, root);
        game.tick(42, {1, 0});
        game.tick(0.5, {0, -1});
        EXPECT_EQ(game.scene().camera().position(), glm::vec3(0, 2, 3.5f));
        game.pause();
        game.tick(120, {-1, 0});
        game.resume();
        game.tick(120, {0, 1});
        game.tick(2);
        EXPECT_EQ(game.scene().entityAt(0).transform.position(), glm::vec3(0, 0, -1.5f));
        game.tick(1, {0.5f, 0});
        EXPECT_EQ(game.scene().camera().position(), glm::vec3(1.5f, 2, 3.5f));
        EXPECT_EQ(game.scene().entityAt(1).transform.matrix(), local.matrix());
        ASSERT_TRUE(game.scene().destroyEntity(game.scene().entityAt(1).id));
        ASSERT_TRUE(game.scene().destroyEntity(game.scene().entityAt(0).id));
        const auto replacement = game.scene().createEntity();
        game.tick(1, {1, 0});
        EXPECT_EQ(game.scene().lookup(replacement)->transform.position(), glm::vec3(0));

        Game::GameSession preview(source, BACKGROUND);
        preview.tick(0);
        preview.tick(1, {0, 1});
        EXPECT_EQ(preview.scene().entityAt(0).transform.position(), glm::vec3(0));
        EXPECT_EQ(preview.scene().camera().position(), local.position());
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

    TEST(GameSessionTest, LoadsAllScriptsBeforeStartSyncsCameraAndReloadsAcrossSessions)
    {
        const auto root = std::filesystem::temp_directory_path() / "incubator_game_session_script_test";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);

        Incubator::Test::writeTestScript(root, "scripts/player.lua", R"lua(
local Player = {}
function Player:start(entity)
    assert(entity == self.entity)
    self.speed = 3
    self.entity:translate(0, 0, -1)
end
function Player:update(dt)
    local x, z = Input.movement()
    self.entity:translate(x * self.speed * dt, 0, z * self.speed * dt)
end
return Player
)lua");
        Incubator::Test::writeTestScript(root, "scripts/spin.lua", R"lua(
local Spin = {}
function Spin:update(dt)
    self.entity:rotateY(dt)
end
return Spin
)lua");

        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource assets(*fileIO, root);

        Scene::Scene source;
        const auto player = source.createEntity({}, Scene::Transform{}, true, "Player");
        const auto camera = source.createEntity({}, Scene::Transform({0, 2, 5}), true, "MainCamera");
        const auto spinner = source.createEntity({}, Scene::Transform{}, true, "Spinner");
        ASSERT_TRUE(source.setParent(camera, player));
        ASSERT_TRUE(source.setCameraComponent(camera, {{}, true}));
        ASSERT_TRUE(source.setScriptComponent(player, "scripts/player.lua"));
        ASSERT_TRUE(source.setScriptComponent(spinner, "scripts/spin.lua"));

        // 有脚本却未提供资产源必须以 CONFIG 拒绝。
        EXPECT_THROW(
            {
                try
                {
                    Game::GameSession bad(source, BACKGROUND);
                }
                catch (const Error::Exception& ex)
                {
                    EXPECT_EQ(ex.code(), Error::Code::CONFIG);
                    throw;
                }
            },
            Error::Exception);

        // 第一轮速度 3。
        {
            Game::GameSession game(source, BACKGROUND, assets);
            EXPECT_TRUE(game.scriptError().empty());
            // start 已执行，且相机已同步到 Player(0,0,-1) + Camera(0,2,5)。
            EXPECT_NEAR(game.scene().entityAt(0).transform.position().z, -1.0f, 1e-5f);
            EXPECT_NEAR(game.scene().camera().position().z, 4.0f, 1e-5f);

            // 首帧不执行 update，也不累计时间。
            game.tick(5.0, {0, -1});
            EXPECT_EQ(game.elapsedSeconds(), 0.0);
            EXPECT_NEAR(game.scene().entityAt(0).transform.position().z, -1.0f, 1e-5f);

            // 有效 update：W 移动 0.5s * 3 = -1.5；Spinner 绕 Y 旋转 0.5 rad。
            game.tick(0.5, {0, -1});
            EXPECT_NEAR(game.elapsedSeconds(), 0.5, 1e-6);
            EXPECT_NEAR(game.scene().entityAt(0).transform.position().z, -2.5f, 1e-5f);
            EXPECT_NEAR(game.scene().camera().position().z, 2.5f, 1e-5f);
            const auto expectedSpin = glm::angleAxis(0.5f, glm::vec3(0, 1, 0));
            EXPECT_NEAR(std::abs(glm::dot(game.scene().entityAt(2).transform.rotation(), expectedSpin)), 1.0f, 1e-5f);

            // 暂停不推进，恢复首帧不位移。
            game.pause();
            game.tick(10.0, {1, 0});
            EXPECT_NEAR(game.elapsedSeconds(), 0.5, 1e-6);
            game.resume();
            game.tick(10.0, {1, 0});
            EXPECT_NEAR(game.elapsedSeconds(), 0.5, 1e-6);
            EXPECT_NEAR(game.scene().entityAt(0).transform.position().x, 0.0f, 1e-5f);
        }

        // 停止后源场景未改动，覆写脚本速度为 6，第二轮立即生效。
        EXPECT_EQ(source.lookup(player)->transform.position(), glm::vec3(0));
        Incubator::Test::writeTestScript(root, "scripts/player.lua", R"lua(
local Player = {}
function Player:start(entity) self.speed = 6 end
function Player:update(dt)
    local x, z = Input.movement()
    self.entity:translate(x * self.speed * dt, 0, z * self.speed * dt)
end
return Player
)lua");
        {
            Game::GameSession game(source, BACKGROUND, assets);
            game.tick(1.0, {0, -1});
            game.tick(0.5, {0, -1});
            EXPECT_NEAR(game.scene().entityAt(0).transform.position().z, -3.0f, 1e-5f);
        }

        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    TEST(GameSessionTest, HandlesScriptErrorsAndStopsRemainingUpdates)
    {
        const auto root = std::filesystem::temp_directory_path() / "incubator_game_session_error_test";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource assets(*fileIO, root);

        Scene::Scene source;
        const auto e1 = source.createEntity({}, Scene::Transform{}, true, "First");
        const auto e2 = source.createEntity({}, Scene::Transform{}, true, "Second");
        const auto e3 = source.createEntity({}, Scene::Transform{}, true, "Third");

        // 1. 缺失文件
        ASSERT_TRUE(source.setScriptComponent(e1, "scripts/missing.lua"));
        EXPECT_THROW(Game::GameSession(source, BACKGROUND, assets), Error::Exception);

        // 2. 语法错误
        Incubator::Test::writeTestScript(root, "scripts/bad.lua", "return { update = function( end }");
        ASSERT_TRUE(source.setScriptComponent(e1, "scripts/bad.lua"));
        EXPECT_THROW(Game::GameSession(source, BACKGROUND, assets), Error::Exception);

        // 3. 顶层错误
        Incubator::Test::writeTestScript(root, "scripts/bad.lua", "error('top boom')");
        EXPECT_THROW(Game::GameSession(source, BACKGROUND, assets), Error::Exception);

        // 4. start 错误（确认全部装载后才 start）
        Incubator::Test::writeTestScript(root, "scripts/bad.lua", "return { start = function() error('start boom') end }");
        EXPECT_THROW(Game::GameSession(source, BACKGROUND, assets), Error::Exception);

        // 5. 第二实体 update 报错时，第三实体本帧不得执行，且后续 tick 保持停止。
        Incubator::Test::writeTestScript(root, "scripts/step.lua", R"lua(
local Step = {}
function Step:update(dt) self.entity:translate(dt, 0, 0) end
return Step
)lua");
        Incubator::Test::writeTestScript(root, "scripts/fail_update.lua", R"lua(
local Fail = {}
function Fail:update(dt) error('update boom') end
return Fail
)lua");
        ASSERT_TRUE(source.setScriptComponent(e1, "scripts/step.lua"));
        ASSERT_TRUE(source.setScriptComponent(e2, "scripts/fail_update.lua"));
        ASSERT_TRUE(source.setScriptComponent(e3, "scripts/step.lua"));

        {
            Game::GameSession game(source, BACKGROUND, assets);
            game.tick(0.1);  // 首帧
            EXPECT_TRUE(game.scriptError().empty());
            game.tick(0.5);  // 第二帧：e1 移动，e2 报错，e3 不执行。
            EXPECT_FALSE(game.scriptError().empty());
            EXPECT_NE(game.scriptError().find("update boom"), std::string::npos);
            EXPECT_NEAR(game.scene().entityAt(0).transform.position().x, 0.5f, 1e-5f);
            EXPECT_NEAR(game.scene().entityAt(2).transform.position().x, 0.0f, 1e-5f);
            EXPECT_EQ(game.elapsedSeconds(), 0.0);

            // 报错后继续 tick 不再推进。
            game.tick(1.0);
            EXPECT_NEAR(game.scene().entityAt(0).transform.position().x, 0.5f, 1e-5f);
            EXPECT_NEAR(game.scene().entityAt(2).transform.position().x, 0.0f, 1e-5f);
        }

        // 修复后可以重新 Play，且源场景未被修改。
        Incubator::Test::writeTestScript(root, "scripts/fail_update.lua", R"lua(
local Fixed = {}
function Fixed:update(dt) self.entity:translate(dt, 0, 0) end
return Fixed
)lua");
        {
            Game::GameSession game(source, BACKGROUND, assets);
            game.tick(0.1);
            game.tick(0.5);
            EXPECT_TRUE(game.scriptError().empty());
            EXPECT_NEAR(game.scene().entityAt(0).transform.position().x, 0.5f, 1e-5f);
            EXPECT_NEAR(game.scene().entityAt(1).transform.position().x, 0.5f, 1e-5f);
            EXPECT_NEAR(game.scene().entityAt(2).transform.position().x, 0.5f, 1e-5f);
        }

        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
}  // namespace
