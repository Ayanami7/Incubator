#include "editor_test_fixture.h"

#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "app/editor/assets/editor_script_creation.h"

namespace Incubator::Test
{
    namespace
    {
        std::string readScriptFile(const fs::path& file)
        {
            std::ifstream in(file, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }

        void focusAndSelectAllInput(const char* windowName, const char* widgetLabel)
        {
            auto* window = ImGui::FindWindowByName(windowName);
            ASSERT_NE(window, nullptr) << windowName;
            const ImGuiID id = window->GetID(widgetLabel);
            ImGui::ActivateItemByID(id);
        }

        void sendClearText()
        {
            auto& io = ImGui::GetIO();
            io.AddKeyEvent(ImGuiKey_Backspace, true);
            io.AddKeyEvent(ImGuiKey_Backspace, false);
        }

        void sendTypeText(const char* value)
        {
            ImGui::GetIO().AddInputCharactersUTF8(value);
        }

        bool isWindowActiveThisFrame(const char* name)
        {
            auto* win = ImGui::FindWindowByName(name);
            return win && win->Active && win->LastFrameActive >= ImGui::GetFrameCount() - 1;
        }
    }  // namespace

    class EditorScriptCreationTest : public EditorAppTest
    {};

    TEST_F(EditorScriptCreationTest, DisablesNewScriptWithoutActiveProject)
    {
        Editor::EditorApp app(options(false, 1280, 720), userConfigDir());
        Editor::EditorView view;
        int frame = 0;
        bool sawDisabled = false;
        app.run({[&](auto& session) {
                     view.initialize(session, "");
                     ASSERT_FALSE(view.controller().projectRoot().has_value());
                 },
                 {},
                 [&](auto& session) {
                     ++frame;
                     if (frame > 25)
                     {
                         ADD_FAILURE() << "等待 Assets 窗口超时";
                         session.requestExit();
                         return;
                     }
                     if (frame >= 5)
                     {
                         auto* assets = ImGui::FindWindowByName("Assets");
                         if (assets)
                         {
                             const ImGuiID buttonId = assets->GetID("New Script");
                             EXPECT_NE(buttonId, 0u);
                             EXPECT_FALSE(ImGui::IsPopupOpen("New Script"));
                             if (frame == 5)
                                 ImGui::ActivateItemByID(buttonId);
                             if (frame >= 8)
                             {
                                 EXPECT_FALSE(ImGui::IsPopupOpen("New Script"));
                                 sawDisabled = true;
                                 session.requestExit();
                             }
                         }
                     }
                     view.ui(session);
                 },
                 {},
                 [&](auto& session, auto extent, const auto& input) { view.input(session, extent, input); },
                 [&](auto& session) { view.layout(session); }});
        EXPECT_TRUE(sawDisabled);
        EXPECT_FALSE(fs::exists(sandbox_ / "assets/scripts"));
        cleanValidation();
    }

    TEST_F(EditorScriptCreationTest, CreatesFocusesCancelsRetriesAndRespectsPlayAndNarrowPanel)
    {
        Editor::EditorApp app(options(false, 1280, 720), userConfigDir());
        Editor::EditorView view;
        auto& controller = view.controller();
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        hookWindowCallbacks(window);

        Scene::EntityId actor;
        uint64_t initialRevision = 0;
        int frame = 0;
        int step = 0;
        bool sawPlayBlock = false;
        bool playAttemptedWhileModal = false;
        bool sawPlayingWithoutAssets = false;
        bool sawPausedWithoutAssets = false;
        bool narrowButtonsReachable = false;
        bool requestPlay = false;
        bool requestPause = false;
        bool requestStop = false;

        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            Editor::EditorLaunchConfig launch;
            launch.projectRoot = sandbox_;
            view.initialize(session, launch);
            actor = session.scene().createEntity(nullptr, Scene::Transform{}, true, "Player");
            ASSERT_TRUE(controller.browseDirectory("models/minimal_gltf"));
            controller.select({});
            initialRevision = controller.operations().currentRevision();
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            if (frame > 240)
            {
                ADD_FAILURE() << "新建脚本窗口流程停在步骤 " << step;
                session.requestExit();
                return static_cast<Game::GameSession*>(nullptr);
            }
            auto* game = view.beginFrame(session);
            if (std::exchange(playAttemptedWhileModal, false) && !game)
                sawPlayBlock = true;
            if (step >= 2 && step <= 14)
                EXPECT_EQ(game, nullptr) << "弹窗期间不得进入 Play，步骤 " << step;
            return game;
        };
        callbacks.layout = [&](auto& session) {
            if (std::exchange(requestPlay, false))
            {
                activateWindowButton("##toolbar", "Play");
                if (ImGui::IsPopupOpen("New Script"))
                    playAttemptedWhileModal = true;
            }
            if (std::exchange(requestPause, false))
                activateWindowButton("##play", "Pause");
            if (std::exchange(requestStop, false))
                activateWindowButton("##play", "Stop");
            view.layout(session);
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) { view.input(session, extent, input); };
        callbacks.ui = [&](auto& session) {
            if (frame >= 5)
            {
                switch (step)
                {
                    case 0:
                    {
                        auto* assets = ImGui::FindWindowByName("Assets");
                        ASSERT_NE(assets, nullptr);
                        // 设置非 All 筛选和无匹配搜索条件，验证创建后使新脚本可见并聚焦。
                        ImGui::ActivateItemByID(assets->GetID("###assets-filter-model"));
                        ++step;
                        break;
                    }
                    case 1:
                        focusAndSelectAllInput("Assets", "##asset-search");
                        ++step;
                        break;
                    case 2:
                        sendTypeText("nomatch");
                        ++step;
                        break;
                    case 3:
                    {
                        auto* assets = ImGui::FindWindowByName("Assets");
                        ASSERT_NE(assets, nullptr);
                        ImGui::ActivateItemByID(assets->GetID("New Script"));
                        ++step;
                        break;
                    }
                    case 4:
                        if (ImGui::IsPopupOpen("New Script") && ImGui::GetActiveID() != 0)
                        {
                            sendTypeText("CancelledScript");
                            requestPlay = true;
                            ++step;
                        }
                        break;
                    case 5:
                        ++step;
                        break;
                    case 6:
                        // 上一帧已尝试触发 Play（确认被阻塞），本帧取消弹窗且不写盘。
                        activateWindowButton("New Script", "Cancel");
                        ++step;
                        break;
                    case 7:
                        if (!ImGui::IsPopupOpen("New Script"))
                        {
                            EXPECT_FALSE(fs::exists(sandbox_ / "assets/scripts/cancelledscript.lua"));
                            auto* assets = ImGui::FindWindowByName("Assets");
                            ASSERT_NE(assets, nullptr);
                            ImGui::ActivateItemByID(assets->GetID("New Script"));
                            ++step;
                        }
                        break;
                    case 8:
                        if (ImGui::IsPopupOpen("New Script") && ImGui::GetActiveID() != 0)
                        {
                            sendTypeText("Hero.LUA");
                            ++step;
                        }
                        break;
                    case 9:
                        ++step;
                        break;
                    case 10:
                        activateWindowButton("New Script", "Create");
                        ++step;
                        break;
                    case 11:
                        if (!ImGui::IsPopupOpen("New Script"))
                        {
                            ASSERT_TRUE(fs::exists(sandbox_ / "assets/scripts/hero.lua"));
                            EXPECT_EQ(controller.assetDirectory(), "scripts");
                            EXPECT_EQ(controller.focusedAssetPath(), "scripts/hero.lua");
                            EXPECT_FALSE(controller.selected().valid());
                            EXPECT_FALSE(session.scene().lookup(actor)->script.has_value());
                            EXPECT_EQ(controller.operations().currentRevision(), initialRevision);
                            EXPECT_FALSE(controller.isDirty());
                            EXPECT_FALSE(controller.canUndo());
                            // 写入标记内容，以大小写重名重试，确认弹窗保持且旧文件原样保留。
                            std::ofstream out(sandbox_ / "assets/scripts/hero.lua", std::ios::binary | std::ios::trunc);
                            out << "-- original\nreturn {}\n";
                            out.close();
                            auto* assets = ImGui::FindWindowByName("Assets");
                            ASSERT_NE(assets, nullptr);
                            ImGui::ActivateItemByID(assets->GetID("New Script"));
                            ++step;
                        }
                        break;
                    case 12:
                        if (ImGui::IsPopupOpen("New Script") && ImGui::GetActiveID() != 0)
                        {
                            sendTypeText("HERO");
                            ++step;
                        }
                        break;
                    case 13:
                        ++step;
                        break;
                    case 14:
                        activateWindowButton("New Script", "Create");
                        ++step;
                        break;
                    case 15:
                        // 重名失败后弹窗保留且旧文件未被覆盖；重新聚焦输入框改为 Enemy 重试成功。
                        ASSERT_TRUE(ImGui::IsPopupOpen("New Script"));
                        EXPECT_EQ(readScriptFile(sandbox_ / "assets/scripts/hero.lua"), "-- original\nreturn {}\n");
                        focusAndSelectAllInput("New Script", "##new-script-name");
                        ++step;
                        break;
                    case 16:
                        if (ImGui::GetActiveID() != 0)
                        {
                            sendClearText();
                            ++step;
                        }
                        break;
                    case 17:
                        if (ImGui::GetActiveID() != 0)
                        {
                            sendTypeText("Enemy");
                            ++step;
                        }
                        break;
                    case 18:
                        // 空等一帧让 InputText 完整消费新增字符队列，再点击 Create。
                        ++step;
                        break;
                    case 19:
                        activateWindowButton("New Script", "Create");
                        ++step;
                        break;
                    case 20:
                        if (!ImGui::IsPopupOpen("New Script"))
                        {
                            EXPECT_TRUE(fs::exists(sandbox_ / "assets/scripts/enemy.lua"));
                            EXPECT_EQ(controller.focusedAssetPath(), "scripts/enemy.lua");
                            // 切换到窄面板并选中实体，验证 New Script 与 Attach Script 可达。
                            ImGui::SetWindowSize("Assets", {ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 18.0f});
                            controller.select(actor);
                            ++step;
                        }
                        break;
                    case 21:
                    {
                        auto* assets = ImGui::FindWindowByName("Assets");
                        ASSERT_NE(assets, nullptr);
                        const ImGuiID newScriptBtn = assets->GetID("New Script");
                        const ImGuiID attachBtn = assetRowAction(*assets, "scripts/enemy.lua", "Attach Script");
                        narrowButtonsReachable = (newScriptBtn != 0u && attachBtn != 0u);
                        ImGui::ActivateItemByID(attachBtn);
                        ++step;
                        break;
                    }
                    case 22:
                        if (!session.scene().lookup(actor)->script.has_value())
                            break;
                        EXPECT_EQ(session.scene().lookup(actor)->script->path, "scripts/enemy.lua");
                        EXPECT_TRUE(controller.canUndo());
                        ASSERT_TRUE(controller.undo(session));
                        EXPECT_FALSE(session.scene().lookup(actor)->script.has_value());
                        EXPECT_TRUE(fs::exists(sandbox_ / "assets/scripts/enemy.lua"));
                        EXPECT_FALSE(controller.canUndo());
                        ASSERT_TRUE(controller.redo(session));
                        requestPlay = true;
                        ++step;
                        break;
                    case 23:
                        if (isWindowActiveThisFrame("##play"))
                        {
                            EXPECT_FALSE(isWindowActiveThisFrame("Assets"));
                            sawPlayingWithoutAssets = true;
                            requestPause = true;
                            ++step;
                        }
                        break;
                    case 24:
                        if (isWindowActiveThisFrame("##play"))
                        {
                            EXPECT_FALSE(isWindowActiveThisFrame("Assets"));
                            sawPausedWithoutAssets = true;
                            requestStop = true;
                            ++step;
                        }
                        break;
                    case 25:
                        if (!isWindowActiveThisFrame("##play"))
                        {
                            ++step;
                            session.requestExit();
                        }
                        break;
                }
            }
            view.ui(session);
        };

        app.run(callbacks);
        EXPECT_EQ(step, 26);
        EXPECT_TRUE(sawPlayBlock);
        EXPECT_TRUE(sawPlayingWithoutAssets);
        EXPECT_TRUE(sawPausedWithoutAssets);
        EXPECT_TRUE(narrowButtonsReachable);
        cleanValidation();
    }
}  // namespace Incubator::Test
