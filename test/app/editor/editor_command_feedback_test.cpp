#include "editor_test_fixture.h"

namespace Incubator::Test
{
    class EditorCommandFeedbackTest : public EditorAppTest
    {};

    TEST_F(EditorCommandFeedbackTest, PaletteKeyboardSearchExecutesSaveAndShowsDismissibleToast)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        int step = 0;
        session.run({[&](auto& app) {
                         editor.initialize(app, "assets/scenes/mixed.json");
                         editor.controller().select(app, app.scene().entities().front().id);
                         EXPECT_TRUE(editor.controller().operations().rename(app.scene(), app.clearColor(), "Palette saved"));
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 50)
                         {
                             ADD_FAILURE() << "命令面板测试停在步骤 " << step;
                             app.requestExit();
                             return;
                         }
                         if (frame < 5)
                             return;
                         auto& io = ImGui::GetIO();
                         switch (step)
                         {
                             case 0:
                                 io.AddKeyEvent(ImGuiMod_Ctrl, true);
                                 io.AddKeyEvent(ImGuiKey_K, true);
                                 ++step;
                                 break;
                             case 1:
                                 io.AddKeyEvent(ImGuiKey_K, false);
                                 io.AddKeyEvent(ImGuiMod_Ctrl, false);
                                 ++step;
                                 break;
                             case 2:
                                 if (const auto* modal = ImGui::GetTopMostPopupModal();
                                     modal && std::string_view(modal->Name) == "Command Palette" && io.WantTextInput)
                                 {
                                     io.AddInputCharactersUTF8("save scene");
                                     ++step;
                                 }
                                 break;
                             case 3: io.AddKeyEvent(ImGuiKey_DownArrow, true); ++step; break;
                             case 4: io.AddKeyEvent(ImGuiKey_DownArrow, false); ++step; break;
                             case 5: io.AddKeyEvent(ImGuiKey_UpArrow, true); ++step; break;
                             case 6: io.AddKeyEvent(ImGuiKey_UpArrow, false); ++step; break;
                             case 7: io.AddKeyEvent(ImGuiKey_Enter, true); ++step; break;
                             case 8:
                                 io.AddKeyEvent(ImGuiKey_Enter, false);
                                 if (auto* toast = ImGui::FindWindowByName("##editor-toast-1"); toast && toast->Active)
                                 {
                                     EXPECT_FALSE(editor.controller().isDirty());
                                     EXPECT_EQ(editor.controller().fileAction(), Editor::FileAction::None);
                                     EXPECT_EQ(ImGui::GetTopMostPopupModal(), nullptr);
                                     EXPECT_FALSE(toast->Flags & ImGuiWindowFlags_NoMouseInputs);
                                     ImGui::ActivateItemByID(toast->GetID("###toast-close"));
                                     ++step;
                                 }
                                 break;
                             case 9:
                                 if (const auto* toast = ImGui::FindWindowByName("##editor-toast-1"); toast && toast->Active)
                                     break;
                                 ++step;
                                 app.requestExit();
                                 break;
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {},
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 10);
        cleanValidation();
    }

    TEST_F(EditorCommandFeedbackTest, UnsavedModalStaysCenteredAndEscapeCancels)
    {
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        Scene::EntityId entity;
        int frame = 0;
        int step = 0;
        session.run({[&](auto& app) {
                         editor.initialize(app, "");
                         entity = app.scene().createEntity();
                         editor.controller().select(app, entity);
                         EXPECT_TRUE(editor.controller().operations().rename(app.scene(), app.clearColor(), "Dirty"));
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 50)
                         {
                             ADD_FAILURE() << "模态框测试停在步骤 " << step;
                             app.requestExit();
                             return;
                         }
                         if (frame < 5)
                             return;
                         if (step == 0)
                         {
                             editor.controller().requestNew(app);
                             ++step;
                         }
                         else if (step == 1)
                         {
                             const auto* modal = ImGui::GetTopMostPopupModal();
                             if (!modal || modal->Hidden || modal->Appearing)
                                 return;
                             EXPECT_STREQ(modal->Name, "Unsaved changes");
                             const auto expected = ImGui::GetMainViewport()->GetWorkCenter();
                             const auto center = modal->Rect().GetCenter();
                             EXPECT_NEAR(center.x, expected.x, 2.0f);
                             EXPECT_NEAR(center.y, expected.y, 2.0f);
                             ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
                             ++step;
                         }
                         else
                         {
                             ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
                             EXPECT_EQ(editor.controller().pendingAction(), Editor::PendingAction::None);
                             EXPECT_TRUE(editor.controller().isDirty());
                             EXPECT_NE(app.scene().find(entity), nullptr);
                             EXPECT_EQ(ImGui::GetTopMostPopupModal(), nullptr);
                             ++step;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {},
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 3);
        cleanValidation();
    }
}  // namespace Incubator::Test
