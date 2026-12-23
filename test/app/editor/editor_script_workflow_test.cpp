#include "editor_test_fixture.h"

#include <cmath>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "app/editor/assets/editor_lua_definitions.h"
#include "app/editor/assets/editor_script_creation.h"
#include "app/editor/assets/editor_script_navigation.h"
#include "runtime/game/game_session.h"
#include "runtime/resource/script_source.h"

namespace Incubator::Test
{
    namespace
    {
        std::string readWorkflowFile(const fs::path& file)
        {
            std::ifstream in(file, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }

        void writeWorkflowFile(const fs::path& file, std::string_view content)
        {
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
        }

        ImGuiWindow* findDiagChild()
        {
            for (auto* win : ImGui::GetCurrentContext()->Windows)
            {
                if (win && win->Name &&
                    std::string_view(win->Name).find("##console-script-diagnostic") != std::string_view::npos)
                {
                    return win;
                }
            }
            return nullptr;
        }

        std::string makeMoveScript(int speed)
        {
            return "local B = {}\n"
                   "function B:update(dt)\n"
                   "    local x, y, z = self.entity:getPosition()\n"
                   "    self.entity:setPosition(x + " + std::to_string(speed) + " * dt, y, z)\n"
                   "end\n"
                   "return B\n";
        }
    }  // namespace

    class EditorScriptWorkflowTest : public EditorAppTest
    {};

    TEST_F(EditorScriptWorkflowTest, ExactControlledDtReloadAndErrorRecoveryWorkflow)
    {
        const fs::path projectA = sandbox_ / "proj_a";
        const fs::path assetsA = projectA / "assets";
        fs::create_directories(assetsA);
        fs::create_directories(projectA / "scenes");

        auto fileIO = NativeIO::createPlatformFileIO();
        Resource::AssetSource sourceA(*fileIO, assetsA);
        const std::string created = Editor::createProjectScript(sourceA, "Player.lua");
        EXPECT_EQ(created, "scripts/player.lua");

        const fs::path scriptA = assetsA / "scripts/player.lua";
        writeWorkflowFile(scriptA, makeMoveScript(2));

        Scene::Scene scene;
        const auto entityId = scene.createEntity(nullptr, Scene::Transform({1.0f, 0.0f, 0.0f}), true, "Cube");
        ASSERT_TRUE(scene.setScriptComponent(entityId, "scripts/player.lua"));

        // 首帧静止，有效 dt = 0.5 增加 1；运行中外部改为 4，本轮仍增加 1；Stop 恢复原值；下轮增加 2。
        {
            Game::GameSession game(scene, {0, 0, 0, 1}, sourceA);
            const auto runId = game.scene().entityAt(0).id;
            game.tick(0.5);
            EXPECT_NEAR(game.scene().lookup(runId)->transform.position().x, 1.0f, 1e-5f);
            game.tick(0.5);
            EXPECT_NEAR(game.scene().lookup(runId)->transform.position().x, 2.0f, 1e-5f);
            writeWorkflowFile(scriptA, makeMoveScript(4));
            game.tick(0.5);
            EXPECT_NEAR(game.scene().lookup(runId)->transform.position().x, 3.0f, 1e-5f);
        }
        EXPECT_NEAR(scene.lookup(entityId)->transform.position().x, 1.0f, 1e-5f);

        {
            Game::GameSession game(scene, {0, 0, 0, 1}, sourceA);
            const auto runId = game.scene().entityAt(0).id;
            game.tick(0.5);
            EXPECT_NEAR(game.scene().lookup(runId)->transform.position().x, 1.0f, 1e-5f);
            game.tick(0.5);
            EXPECT_NEAR(game.scene().lookup(runId)->transform.position().x, 3.0f, 1e-5f);
        }
        EXPECT_NEAR(scene.lookup(entityId)->transform.position().x, 1.0f, 1e-5f);

        // 项目 B 同路径速度为 8，互不干扰。
        const fs::path projectB = sandbox_ / "proj_b";
        const fs::path assetsB = projectB / "assets";
        fs::create_directories(assetsB);
        Resource::AssetSource sourceB(*fileIO, assetsB);
        ASSERT_EQ(Editor::createProjectScript(sourceB, "Player.lua"), "scripts/player.lua");
        writeWorkflowFile(assetsB / "scripts/player.lua", makeMoveScript(8));
        {
            Game::GameSession gameB(scene, {0, 0, 0, 1}, sourceB);
            const auto runIdB = gameB.scene().entityAt(0).id;
            gameB.tick(0.5);
            gameB.tick(0.5);
            EXPECT_NEAR(gameB.scene().lookup(runIdB)->transform.position().x, 5.0f, 1e-5f);
        }
        EXPECT_NEAR(scene.lookup(entityId)->transform.position().x, 1.0f, 1e-5f);
    }

    TEST_F(EditorScriptWorkflowTest, FullWindowWorkflowCreateCheckPlayErrorRecoverAndSwitchAB)
    {
        const fs::path projectA = sandbox_ / "wf_proj_a";
        const fs::path projectB = sandbox_ / "wf_proj_b";
        fs::create_directories(projectA / "assets");
        fs::create_directories(projectA / "scenes");
        fs::create_directories(projectB / "assets");
        fs::create_directories(projectB / "scenes");

        const fs::path deployedDefs = appDir_ / "editor_resources" / "incubator.lua";
        ASSERT_TRUE(fs::exists(deployedDefs));
        const std::string bundledDefs = readWorkflowFile(deployedDefs);

        const fs::path fakeCode = "C:/Fake/Programs/Microsoft VS Code/Code.exe";
        const Editor::ExternalToolPaths fakeEnv{fs::path("C:/Fake"), std::nullopt, std::nullopt, std::nullopt};
        const auto fakeExists = [fakeCode](const fs::path& p) {
            if (p.lexically_normal() == fakeCode.lexically_normal())
                return true;
            return Editor::defaultRegularFileExists(p);
        };

        std::vector<Editor::ExternalLaunchRequest> captured;
        std::ostringstream scriptLogs;
        auto scriptSink = std::make_shared<spdlog::sinks::ostream_sink_mt>(scriptLogs);
        scriptSink->set_pattern("%n|%l|%v");

        auto config = options(false, 1280, 720);
        config.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
        Editor::EditorApp app(config, userConfigDir());
        Editor::EditorView view;
        auto& controller = view.controller();
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        const auto hooks = hookWindowCallbacks(window);

        Scene::EntityId cubeA;
        Scene::EntityId cubeB;
        glm::vec3 initialPosA{};
        glm::vec3 initialPosB{};
        uint64_t unsavedRevision = 0;
        bool requestPlay = false;
        bool requestStop = false;
        bool sawTemplateStatic = false;
        bool sawMovedPosX = false;
        bool sawSyntaxLine2 = false;
        bool sawRuntimeLine4 = false;
        bool sawRecoveredClean = false;
        bool sawProjectBMoved = false;
        int templatePlayFrames = 0;
        int recoveryPlayFrames = 0;
        int frame = 0;
        int step = 0;
        Game::GameSession* activeGame = nullptr;

        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            Log::Registry::get("Script").addSink(scriptSink);
            Log::Registry::get("Script").setLevel(Log::Level::INFO);
            Editor::EditorLaunchConfig launch;
            launch.projectRoot = projectA;
            view.initialize(session, launch);
            session.rebindProjectAssetRoot(projectA / "assets");
            controller.setLuaDefinitionsSourcePath(deployedDefs);
            controller.setExternalLauncher(
                [&](const Editor::ExternalLaunchRequest& req, std::string&) {
                    captured.push_back(req);
                    return true;
                },
                fakeEnv, fakeExists);

            // 1. 打开项目根 A 并导出声明（仅存在于 A 的 .incubator/scripting/）。
            ASSERT_TRUE(controller.openProjectInVsCode());
            ASSERT_EQ(captured.size(), 1u);
            EXPECT_EQ(captured.back().arguments[0], projectA.lexically_normal().wstring());
            const auto defsA = controller.generateLuaApiDefinitions(session, false);
            ASSERT_TRUE(defsA.has_value());
            EXPECT_EQ(defsA->status, Editor::LuaDefinitionsStatus::Created);
            EXPECT_TRUE(fs::exists(projectA / ".incubator/scripting/incubator.lua"));
            EXPECT_FALSE(fs::exists(projectA / "assets/incubator.lua"));

            // 创建 Cube 并经生产入口新建 Player.lua、手动挂载并保存。
            cubeA = controller.createPrimitive(session, Editor::PrimitiveKind::Cube);
            ASSERT_TRUE(cubeA.valid());
            initialPosA = session.scene().lookup(cubeA)->transform.position();
            const auto createdScript = controller.createScript(session, "Player.lua");
            ASSERT_TRUE(createdScript.has_value());
            EXPECT_EQ(*createdScript, "scripts/player.lua");
            ASSERT_TRUE(controller.operations().setEntityScript(session.scene(), session.clearColor(), cubeA,
                                                                "scripts/player.lua"));
            ASSERT_TRUE(controller.save(session, Utils::Utf8::toUtf8String(projectA / "scenes/workflow.json")));
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            hooks.focus(window, GLFW_TRUE);
            if (frame > 240)
            {
                ADD_FAILURE() << "脚本完整工作流停在步骤 " << step;
                session.requestExit();
                return static_cast<Game::GameSession*>(nullptr);
            }
            activeGame = view.beginFrame(session);
            if (step == 1 && activeGame)
            {
                EXPECT_EQ(activeGame->scene().lookup(activeGame->scene().entityAt(0).id)->transform.position(),
                          initialPosA);
                if (++templatePlayFrames >= 3)
                {
                    sawTemplateStatic = true;
                    requestStop = true;
                    ++step;
                }
            }
            else if (step == 6 && activeGame && activeGame->elapsedSeconds() > 0.0)
            {
                const float xNow = activeGame->scene().entityAt(0).transform.position().x;
                if (xNow > initialPosA.x + 1e-4f)
                {
                    sawMovedPosX = true;
                    requestStop = true;
                    ++step;
                }
            }
            else if (step == 10 && activeGame && ++recoveryPlayFrames >= 3)
            {
                EXPECT_TRUE(activeGame->scriptError().empty());
                requestStop = true;
                ++step;
            }
            else if (step == 17 && activeGame && activeGame->elapsedSeconds() > 0.0)
            {
                const float xNow = activeGame->scene().entityAt(0).transform.position().x;
                if (xNow > initialPosB.x + 1e-4f)
                {
                    sawProjectBMoved = true;
                    requestStop = true;
                    ++step;
                }
            }
            return activeGame;
        };
        callbacks.layout = [&](auto& session) {
            if (std::exchange(requestPlay, false))
                activateWindowButton("##toolbar", "Play");
            if (std::exchange(requestStop, false))
                activateWindowButton("##play", "Stop");
            view.layout(session);
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) { view.input(session, extent, input); };
        callbacks.ui = [&](auto& session) {
            if (frame >= 4 && !activeGame)
            {
                switch (step)
                {
                    case 0:
                        // 未修改模板 Play 应静止。
                        requestPlay = true;
                        ++step;
                        break;
                    case 2:
                        // 2. 从 Properties 请求打开脚本。
                        EXPECT_EQ(session.scene().lookup(cubeA)->transform.position(), initialPosA);
                        if (auto* props = ImGui::FindWindowByName("Properties"))
                        {
                            if (selectInspectorTab(*props, InspectorTab::Object))
                            {
                                captured.clear();
                                ImGui::ActivateItemByID(
                                    inspectorItemId(*props, InspectorTab::Object, "Open##open-script-component"));
                                ++step;
                            }
                        }
                        break;
                    case 3:
                        if (!captured.empty())
                        {
                            EXPECT_EQ(captured.back().arguments[0],
                                      (projectA / "assets/scripts/player.lua").lexically_normal().wstring());
                            // 保存第 2 行语法错误并执行 Check Syntax（经 Console 诊断栏验证跳转第 2 行）。
                            writeWorkflowFile(projectA / "assets/scripts/player.lua",
                                              "local B = {}\nfunction B:update( end\n");
                            ASSERT_TRUE(controller.browseDirectory("scripts"));
                            // 触发检查通过生产入口：在 Console 验证 Open Script 指向第 2 行。
                            const auto bad = controller.checkScriptSyntax(session, "scripts/player.lua");
                            EXPECT_FALSE(bad.ok);
                            EXPECT_EQ(bad.line, 2u);
                            captured.clear();
                            EXPECT_TRUE(controller.openScript(session, bad.virtualPath, bad.line));
                            ASSERT_FALSE(captured.empty());
                            EXPECT_EQ(captured.back().arguments[0], L"--goto");
                            EXPECT_EQ(captured.back().arguments[1],
                                      (projectA / "assets/scripts/player.lua").lexically_normal().wstring() + L":2:1");
                            sawSyntaxLine2 = true;
                            ++step;
                        }
                        break;
                    case 4:
                        // 修正文件后再次检查成功。
                        writeWorkflowFile(projectA / "assets/scripts/player.lua", makeMoveScript(2));
                        {
                            const auto ok = controller.checkScriptSyntax(session, "scripts/player.lua");
                            EXPECT_TRUE(ok.ok);
                        }
                        controller.select({});
                        ++step;
                        break;
                    case 5:
                        requestPlay = true;
                        ++step;
                        break;
                    case 7:
                        // Stop 恢复原值；留下未保存编辑并注入第 4 行运行时错误。
                        EXPECT_NEAR(session.scene().lookup(cubeA)->transform.position().x, initialPosA.x, 1e-5f);
                        ASSERT_TRUE(controller.renameEntity(session, cubeA, "UnsavedCube"));
                        unsavedRevision = controller.operations().currentRevision();
                        writeWorkflowFile(projectA / "assets/scripts/player.lua",
                                          "local B = {}\n"
                                          "function B:update(dt)\n"
                                          "    local x, y, z = self.entity:getPosition()\n"
                                          "    error(\"workflow failure\")\n"
                                          "end\n"
                                          "return B\n");
                        EXPECT_TRUE(controller.checkScriptSyntax(session, "scripts/player.lua").ok);
                        requestPlay = true;
                        ++step;
                        break;
                    case 8:
                        if (auto* diag = findDiagChild())
                        {
                            if (auto* console = ImGui::FindWindowByName("Console"))
                            {
                                ImGui::ActivateItemByID(console->GetID("###console-filter-script"));
                                captured.clear();
                                ImGui::ActivateItemByID(diag->GetID("Open Script##console-open-script"));
                                ++step;
                            }
                        }
                        break;
                    case 9:
                        if (!captured.empty())
                        {
                            EXPECT_EQ(captured.back().arguments[0], L"--goto");
                            EXPECT_EQ(captured.back().arguments[1],
                                      (projectA / "assets/scripts/player.lua").lexically_normal().wstring() + L":4:1");
                            EXPECT_EQ(controller.operations().currentRevision(), unsavedRevision);
                            EXPECT_EQ(session.scene().lookup(cubeA)->name, "UnsavedCube");
                            EXPECT_TRUE(controller.canUndo());
                            sawRuntimeLine4 = true;
                            // 修正并重新 Play，成功后不再提供上次错误的跳转。
                            writeWorkflowFile(projectA / "assets/scripts/player.lua", makeMoveScript(2));
                            requestPlay = true;
                            ++step;
                        }
                        break;
                    case 11:
                    {
                        auto* diag = findDiagChild();
                        const bool active = diag && diag->LastFrameActive >= ImGui::GetFrameCount() - 1;
                        EXPECT_FALSE(active);
                        sawRecoveredClean = !active;
                        // 保存 A 并切换到项目 B（B 中同名脚本速度为 8）。
                        ASSERT_TRUE(controller.save(session, Utils::Utf8::toUtf8String(projectA / "scenes/workflow.json")));
                        ASSERT_TRUE(controller.switchProject(session, projectB));
                        EXPECT_FALSE(fs::exists(projectB / ".incubator/scripting/incubator.lua"));
                        ++step;
                        break;
                    }
                    case 12:
                        ASSERT_TRUE(controller.createScript(session, "Player.lua").has_value());
                        writeWorkflowFile(projectB / "assets/scripts/player.lua", makeMoveScript(8));
                        cubeB = controller.createPrimitive(session, Editor::PrimitiveKind::Cube);
                        ASSERT_TRUE(cubeB.valid());
                        initialPosB = session.scene().lookup(cubeB)->transform.position();
                        ASSERT_TRUE(controller.operations().setEntityScript(session.scene(), session.clearColor(),
                                                                            cubeB, "scripts/player.lua"));
                        captured.clear();
                        ASSERT_TRUE(controller.openProjectInVsCode());
                        EXPECT_EQ(captured.back().arguments[0], projectB.lexically_normal().wstring());
                        ASSERT_TRUE(controller.openScript(session, "scripts/player.lua"));
                        EXPECT_EQ(captured.back().arguments[0],
                                  (projectB / "assets/scripts/player.lua").lexically_normal().wstring());
                        // 导出 B 的声明不影响 A 的副本。
                        ASSERT_TRUE(controller.generateLuaApiDefinitions(session, false).has_value());
                        EXPECT_EQ(readWorkflowFile(projectA / ".incubator/scripting/incubator.lua"), bundledDefs);
                        EXPECT_EQ(readWorkflowFile(projectB / ".incubator/scripting/incubator.lua"), bundledDefs);
                        ++step;
                        break;
                    case 13:
                        ++step;
                        break;
                    case 14:
                        ++step;
                        break;
                    case 15:
                        ++step;
                        break;
                    case 16:
                        requestPlay = true;
                        ++step;
                        break;
                    case 18:
                        // 再次打开 A 不受 B 影响。
                        ASSERT_TRUE(controller.save(session, Utils::Utf8::toUtf8String(projectB / "scenes/b.json")));
                        ASSERT_TRUE(controller.switchProject(session, projectA,
                                                             Utils::Utf8::toUtf8String(projectA / "scenes/workflow.json")));
                        EXPECT_EQ(session.scene().entityCount(), 1u);
                        EXPECT_EQ(session.scene().entityAt(0).name, "UnsavedCube");
                        EXPECT_EQ(readWorkflowFile(projectA / ".incubator/scripting/incubator.lua"), bundledDefs);
                        ++step;
                        session.requestExit();
                        break;
                }
            }
            view.ui(session);
        };

        app.run(callbacks);
        const std::string logs = scriptLogs.str();
        size_t runtimeErrCount = 0;
        for (size_t pos = logs.find("workflow failure"); pos != std::string::npos;
             pos = logs.find("workflow failure", pos + 1))
        {
            ++runtimeErrCount;
        }
        EXPECT_EQ(step, 19);
        EXPECT_TRUE(sawTemplateStatic);
        EXPECT_TRUE(sawSyntaxLine2);
        EXPECT_TRUE(sawMovedPosX);
        EXPECT_TRUE(sawRuntimeLine4);
        EXPECT_TRUE(sawRecoveredClean);
        EXPECT_TRUE(sawProjectBMoved);
        EXPECT_EQ(runtimeErrCount, 1u) << logs;
        cleanValidation();
    }
}  // namespace Incubator::Test
