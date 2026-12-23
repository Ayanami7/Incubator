#include "editor_test_fixture.h"

#include <fstream>
#include <iterator>
#include <string>

#include "app/editor/assets/editor_lua_definitions.h"

namespace Incubator::Test
{
    namespace
    {
        std::string readDefFile(const fs::path& file)
        {
            std::ifstream in(file, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }

        void writeDefFile(const fs::path& file, std::string_view text)
        {
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
    }  // namespace

    class EditorLuaDefinitionsTest : public EditorAppTest
    {};

    TEST_F(EditorLuaDefinitionsTest, OverwriteModalBlocksPlayCancelsAndReplacesOnConfirm)
    {
        const fs::path deployedSource = appDir_ / "editor_resources" / "incubator.lua";
        ASSERT_TRUE(fs::exists(deployedSource));
        const std::string bundled = readDefFile(deployedSource);

        const fs::path projectRoot = sandbox_ / "lua_defs_proj";
        fs::create_directories(projectRoot / "assets");
        const fs::path targetFile = projectRoot / ".incubator/scripting/incubator.lua";
        constexpr std::string_view kOld = "-- user modified definitions\n";
        writeDefFile(targetFile, kOld);

        Editor::EditorApp app(options(false, 1280, 720), userConfigDir());
        Editor::EditorView view;
        auto& controller = view.controller();
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        const auto hooks = hookWindowCallbacks(window);

        int frame = 0;
        int step = 0;
        bool sawPlayBlocked = false;
        bool playAttempted = false;
        bool requestPlay = false;

        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            Editor::EditorLaunchConfig launch;
            launch.projectRoot = projectRoot;
            view.initialize(session, launch);
            controller.setLuaDefinitionsSourcePath(deployedSource);
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            hooks.focus(window, GLFW_TRUE);
            if (frame > 160)
            {
                ADD_FAILURE() << "Lua 声明确认弹窗测试停在步骤 " << step;
                session.requestExit();
                return static_cast<Game::GameSession*>(nullptr);
            }
            auto* game = view.beginFrame(session);
            if (std::exchange(playAttempted, false) && !game)
                sawPlayBlocked = true;
            if (step >= 1 && step <= 11)
                EXPECT_EQ(game, nullptr);
            return game;
        };
        callbacks.layout = [&](auto& session) {
            if (std::exchange(requestPlay, false))
            {
                activateWindowButton("##toolbar", "Play");
                if (ImGui::IsPopupOpen("Overwrite Lua API Definitions"))
                    playAttempted = true;
            }
            view.layout(session);
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) { view.input(session, extent, input); };
        callbacks.ui = [&](auto& session) {
            if (frame >= 5)
            {
                switch (step)
                {
                    case 0:
                        // 通过 Command Palette 触发同名命令，弹出覆盖确认框。
                        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
                        ImGui::GetIO().AddKeyEvent(ImGuiKey_K, true);
                        ImGui::GetIO().AddKeyEvent(ImGuiKey_K, false);
                        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
                        ++step;
                        break;
                    case 1:
                        if (ImGui::IsPopupOpen("Command Palette"))
                        {
                            ImGui::GetIO().AddInputCharactersUTF8("Generate Lua API Definitions");
                            ++step;
                        }
                        break;
                    case 2:
                        ++step;
                        break;
                    case 3:
                        if (ImGui::IsPopupOpen("Command Palette"))
                        {
                            ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
                            ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
                            ++step;
                        }
                        break;
                    case 4:
                        if (ImGui::IsPopupOpen("Overwrite Lua API Definitions"))
                        {
                            requestPlay = true;
                            ++step;
                        }
                        break;
                    case 5:
                        activateWindowButton("Overwrite Lua API Definitions", "Cancel");
                        ++step;
                        break;
                    case 6:
                        if (!ImGui::IsPopupOpen("Overwrite Lua API Definitions"))
                        {
                            EXPECT_EQ(readDefFile(targetFile), kOld);
                            // 再次触发并确认 Replace。
                            ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
                            ImGui::GetIO().AddKeyEvent(ImGuiKey_K, true);
                            ImGui::GetIO().AddKeyEvent(ImGuiKey_K, false);
                            ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
                            ++step;
                        }
                        break;
                    case 7:
                        if (ImGui::IsPopupOpen("Command Palette"))
                        {
                            ImGui::GetIO().AddInputCharactersUTF8("Generate Lua API Definitions");
                            ++step;
                        }
                        break;
                    case 8:
                        ++step;
                        break;
                    case 9:
                        if (ImGui::IsPopupOpen("Command Palette"))
                        {
                            ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
                            ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
                            ++step;
                        }
                        break;
                    case 10:
                        if (ImGui::IsPopupOpen("Overwrite Lua API Definitions"))
                        {
                            activateWindowButton("Overwrite Lua API Definitions", "Replace");
                            ++step;
                        }
                        break;
                    case 11:
                        if (!ImGui::IsPopupOpen("Overwrite Lua API Definitions"))
                        {
                            EXPECT_EQ(readDefFile(targetFile), bundled);
                            ++step;
                            session.requestExit();
                        }
                        break;
                }
            }
            view.ui(session);
        };

        app.run(callbacks);
        EXPECT_EQ(step, 12);
        EXPECT_TRUE(sawPlayBlocked);
        cleanValidation();
    }
}  // namespace Incubator::Test
