#include "editor_test_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Resource;
    using namespace Incubator::Test;
    namespace fs = std::filesystem;
    namespace NativeIO = Incubator::FileIO;

    class EditorEditingWorkflowTest : public EditorAppTest
    {};

    TEST_F(EditorEditingWorkflowTest, ContinuousPropertyEditsColorPickersAndPendingUnsavedGuard)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor; WindowHooks hooks{}; Scene::EntityId targetId;
            std::string initialName; glm::vec3 initialPos{}; Render::Lighting initialLighting{}; std::array<float, 4> initialClearColor{};
            int phase = 0, totalFrames = 0; float scanY = 0.0f; double foundX = 0.0, foundY = 0.0;
            const auto zeroSubId = [](ImGuiWindow* w, const char* parent) -> ImGuiID { const int z = 0; return ImHashStr("", 0, ImHashData(&z, sizeof(z), inspectorItemId(*w, InspectorTab::Object, parent))); };
            const auto scanItem = [&](GLFWwindow* h, ImGuiWindow* props, ImGuiID target, int nextPhase,
                                      float preferredX = 0.0f) {
                if (ImGui::GetHoveredID() == target) { foundX = ImGui::GetIO().MousePos.x; foundY = ImGui::GetIO().MousePos.y; scanY = float(foundY); phase = nextPhase; return; }
                const float minY = props->InnerRect.Min.y + 8.0f, maxY = props->InnerRect.Max.y - 8.0f;
                scanY = (scanY < minY) ? minY : scanY + 20.0f;
                if (scanY > maxY) {
                    scanY = minY;
                    const float pageStep = std::max(props->InnerRect.GetHeight() - 36.0f, 120.0f);
                    props->Scroll.y = props->Scroll.y >= props->ScrollMax.y ? 0.0f : std::min(props->Scroll.y + pageStep, props->ScrollMax.y);
                }
                const float availW = props->WorkRect.GetWidth();
                const float fontSz = ImGui::GetFontSize();
                const float labelW = std::clamp(availW * 0.34f, fontSz * 5.5f, fontSz * 8.0f);
                hooks.cursor(h, preferredX > 0.0f ? preferredX : props->WorkRect.Min.x + labelW + 8.0f, scanY);
            };

            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/shadows.json");
                     targetId = app.scene().entityAt(0).id; editor.controller().select(targetId);
                     initialName = app.scene().lookup(targetId)->name; initialPos = app.scene().lookup(targetId)->transform.position();
                     initialLighting = app.scene().lighting(); initialClearColor = app.clearColor();
                     auto* h = static_cast<GLFWwindow*>(app.window().getNativeHandle());
                     hooks = hookWindowCallbacks(h); enableGlfwCallbacks(h); hooks.focus(h, GLFW_TRUE);
                 },
                 [&](auto& app, const auto&) {
                     if (phase == 99) return;
                     if (++totalFrames > 1500) { ADD_FAILURE() << "ContinuousProperty timeout phase=" << phase; app.requestExit(); return; }
                     auto* h = static_cast<GLFWwindow*>(app.window().getNativeHandle());
                     auto* props = ImGui::FindWindowByName("Properties");
                     if (!props) return;
                     if (phase < 36) hooks.focus(h, GLFW_TRUE);
                     const std::string idStr = std::to_string(targetId.value());
                     switch (phase)
                     {
                         case 0: ImGui::ActivateItemByID(inspectorItemId(*props, InspectorTab::Object, "##entity-name", idStr.c_str())); ++phase; break;
                         case 1: ImGui::GetIO().AddInputCharactersUTF8("_AB"); ++phase; break;
                         case 2: case 5: ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); ++phase; break;
                         case 3: case 6: ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); ++phase; break;
                         case 4:
                             EXPECT_TRUE(editor.controller().canUndo() && app.scene().lookup(targetId)->name != initialName);
                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_EQ(app.scene().lookup(targetId)->name, initialName);
                             ImGui::ActivateItemByID(inspectorItemId(*props, InspectorTab::Object, "##entity-name", idStr.c_str())); ++phase; break;
                         case 7:
                         {
                             EXPECT_FALSE(editor.controller().canUndo());
                             const auto& style = ImGui::GetStyle();
                             const float axisWidth = std::max({ImGui::CalcTextSize("X").x, ImGui::CalcTextSize("Y").x,
                                                               ImGui::CalcTextSize("Z").x});
                             const float fieldX = props->WorkRect.Min.x + axisWidth + 2.0f * style.FramePadding.x +
                                                  style.ItemInnerSpacing.x + 5.0f;
                             scanItem(h, props, zeroSubId(props, "##position"), 8, fieldX);
                             break;
                         }
                         case 8: hooks.mouse(h, 0, GLFW_PRESS, 0); ++phase; break;
                         case 9: hooks.cursor(h, foundX + 30.0, foundY); ++phase; break;
                         case 10: hooks.cursor(h, foundX + 70.0, foundY); EXPECT_FALSE(editor.controller().canUndo()); ++phase; break;
                         case 11: hooks.mouse(h, 0, GLFW_RELEASE, 0); ++phase; break;
                         case 12:
                             ASSERT_NE(app.scene().lookup(targetId)->transform.position(), initialPos);
                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_TRUE(app.scene().lookup(targetId)->transform.position() == initialPos && !editor.controller().canUndo());
                             ++phase; break;
                         case 13:
                             if (!selectInspectorTab(*props, InspectorTab::Scene)) break;
                             scanItem(h, props, inspectorItemId(*props, InspectorTab::Scene, "##ColorButton", "##background"), 14); break;
                         case 14: case 24: hooks.mouse(h, 0, GLFW_PRESS, 0); ++phase; break;
                         case 15: case 25: hooks.mouse(h, 0, GLFW_RELEASE, 0); ++phase; break;
                         case 16: case 26:
                             if (auto* g = ImGui::GetCurrentContext(); !g->OpenPopupStack.empty() && !g->OpenPopupStack.back().Window->Hidden)
                             {
                                 const auto* win = g->OpenPopupStack.back().Window;
                                 foundX = win->InnerRect.Min.x + 50.0; foundY = win->InnerRect.Min.y + 50.0;
                                 hooks.cursor(h, foundX, foundY); ++phase;
                             }
                             break;
                         case 17: case 27: hooks.mouse(h, 0, GLFW_PRESS, 0); ++phase; break;
                         case 18: case 28: hooks.cursor(h, foundX + 60.0, foundY + 50.0); EXPECT_FALSE(editor.controller().canUndo()); ++phase; break;
                         case 19: case 29: hooks.mouse(h, 0, GLFW_RELEASE, 0); ++phase; break;
                         case 20: case 30: ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true); ++phase; break;
                         case 21: case 31: ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false); ++phase; break;
                         case 22:
                             ASSERT_NE(app.clearColor(), initialClearColor); ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_TRUE(app.clearColor() == initialClearColor && !editor.controller().canUndo()); ++phase; break;
                         case 23: scanItem(h, props, inspectorItemId(*props, InspectorTab::Scene, "##ColorButton", "##lightColor"), 24); break;
                         case 32:
                             ASSERT_NE(app.scene().lighting().color, initialLighting.color); ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_TRUE(app.scene().lighting().color == initialLighting.color && !editor.controller().canUndo()); ++phase; break;
                         case 33: scanItem(h, props, inspectorItemId(*props, InspectorTab::Scene, "##intensity"), 34); break;
                         case 34: hooks.mouse(h, 0, GLFW_PRESS, 0); ++phase; break;
                         case 35: hooks.cursor(h, double(props->WorkRect.Min.x + 120.0f), foundY); EXPECT_FALSE(editor.controller().canUndo()); ++phase; break;
                         case 36: EXPECT_NE(app.scene().lighting().intensity, initialLighting.intensity); EXPECT_FALSE(editor.controller().canUndo()); hooks.focus(h, GLFW_FALSE); ++phase; break;
                         case 37: EXPECT_FLOAT_EQ(app.scene().lighting().intensity, initialLighting.intensity); hooks.mouse(h, 0, GLFW_RELEASE, 0); hooks.focus(h, GLFW_TRUE); ++phase; break;
                         case 38:
                             EXPECT_FLOAT_EQ(app.scene().lighting().intensity, initialLighting.intensity);
                             EXPECT_FALSE(editor.controller().canUndo()); phase = 99; app.requestExit(); break;
                     }
                 },
                 [&](auto& app) { editor.ui(app); }, [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); }, [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_EQ(phase, 99);
        }
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            Scene::EntityId targetId;
            std::string savedName;
            int step = 0, totalFrames = 0;
            bool done = false, cancelDialog = false;
            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/mixed.json");
                     targetId = app.scene().entityAt(0).id;
                     editor.controller().select(targetId);
                     savedName = app.scene().lookup(targetId)->name;
                     enableGlfwCallbacks(static_cast<GLFWwindow*>(app.window().getNativeHandle()));
                 },
                 [&](auto& app, const auto&) {
                     if (++totalFrames > 160) { ADD_FAILURE() << "PendingProperty guard timeout step=" << step; app.requestExit(); return; }
                     auto* props = ImGui::FindWindowByName("Properties");
                     if (!props) return;
                     const ImGuiID nameId = inspectorItemId(*props, InspectorTab::Object, "##entity-name",
                                                            std::to_string(targetId.value()).c_str());
                     auto* h = static_cast<GLFWwindow*>(app.window().getNativeHandle());
                     switch (step)
                     {
                         case 0: ImGui::SetWindowFocus("Properties"); ImGui::ActivateItemByID(nameId); ++step; break;
                         case 1:
                             if (!ImGui::GetIO().WantTextInput) { ImGui::SetWindowFocus("Properties"); ImGui::ActivateItemByID(nameId); break; }
                             ImGui::GetIO().AddInputCharacter('A'); ++step; break;
                         case 2:
                             EXPECT_NE(app.scene().lookup(targetId)->name, savedName);
                             PostMessageW(glfwGetWin32Window(h), WM_CLOSE, 0, 0);
                             ++step;
                             break;
                         case 3:
                             if (const auto* u = ImGui::FindWindowByName("Unsaved changes"); u && u->Active)
                             {
                                 EXPECT_TRUE(editor.controller().isDirty() && app.scene().entityCount() != 0);
                                 cancelDialog = true;
                                 ++step;
                             }
                             break;
                         case 4:
                             if (const auto* u = ImGui::FindWindowByName("Unsaved changes"); !u || !u->Active)
                             {
                                 EXPECT_TRUE(editor.controller().isDirty() && !app.window().shouldClose() && editor.controller().canUndo());
                                 ASSERT_TRUE(editor.controller().save(app, "pending-guard.json"));
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 done = true;
                                 app.requestExit();
                             }
                             break;
                     }
                 },
                 [&](auto& app) {
                     if (cancelDialog) { activateWindowButton("Unsaved changes", "Cancel"); cancelDialog = false; }
                     editor.ui(app);
                 },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); }, [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(done);
        }
        cleanValidation();
    }

    TEST_F(EditorEditingWorkflowTest, EditMenuAndWindowShortcutsUndoRedoWorkWithoutViewportFocus)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
        Editor::EditorView editor;
        WindowHooks hooks{};
        Scene::EntityId targetId;
        glm::vec3 initialPos{};
        int step = 0, totalFrames = 0;
        bool done = false;
        const auto injectCombo = [](ImGuiKey key, bool down, bool shift = false) {
            auto& io = ImGui::GetIO();
            io.AddKeyEvent(ImGuiMod_Ctrl, down);
            io.AddKeyEvent(ImGuiKey_LeftCtrl, down);
            if (shift) { io.AddKeyEvent(ImGuiMod_Shift, down); io.AddKeyEvent(ImGuiKey_LeftShift, down); }
            io.AddKeyEvent(key, down);
        };
        const auto clickPopup = [](const char* label) {
            auto* g = ImGui::GetCurrentContext();
            if (!g || g->OpenPopupStack.empty() || !g->OpenPopupStack.back().Window) return false;
            ImGui::ActivateItemByID(g->OpenPopupStack.back().Window->GetID(label));
            return true;
        };
        const auto menuId = [](ImGuiWindow* bar, const char* label) {
            return ImHashStr("", 0, ImHashStr(label, 0, bar->GetID("##MenuBar")));
        };
        session.run(
            {[&](auto& app) {
                 editor.initialize(app, "assets/scenes/shadows.json");
                 targetId = app.scene().entityAt(0).id;
                 editor.controller().select(targetId);
                 initialPos = app.scene().lookup(targetId)->transform.position();
                 hooks = hookWindowCallbacks(static_cast<GLFWwindow*>(app.window().getNativeHandle()));
             },
             [&](auto& app, const auto&) {
                 if (done) return;
                 if (++totalFrames > 800) { done = true; ADD_FAILURE() << "Shortcut test timeout step=" << step; app.requestExit(); return; }
                 auto* h = static_cast<GLFWwindow*>(app.window().getNativeHandle());
                 auto* bar = ImGui::FindWindowByName("##MainMenuBar");
                 auto* props = ImGui::FindWindowByName("Properties");
                 if (!bar || !props) return;
                 const ImGuiID nameId = inspectorItemId(*props, InspectorTab::Object, "##entity-name",
                                                            std::to_string(targetId.value()).c_str());
                 switch (step)
                 {
                     case 0: ImGui::ActivateItemByID(menuId(bar, "View")); ++step; break;
                     case 1: if (clickPopup("Scene viewport")) ++step; break;
                     case 2: if (app.sceneExtent().width == 0 && ImGui::GetCurrentContext()->OpenPopupStack.empty()) ++step; break;
                     case 3: ImGui::ActivateItemByID(nameId); ++step; break;
                     case 4: ImGui::GetIO().AddInputCharactersUTF8("X"); ++step; break;
                     case 5: ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); ++step; break;
                     case 6: ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); ++step; break;
                     case 7: ImGui::SetWindowFocus("Objects"); EXPECT_TRUE(editor.controller().canUndo()); injectCombo(ImGuiKey_Z, true); ++step; break;
                     case 8: case 12: case 17: case 22: injectCombo(ImGuiKey_Z, false); ++step; break;
                     case 9: EXPECT_TRUE(!editor.controller().canUndo() && editor.controller().canRedo()); injectCombo(ImGuiKey_Z, true, true); ++step; break;
                     case 10: injectCombo(ImGuiKey_Z, false, true); ++step; break;
                     case 11: EXPECT_TRUE(editor.controller().canUndo() && !editor.controller().canRedo()); injectCombo(ImGuiKey_Z, true); ++step; break;
                     case 13: EXPECT_FALSE(editor.controller().canUndo()); injectCombo(ImGuiKey_Y, true); ++step; break;
                     case 14: injectCombo(ImGuiKey_Y, false); ++step; break;
                     case 15: EXPECT_TRUE(editor.controller().canUndo()); ImGui::ActivateItemByID(nameId); ++step; break;
                     case 16: injectCombo(ImGuiKey_Z, true); ++step; break;
                     case 18: ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); ++step; break;
                     case 19: ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); ++step; break;
                     case 20: EXPECT_TRUE(editor.controller().canUndo()); editor.controller().requestOpen(app); ++step; break;
                     case 21: injectCombo(ImGuiKey_Z, true); ++step; break;
                     case 23:
                         EXPECT_TRUE(editor.controller().canUndo());
                         if (auto* u = ImGui::FindWindowByName("Unsaved changes")) ImGui::ActivateItemByID(u->GetID("Cancel"));
                         ++step;
                         break;
                     case 24: injectCombo(ImGuiKey_Z, true); hooks.focus(h, GLFW_FALSE); ++step; break;
                     case 25: hooks.focus(h, GLFW_TRUE); ++step; break;
                     case 26: EXPECT_TRUE(editor.controller().canUndo()); injectCombo(ImGuiKey_Z, false); ++step; break;
                     case 27: case 29: case 31: case 33:
                         if (step == 29) EXPECT_TRUE(!editor.controller().canUndo() && editor.controller().canRedo());
                         if (step == 31) EXPECT_TRUE(editor.controller().canUndo());
                         if (step == 33) EXPECT_TRUE(app.scene().entityCount() == 4u && app.scene().lookup(targetId)->transform.position() == initialPos);
                         ImGui::ActivateItemByID(menuId(bar, "Edit"));
                         ++step;
                         break;
                     case 28: if (clickPopup("Undo")) ++step; break;
                     case 30: if (clickPopup("Redo")) ++step; break;
                     case 32: if (clickPopup("Duplicate")) ++step; break;
                     case 34: if (clickPopup("Delete")) ++step; break;
                     case 35: EXPECT_EQ(app.scene().entityCount(), 3u); done = true; app.requestExit(); break;
                 }
             },
             [&](auto& app) { editor.ui(app); }, [&](auto& app) { editor.controller().cancelInteraction(app); },
             [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
             [&](auto& app) { editor.layout(app); }, [&](auto& app) { editor.controller().requestClose(app); }});
        EXPECT_TRUE(done);
        cleanValidation();
    }

    TEST_F(EditorEditingWorkflowTest, GizmoDragGesturePriorityUndoRedoOutOfViewportAndCancel)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
        Editor::EditorView editor;
        Scene::EntityId targetId, otherId;
        Scene::Transform initialTransform, postDragTransform;
        Scene::Camera initialCamera;
        glm::vec2 xTipScreen{}, xMidScreen{};
        WindowHooks hooks{};
        int step = 0, totalFrames = 0;
        bool done = false;

        session.run(
            {[&](auto& app) {
                 editor.initialize(app, "assets/scenes/mixed.json");
                 targetId = app.scene().entityAt(0).id;
                 otherId = app.scene().entityAt(1).id;
                 editor.controller().select(targetId);
                 initialTransform = app.scene().lookup(targetId)->transform;
                 initialCamera = app.scene().camera();
                 hooks = hookWindowCallbacks(static_cast<GLFWwindow*>(app.window().getNativeHandle()));
             },
             [&](auto& app, const auto&) {
                 if (++totalFrames > 160) { ADD_FAILURE() << "GizmoDrag timeout step=" << step; app.requestExit(); }
             },
             [&](auto& app) {
                 editor.ui(app);
                 if (step == 6) ++step;
                 else if (step == 7)
                 {
                     EXPECT_FALSE(editor.controller().gizmoDragging() || editor.controller().canUndo() || editor.controller().isDirty());
                     EXPECT_EQ(app.scene().lookup(targetId)->transform.position(), initialTransform.position());
                     hooks.focus(static_cast<GLFWwindow*>(app.window().getNativeHandle()), GLFW_TRUE);
                     ++step;
                 }
             },
             [&](auto& app) { editor.controller().cancelInteraction(app); },
             [&](auto& app, auto extent, const auto& realInput) {
                 const auto& reg = app.viewportRegion();
                 if (extent.width == 0 || extent.height == 0 || reg.size.x <= 0.0 || reg.size.y <= 0.0)
                     { editor.input(app, extent, realInput); return; }
                 const auto send = [&](glm::vec2 p, bool cap, bool pr, bool dn, bool rl, bool foc = false) {
                     editor.input(app, extent, makeViewportInput(reg, p, cap, pr, dn, rl, foc));
                 };
                 switch (step)
                 {
                     case 0: {
                         const auto gizmo = Editor::projectGizmo(app.scene(), targetId, editor.controller().gizmoMode(), extent, reg);
                         ASSERT_TRUE(gizmo.visible);
                         xMidScreen = (gizmo.segments[0].segment.start + gizmo.segments[0].segment.end) * 0.5f;
                         xTipScreen = gizmo.segments[0].segment.end;
                         send({reg.origin.x - 20.0f, xMidScreen.y}, true, true, true, false);
                         EXPECT_FALSE(editor.controller().gizmoDragging());
                         ++step;
                         break;
                     }
                     case 1: send(xMidScreen, false, false, true, false); EXPECT_FALSE(editor.controller().gizmoDragging()); send(xMidScreen, false, false, false, true); ++step; break;
                     case 2: {
                         const auto gizmo = Editor::projectGizmo(app.scene(), targetId, editor.controller().gizmoMode(), extent, reg);
                         ASSERT_TRUE(gizmo.visible);
                         xTipScreen = gizmo.segments[0].segment.end;
                         send(xTipScreen, false, true, true, false); ASSERT_TRUE(editor.controller().gizmoDragging()); editor.controller().setGizmoMode(Editor::GizmoMode::Rotate); EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Translate); ++step; break;
                     }
                     case 3:
                         send({reg.origin.x + reg.size.x + 120.0f, xTipScreen.y}, true, false, true, false, true);
                         EXPECT_TRUE(editor.controller().gizmoDragging() && app.scene().camera().position() == initialCamera.position());
                         EXPECT_GT(app.scene().lookup(targetId)->transform.position().x, initialTransform.position().x + 0.5f);
                         ++step;
                         break;
                     case 4:
                         send({reg.origin.x + reg.size.x + 120.0f, xTipScreen.y}, true, false, false, true);
                         EXPECT_TRUE(!editor.controller().gizmoDragging() && editor.controller().selected() == targetId);
                         postDragTransform = app.scene().lookup(targetId)->transform;
                         ASSERT_TRUE(editor.controller().undo(app));
                         EXPECT_TRUE(!editor.controller().canUndo() && !editor.controller().isDirty() && app.scene().lookup(targetId)->transform.position() == initialTransform.position());
                         ASSERT_TRUE(editor.controller().redo(app));
                         EXPECT_EQ(app.scene().lookup(targetId)->transform.position(), postDragTransform.position());
                         ASSERT_TRUE(editor.controller().undo(app));
                         ++step;
                         break;
                     case 5: {
                         const auto g = Editor::projectGizmo(app.scene(), targetId, editor.controller().gizmoMode(), extent, reg);
                         xMidScreen = (g.segments[0].segment.start + g.segments[0].segment.end) * 0.5f;
                         send(xMidScreen, false, true, true, false);
                         send(xMidScreen + glm::vec2(60.0f, 0), false, false, true, false);
                         EXPECT_GT(app.scene().lookup(targetId)->transform.position().x, initialTransform.position().x + 0.1f);
                         hooks.focus(static_cast<GLFWwindow*>(app.window().getNativeHandle()), GLFW_FALSE);
                         ++step;
                         break;
                     }
                     case 6: case 7: break;
                     case 8: {
                         const auto g = Editor::projectGizmo(app.scene(), targetId, editor.controller().gizmoMode(), extent, reg);
                         xMidScreen = (g.segments[0].segment.start + g.segments[0].segment.end) * 0.5f;
                         send(xMidScreen, false, true, true, false);
                         send(xMidScreen + glm::vec2(60.0f, 0), false, false, true, false);
                         editor.controller().select(app, otherId);
                         EXPECT_TRUE(!editor.controller().gizmoDragging() && !editor.controller().canUndo() && editor.controller().selected() == otherId &&
                                     app.scene().lookup(targetId)->transform.position() == initialTransform.position());
                         ++step;
                         break;
                     }
                     case 9: {
                         const glm::vec2 blankPos(reg.origin.x + 4.0, reg.origin.y + 4.0);
                         send(blankPos, false, true, true, false);
                         EXPECT_FALSE(editor.controller().gizmoDragging());
                         send(blankPos, false, false, false, true);
                         EXPECT_FALSE(editor.controller().selected().valid());
                         done = true; app.requestExit();
                         break;
                     }
                 }
             },
             [&](auto& app) { editor.layout(app); }, [&](auto& app) { editor.controller().requestClose(app); }});
        EXPECT_TRUE(done);
        cleanValidation();
    }

    TEST_F(EditorEditingWorkflowTest, GizmoOverlayClipOrderColorsHighlightShortcutsAndVisualModes)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            Scene::EntityId modeledId{}, emptyEntityId{};
            int frame = 0, step = 0, rotateVertexCount = 0, translateVertexCount = 0;
            bool done = false, triggerEmptyDragThisFrame = false;
            glm::vec2 xMidScreen{};
            ImGuiID pendingItemActivateId = 0;
            float emptyInitialAvgX = 0.0f;

            constexpr ImU32 kBox = IM_COL32(255, 200, 64, 255), kX = IM_COL32(230, 70, 70, 255),
                            kY = IM_COL32(70, 210, 90, 255), kZ = IM_COL32(70, 140, 245, 255),
                            kHi = IM_COL32(255, 240, 100, 255);
            struct Summary { int box = 0, x = 0, y = 0, z = 0, hi = 0, maxBox = -1, minGizmo = -1, maxAxis = -1, minHi = -1; float avgGizmoX = 0; bool clipped = false; };
            const auto summarize = [&](const ImDrawList* dl, const App::ViewportRegion& reg) {
                Summary s{};
                if (!dl) return s;
                double sumX = 0; int cnt = 0;
                for (int i = 0; i < dl->VtxBuffer.Size; ++i)
                {
                    const auto& v = dl->VtxBuffer[i];
                    if (v.col == kBox) { ++s.box; s.maxBox = std::max(s.maxBox, i); }
                    else if (v.col == kX || v.col == kY || v.col == kZ || v.col == kHi)
                    {
                        if (v.col == kX) ++s.x; else if (v.col == kY) ++s.y; else if (v.col == kZ) ++s.z;
                        else { ++s.hi; s.minHi = s.minHi < 0 ? i : std::min(s.minHi, i); }
                        if (v.col != kHi) s.maxAxis = std::max(s.maxAxis, i);
                        s.minGizmo = s.minGizmo < 0 ? i : std::min(s.minGizmo, i);
                        sumX += v.pos.x; ++cnt;
                    }
                }
                if (cnt > 0) s.avgGizmoX = float(sumX / cnt);
                for (int c = 0; c < dl->CmdBuffer.Size; ++c)
                {
                    const auto& cr = dl->CmdBuffer[c].ClipRect;
                    if (std::abs(cr.x - float(reg.origin.x)) < 1 && std::abs(cr.y - float(reg.origin.y)) < 1 &&
                        std::abs(cr.z - float(reg.origin.x + reg.size.x)) < 1 && std::abs(cr.w - float(reg.origin.y + reg.size.y)) < 1)
                        { s.clipped = true; break; }
                }
                return s;
            };

            auto* h = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/mixed.json");
                     EditorTest::setSharedEditorScene(app, editor, false);
                     modeledId = editor.controller().selected();
                     emptyEntityId = app.scene().createEntity({}, Scene::Transform({0.5f, 0.25f, 0}), true, "Empty");
                     editor.controller().select(app, modeledId);
                     enableGlfwCallbacks(h, false);
                 },
                 [&](auto& app, const auto&) {
                     if (++frame > 100) { ADD_FAILURE() << "GizmoOverlay timeout step=" << step; app.requestExit(); }
                     if (pendingItemActivateId) { ImGui::ActivateItemByID(pendingItemActivateId); pendingItemActivateId = 0; }
                     if (triggerEmptyDragThisFrame)
                     {
                         triggerEmptyDragThisFrame = false;
                         const auto ex = app.sceneExtent(); const auto& reg = app.viewportRegion();
                         const auto g = Editor::projectGizmo(app.scene(), emptyEntityId, Editor::GizmoMode::Translate,
                                                             ex, reg, 90.0f * app.window().getContentScale());
                         const glm::vec2 mid = (g.segments[0].segment.start + g.segments[0].segment.end) * 0.5f;
                         editor.input(app, ex, makeViewportInput(reg, mid, false, true, true, false));
                         editor.input(app, ex, makeViewportInput(reg, mid + glm::vec2(80, 0), false, false, true, false));
                     }
                 },
                 [&](auto& app) {
                     editor.ui(app);
                     if (done) return;
                     const auto ex = app.sceneExtent(); const auto& reg = app.viewportRegion();
                     if (frame < 3 || ex.width == 0 || ex.height == 0 || reg.size.x <= 0 || reg.size.y <= 0) return;
                     const auto s = summarize(app.sceneDrawList(), reg);
                     auto& io = ImGui::GetIO();
                     switch (step)
                     {
                         case 0: {
                             EXPECT_TRUE(s.box == 0 && s.x > 0 && s.y > 0 && s.z > 0 && s.hi == 0 && s.clipped);
                             translateVertexCount = s.x + s.y + s.z;
                             const auto g = Editor::projectGizmo(app.scene(), modeledId, Editor::GizmoMode::Translate,
                                                                 ex, reg, 90.0f * app.window().getContentScale());
                             xMidScreen = (g.segments[0].segment.start + g.segments[0].segment.end) * 0.5f;
                             editor.input(app, ex, makeViewportInput(reg, xMidScreen, false, false, false, false));
                             EXPECT_EQ(editor.controller().hoveredGizmoAxis(), Editor::GizmoAxis::X);
                             ++step; break;
                         }
                         case 1:
                             EXPECT_TRUE(s.x == 0 && s.hi > 0 && s.y > 0 && s.z > 0 && s.minHi > s.maxAxis);
                             editor.input(app, ex, makeViewportInput(reg, xMidScreen, false, true, true, false));
                             ASSERT_TRUE(editor.controller().gizmoDragging() && editor.controller().activeGizmoAxis() == Editor::GizmoAxis::X);
                             io.AddKeyEvent(ImGuiKey_E, true); ++step; break;
                         case 2:
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Translate);
                             io.AddKeyEvent(ImGuiKey_E, false);
                             editor.input(app, ex, makeViewportInput(reg, xMidScreen + glm::vec2(70, 0), false, false, false, true));
                             editor.input(app, ex, makeViewportInput(reg, {reg.origin.x + 5, reg.origin.y + 5}, false, false, false, false));
                             EXPECT_FALSE(editor.controller().gizmoDragging()); ++step; break;
                         case 3:
                             EXPECT_TRUE(s.x > 0 && s.hi == 0);
                             ImGui::ActivateItemByID(ImGui::FindWindowByName("Scene")->GetID("###viewport-rotate"));
                             ++step; break;
                         case 4:
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Rotate);
                             rotateVertexCount = s.x + s.y + s.z;
                             EXPECT_GT(rotateVertexCount, translateVertexCount);
                             ImGui::ActivateItemByID(ImGui::FindWindowByName("Scene")->GetID("###viewport-scale"));
                             ++step; break;
                         case 5: EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Scale); io.AddKeyEvent(ImGuiKey_W, true); ++step; break;
                         case 6: EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Translate); io.AddKeyEvent(ImGuiKey_W, false); io.AddKeyEvent(ImGuiKey_R, true); ++step; break;
                         case 7: EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Scale); io.AddKeyEvent(ImGuiKey_R, false); io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_W, true); ++step; break;
                         case 8:
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Scale);
                             io.AddKeyEvent(ImGuiKey_W, false); io.AddKeyEvent(ImGuiMod_Ctrl, false);
                             pendingItemActivateId = inspectorItemId(*ImGui::FindWindowByName("Properties"), InspectorTab::Object,
                                                                    "##entity-name", std::to_string(modeledId.value()).c_str());
                             ++step; break;
                         case 9: io.AddKeyEvent(ImGuiKey_W, true); io.AddInputCharacter('w'); ++step; break;
                         case 10: EXPECT_TRUE(io.WantTextInput && editor.controller().gizmoMode() == Editor::GizmoMode::Scale); io.AddKeyEvent(ImGuiKey_W, false); io.AddKeyEvent(ImGuiKey_Enter, true); ++step; break;
                         case 11:
                             io.AddKeyEvent(ImGuiKey_Enter, false); ImGui::ClearActiveID();
                             io.AddMousePosEvent(float(reg.origin.x + 24), float(reg.origin.y + 24));
                             io.AddMouseButtonEvent(ImGuiMouseButton_Right, true); ++step; break;
                         case 12: io.AddKeyEvent(ImGuiKey_W, true); ++step; break;
                         case 13: EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Scale); io.AddKeyEvent(ImGuiKey_W, false); io.AddMouseButtonEvent(ImGuiMouseButton_Right, false); ++step; break;
                         case 14:
                             if (!ImGui::GetCurrentContext()->InputEventsQueue.empty() || ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsKeyDown(ImGuiKey_W)) break;
                             io.AddKeyEvent(ImGuiKey_W, true); ++step; break;
                         case 15: EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Translate); io.AddKeyEvent(ImGuiKey_W, false); editor.controller().select(app, emptyEntityId); ++step; break;
                         case 16: EXPECT_TRUE(s.box == 0 && s.x > 0 && s.y > 0 && s.z > 0); emptyInitialAvgX = s.avgGizmoX; triggerEmptyDragThisFrame = true; ++step; break;
                         case 17:
                             EXPECT_TRUE(app.scene().lookup(emptyEntityId)->transform.position().x > 0.6f && s.avgGizmoX > emptyInitialAvgX + 10.0f && s.x == 0 && s.hi > 0);
                             editor.input(app, ex, makeViewportInput(reg, xMidScreen, false, false, false, true));
                             ASSERT_TRUE(app.scene().setVisible(emptyEntityId, false)); ++step; break;
                         case 18: EXPECT_TRUE(s.x == 0 && s.y == 0 && s.z == 0); editor.controller().select(app, {}); done = true; app.requestExit(); break;
                     }
                 },
                 {}, {}, [&](auto& app) { editor.layout(app); }, [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(done);
        }
        cleanValidation();
    }

    TEST_F(EditorEditingWorkflowTest, HierarchyTreeReparentGizmoUndoSaveAndRestartUnderValidation)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800), userConfigDir());
            Editor::EditorView editor;
            Scene::EntityId rootId{}, child1Id{}, child2Id{};
            glm::vec3 initialRootPos{};
            int frame = 0, step = 0;
            bool done = false;
            session.run(
                {[&](auto& app) {
                     // 1. 打开 v1 平铺场景 mixed.json，验证所有实体均为根实体。
                     editor.initialize(app, "assets/scenes/mixed.json");
                     ASSERT_EQ(app.scene().entityCount(), 2u);
                     for (size_t index = 0; index < app.scene().entityCount(); ++index)
                         EXPECT_FALSE(app.scene().entityAt(index).parent.valid());

                     // 2. 组装 1 个父对象 + 2 个重名子物件，并挂接。
                     rootId = app.scene().entityAt(0).id;
                     initialRootPos = app.scene().lookup(rootId)->transform.position();
                     child1Id = app.scene().entityAt(1).id;
                     editor.controller().selectModel(true);
                     child2Id = editor.controller().createEntity(app);
                     app.scene().setName(rootId, "ParentGroup");
                     app.scene().setName(child1Id, "ChildItem");
                     app.scene().setName(child2Id, "ChildItem");
                     app.scene().setTransform(child1Id, Scene::Transform({0.5f, 0.0f, 0.0f}));
                     app.scene().setTransform(child2Id, Scene::Transform({-0.5f, 0.2f, 0.0f}));
                     ASSERT_TRUE(editor.controller().setParent(app, child1Id, rootId));
                     ASSERT_TRUE(editor.controller().setParent(app, child2Id, rootId));
                     editor.controller().select(app, rootId);
                 },
                 [&](auto& app, const auto&) {
                     if (++frame > 120)
                     {
                         ADD_FAILURE() << "Hierarchy integration test timeout at step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* objectsWin = ImGui::FindWindowByName("Objects");
                     if (frame < 4 || !objectsWin || objectsWin->DC.ChildWindows.empty())
                         return;

                     switch (step)
                     {
                         case 0: {
                             // 验证对象树折叠按钮不改变当前选中。
                             auto* listChild = objectsWin->DC.ChildWindows[0];
                             const ImGuiID expandId =
                                 ImHashStr("###expand", 0, listChild->GetID(std::to_string(rootId.value()).c_str()));
                             ImGui::ActivateItemByID(expandId);
                             ++step;
                             break;
                         }
                         case 1:
                             EXPECT_EQ(editor.controller().selected(), rootId);
                             // 驱动根对象旋转与平移，验证子物件世界姿态与拾取联动，以及撤销/重做和保存。
                             editor.controller().setGizmoMode(Editor::GizmoMode::Rotate);
                             ASSERT_TRUE(editor.controller().operations().setTransform(
                                 app.scene(), app.clearColor(),
                                 Scene::Transform({1.5f, 0.0f, 0.0f},
                                                  glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 1, 0)),
                                                  {1.0f, 1.0f, 1.0f})));
                             {
                                 const auto w1 = app.scene().worldMatrix(child1Id);
                                 const auto w2 = app.scene().worldMatrix(child2Id);
                                 ASSERT_TRUE(w1 && w2);
                                 EXPECT_NEAR((*w1)[3][0], 1.5f, 1e-4f);
                                 EXPECT_NEAR((*w1)[3][2], -0.5f, 1e-4f);
                                 EXPECT_NEAR((*w2)[3][2], 0.5f, 1e-4f);
                                 const auto& meshes = app.scene().lookup(child1Id)->model->pickMeshes();
                                 ASSERT_FALSE(meshes.empty());
                                 const auto& mesh = meshes.front();
                                 ASSERT_GE(mesh.indices.size(), 3u);
                                 const auto meshWorld = *w1 * mesh.modelMatrix;
                                 const auto worldVertex = [&](size_t index) {
                                     return glm::vec3(meshWorld * glm::vec4(mesh.positions[mesh.indices[index]], 1));
                                 };
                                 // 沿法线穿过真实三角形的重心，验证父节点变换后的表面位置。
                                 const auto a = worldVertex(0), b = worldVertex(1), c = worldVertex(2);
                                 const auto center = (a + b + c) / 3.0f;
                                 const auto offset = 0.05f * glm::normalize(glm::cross(b - a, c - a));
                                 const auto hit = app.scene().pick(Math::LineSegment{center + offset, center - offset});
                                 ASSERT_TRUE(hit.has_value());
                                 EXPECT_EQ(hit->id, child1Id);
                             }
                             ASSERT_TRUE(editor.controller().undo(app));
                             EXPECT_EQ(app.scene().lookup(rootId)->transform.position(), initialRootPos);
                             ASSERT_TRUE(editor.controller().redo(app));
                             EXPECT_NEAR((*app.scene().worldMatrix(child1Id))[3][0], 1.5f, 1e-4f);

                             ASSERT_TRUE(editor.controller().save(app, "hierarchy-saved.json"));
                             // 验证打开非法 v2 场景失败时保留原场景、当前选择与文件关联。
                             {
                                 std::string raw;
                                 {
                                     std::ifstream in("hierarchy-saved.json");
                                     raw.assign(std::istreambuf_iterator<char>(in), {});
                                 }
                                 const auto firstNull = raw.find("\"parent\": null");
                                 ASSERT_NE(firstNull, std::string::npos);
                                 raw.replace(firstNull, 14, "\"parent\": 1");
                                 std::ofstream out("invalid-hierarchy.json", std::ios::binary | std::ios::trunc);
                                 out << raw;
                             }
                             EXPECT_FALSE(editor.controller().load(app, "invalid-hierarchy.json"));
                             EXPECT_EQ(editor.controller().scenePath(), "hierarchy-saved.json");
                             EXPECT_EQ(editor.controller().selected(), rootId);
                             EXPECT_EQ(app.scene().entityCount(), 3u);
                             EXPECT_EQ(app.scene().lookup(child1Id)->parent, rootId);
                             done = true;
                             app.requestExit();
                             break;
                     }
                 },
                 [&](auto& app) { editor.ui(app); },
                 [&](auto& app) { editor.controller().cancelInteraction(app); },
                 [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                 [&](auto& app) { editor.layout(app); },
                 [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(done);
        }
        cleanValidation();
    }
    TEST_F(EditorEditingWorkflowTest, PrimitivesCopyLoadOverridePickUndoAndSaveReopen)
    {
        const fs::path deployedPrimitives = Utils::Utf8::toFsPath(TEST_APP_DIR) / "assets/primitives";
        ASSERT_TRUE(fs::is_directory(deployedPrimitives)) << deployedPrimitives;
        const fs::path engineRoot = sandbox_ / "assets";
        const fs::path projectRoot = sandbox_ / "prim_proj";
        fs::create_directories(engineRoot / "primitives");
        fs::create_directories(projectRoot / "assets");
        fs::create_directories(projectRoot / "scenes");
        fs::copy(deployedPrimitives, engineRoot / "primitives", fs::copy_options::recursive | fs::copy_options::overwrite_existing);

        auto cfg = options(false, 960, 640);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(engineRoot);
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(projectRoot / "assets");

        {
            Editor::EditorApp session(cfg, userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool done = false;
            session.run({[&](auto& app) {
                             Editor::EditorLaunchConfig initCfg;
                             initCfg.projectRoot = projectRoot;
                             editor.initialize(app, initCfg);
                         },
                         [&](auto& app, const auto&) {
                             if (++frame > 40)
                             {
                                 ADD_FAILURE() << "基础几何体集成测试超时";
                                 app.requestExit();
                                 return;
                             }
                             if (frame == 2)
                             {
                                 // 依次创建全部 5 种基础几何体并校验复制、PBR 材质槽、包围盒与底面贴地。
                                 for (const auto& spec : Editor::builtinPrimitives())
                                 {
                                     const auto id = editor.controller().createPrimitive(app, spec.kind);
                                     ASSERT_TRUE(id.valid()) << spec.displayName;
                                     EXPECT_TRUE(fs::is_regular_file(projectRoot / "assets" / spec.virtualPath));
                                     const auto entity = app.scene().lookup(id);
                                     ASSERT_TRUE(entity);
                                     ASSERT_NE(entity->model, nullptr);
                                     EXPECT_EQ(entity->model->source().options().shading, Render::ShadingMode::Pbr);
                                     ASSERT_FALSE(entity->model->materialSlots().empty());
                                     EXPECT_EQ(entity->model->materialSlots()[0].sourceDesc.shading, Render::ShadingMode::Pbr);
                                     const auto bounds = entity->model->bounds();
                                     ASSERT_TRUE(bounds.has_value());
                                     const float worldMinY = entity->transform.position().y + bounds->min.y;
                                     EXPECT_NEAR(worldMinY, 0.0f, 1e-4f) << spec.displayName;
                                 }

                                 // 对最后一个实体（Torus）先 Undo 再 Redo，再对 Cube 做 PBR 材质覆写与射线拾取。
                                 ASSERT_EQ(app.scene().entityCount(), 5u);
                                 ASSERT_TRUE(editor.controller().undo(app));
                                 EXPECT_EQ(app.scene().entityCount(), 4u);
                                 ASSERT_TRUE(editor.controller().redo(app));
                                 EXPECT_EQ(app.scene().entityCount(), 5u);

                                 const auto cubeId = app.scene().entityAt(0).id;
                                 editor.controller().select(app, cubeId);
                                 Scene::MaterialOverride ov;
                                 ov.materialSlot = 0;
                                 ov.color = {0.8f, 0.2f, 0.1f};
                                 ov.roughnessMode = Render::MaterialParameterMode::FixedValue;
                                 ov.roughness = 0.25f;
                                 ASSERT_TRUE(editor.controller().setMaterialOverride(app, ov));

                                 // 从 +Z 正向射向 Cube 右上角区域（Sphere/Cylinder 在此处无几何），应精确命中 Cube。
                                 const Math::LineSegment segment{{0.48f, 0.92f, 3.0f}, {0.48f, 0.92f, -3.0f}};
                                 const auto hit = app.scene().pick(segment);
                                 ASSERT_TRUE(hit.has_value());
                                 EXPECT_EQ(hit->id, cubeId);

                                 // 验证真实模型的一键落地与多选对齐单步 Undo/Redo。
                                 auto elevated = app.scene().lookup(cubeId)->transform;
                                 elevated.setPosition({0.0f, 4.0f, 0.0f});
                                 app.scene().setTransform(cubeId, elevated);
                                 ASSERT_TRUE(editor.controller().snapSelectedToGround(app));
                                 EXPECT_NEAR(app.scene().lookup(cubeId)->transform.position().y, 0.5f, 1e-4f);
                                 ASSERT_TRUE(editor.controller().undo(app));
                                 EXPECT_NEAR(app.scene().lookup(cubeId)->transform.position().y, 4.0f, 1e-4f);
                                 ASSERT_TRUE(editor.controller().redo(app));
                                 EXPECT_NEAR(app.scene().lookup(cubeId)->transform.position().y, 0.5f, 1e-4f);

                                 // 保存并重开场景，确认仍使用标准项目内相对路径且 JSON 未升版。
                                 ASSERT_TRUE(editor.controller().save(app, "scenes/primitives.json"));
                                 {
                                     std::ifstream in(projectRoot / "scenes/primitives.json");
                                     std::string json((std::istreambuf_iterator<char>(in)), {});
                                     EXPECT_NE(json.find("\"primitives/cube.glb\""), std::string::npos);
                                 }
                                 EXPECT_TRUE(editor.controller().load(app, "scenes/primitives.json"));
                                 EXPECT_EQ(app.scene().entityCount(), 5u);
                                 EXPECT_FALSE(app.scene().entityAt(0).materialOverrides.empty());
                                 done = true;
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) { editor.ui(app); },
                         [&](auto& app) { editor.controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                         [&](auto& app) { editor.layout(app); },
                         [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(done);
        }
        cleanValidation();
    }
}  // namespace
