#include "editor_test_fixture.h"

#include <fstream>
#include <string>
#include <vector>

#include "app/editor/assets/editor_script_creation.h"
#include "app/editor/assets/editor_script_navigation.h"

namespace Incubator::Test
{
    namespace
    {
        void writeProjectScript(const fs::path& projectRoot, const char* relPath, std::string_view content)
        {
            const fs::path file = projectRoot / "assets" / relPath;
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
        }

        ImGuiWindow* findConsoleDiagnosticChild()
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
    }  // namespace

    class EditorScriptNavigationTest : public EditorAppTest
    {};

    TEST_F(EditorScriptNavigationTest, ConsoleNavigationScriptFilterProjectSwitchAndNoSpuriousMounts)
    {
        const fs::path projectA = sandbox_ / "proj_a";
        const fs::path projectB = sandbox_ / "proj_b";
        fs::create_directories(projectA / "scenes");
        fs::create_directories(projectB / "scenes");
        writeProjectScript(projectA, "scripts/player.lua",
                           "local B = {}\n"
                           "function B:start()\n"
                           "    print('scripts/fake.lua:99: pretend')\n"
                           "end\n"
                           "function B:update(dt)\n"
                           "    error('proj_a failure')\n"
                           "end\n"
                           "return B\n");
        writeProjectScript(projectB, "scripts/player.lua", Editor::DEFAULT_SCRIPT_TEMPLATE);

        Editor::EditorApp app(options(false, 1280, 720), userConfigDir());
        Editor::EditorView view;
        auto& controller = view.controller();
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        const auto hooks = hookWindowCallbacks(window);

        std::vector<Editor::ExternalLaunchRequest> captured;
        const fs::path fakeCode = "C:/Fake/Programs/Microsoft VS Code/Code.exe";
        const Editor::ExternalToolPaths fakeEnv{fs::path("C:/Fake"), std::nullopt, std::nullopt, std::nullopt};
        const auto fakeExists = [fakeCode](const fs::path& p) {
            if (p.lexically_normal() == fakeCode.lexically_normal())
                return true;
            return Editor::defaultRegularFileExists(p);
        };

        Scene::EntityId actor;
        uint64_t savedRevision = 0;
        int frame = 0;
        int step = 0;
        bool requestPlay = false;
        bool sawConsoleOpenRequest = false;
        bool sawDiagnosticClearedAfterSwitch = false;
        int scriptErrorLogCount = 0;
        auto logSink = std::make_shared<spdlog::sinks::ostream_sink_mt>(renderLog_);
        std::ostringstream scriptLogStream;
        auto scriptSink = std::make_shared<spdlog::sinks::ostream_sink_mt>(scriptLogStream);
        scriptSink->set_pattern("%n|%l|%v");

        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            Log::Registry::get("Script").addSink(scriptSink);
            Log::Registry::get("Script").setLevel(Log::Level::INFO);
            Editor::EditorLaunchConfig launch;
            launch.projectRoot = projectA;
            view.initialize(session, launch);
            session.rebindProjectAssetRoot(projectA / "assets");
            controller.setExternalLauncher(
                [&](const Editor::ExternalLaunchRequest& req, std::string&) {
                    captured.push_back(req);
                    return true;
                },
                fakeEnv, fakeExists);
            ASSERT_TRUE(controller.browseDirectory("scripts"));
            actor = session.scene().createEntity(nullptr, Scene::Transform{}, true, "Hero");
            ASSERT_TRUE(session.scene().setScriptComponent(actor, "scripts/player.lua"));
            ASSERT_TRUE(controller.renameEntity(session, actor, "UnsavedHero"));
            controller.select(actor);
            savedRevision = controller.operations().currentRevision();
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            hooks.focus(window, GLFW_TRUE);
            if (frame > 200)
            {
                ADD_FAILURE() << "脚本导航窗口测试停在步骤 " << step;
                session.requestExit();
                return static_cast<Game::GameSession*>(nullptr);
            }
            return view.beginFrame(session);
        };
        callbacks.layout = [&](auto& session) {
            if (std::exchange(requestPlay, false))
                activateWindowButton("##toolbar", "Play");
            view.layout(session);
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) { view.input(session, extent, input); };
        callbacks.ui = [&](auto& session) {
            if (frame >= 5)
            {
                switch (step)
                {
                    case 0:
                        // 在 Properties 打开脚本。
                        if (auto* props = ImGui::FindWindowByName("Properties"))
                        {
                            if (selectInspectorTab(*props, InspectorTab::Object))
                            {
                                ImGui::ActivateItemByID(
                                    inspectorItemId(*props, InspectorTab::Object, "Open##open-script-component"));
                                ++step;
                            }
                        }
                        break;
                    case 1:
                        if (!captured.empty())
                        {
                            EXPECT_EQ(captured.back().arguments[0],
                                      (projectA / "assets/scripts/player.lua").lexically_normal().wstring());
                            // 验证命令触发项目打开仍指向项目根 A，而非 scripts 目录。
                            EXPECT_TRUE(controller.openProjectInVsCode());
                            EXPECT_EQ(captured.back().arguments[0], projectA.lexically_normal().wstring());
                            // 触发 Play 运行报错（第 6 行 error），验证 print 伪路径不影响诊断导航。
                            requestPlay = true;
                            ++step;
                        }
                        break;
                    case 2:
                        if (frame >= 15 && !ImGui::IsAnyMouseDown())
                        {
                            if (auto* console = ImGui::FindWindowByName("Console"))
                            {
                                if (auto* diagChild = findConsoleDiagnosticChild())
                                {
                                    // 即使打开 Script 筛选，顶部导航条仍然可用且指向第 6 行。
                                    ImGui::ActivateItemByID(console->GetID("###console-filter-script"));
                                    captured.clear();
                                    ImGui::ActivateItemByID(diagChild->GetID("Open Script##console-open-script"));
                                    ++step;
                                }
                            }
                        }
                        break;
                    case 3:
                        if (!captured.empty())
                        {
                            EXPECT_EQ(captured.back().arguments[0], L"--goto");
                            EXPECT_EQ(captured.back().arguments[1],
                                      (projectA / "assets/scripts/player.lua").lexically_normal().wstring() + L":6:1");
                            sawConsoleOpenRequest = true;
                            // 验证未保存编辑、选择与历史保留。
                            EXPECT_EQ(controller.operations().currentRevision(), savedRevision);
                            EXPECT_EQ(controller.selected(), actor);
                            EXPECT_EQ(session.scene().entityAt(0).name, "UnsavedHero");
                            // 切换到同名脚本项目 B，旧诊断导航必须清除。
                            ASSERT_TRUE(controller.switchProject(session, projectB));
                            ++step;
                        }
                        break;
                    case 4:
                        if (auto* console = ImGui::FindWindowByName("Console"))
                        {
                            (void)console;
                            ++step;
                        }
                        break;
                    case 5:
                    {
                        auto* diagChild = findConsoleDiagnosticChild();
                        const bool active = diagChild && diagChild->LastFrameActive >= ImGui::GetFrameCount() - 1;
                        EXPECT_FALSE(active);
                        sawDiagnosticClearedAfterSwitch = !active;
                        EXPECT_TRUE(controller.openProjectInVsCode());
                        EXPECT_EQ(captured.back().arguments[0], projectB.lexically_normal().wstring());
                        ++step;
                        session.requestExit();
                        break;
                    }
                }
            }
            view.ui(session);
        };

        // 统计 error 日志条数确保只记录一次。
        app.run(callbacks);
        const std::string scriptLogs = scriptLogStream.str();
        for (size_t pos = scriptLogs.find("proj_a failure"); pos != std::string::npos;
             pos = scriptLogs.find("proj_a failure", pos + 1))
        {
            ++scriptErrorLogCount;
        }
        EXPECT_EQ(step, 6);
        EXPECT_TRUE(sawConsoleOpenRequest);
        EXPECT_TRUE(sawDiagnosticClearedAfterSwitch);
        EXPECT_EQ(scriptErrorLogCount, 1) << scriptLogs;
        cleanValidation();
    }
}  // namespace Incubator::Test
