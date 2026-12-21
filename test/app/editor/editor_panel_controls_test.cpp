#include "app/editor/ui/editor_widgets.h"
#include "editor_test_fixture.h"

namespace Incubator::Test
{
    class EditorPanelControlsTest : public EditorAppTest
    {};

    TEST_F(EditorPanelControlsTest, AxisResetPreservesOtherAxesAndSupportsUndoRedo)
    {
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        Scene::EntityId entity;
        int frame = 0;
        bool queued = false;
        bool verified = false;
        session.run({[&](auto& app) {
                         editor.initialize(app, "");
                         entity = app.scene().createEntity({}, Scene::Transform({2.0f, 3.0f, 4.0f}));
                         editor.controller().select(app, entity);
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 40)
                         {
                             app.requestExit();
                             return;
                         }
                         auto* inspector = ImGui::FindWindowByName("Properties");
                         if (!inspector || !inspectorTabVisible(*inspector, InspectorTab::Object))
                             return;
                         if (!queued)
                         {
                             const auto vectorId = inspectorItemId(*inspector, InspectorTab::Object, "##position");
                             const int axis = 0;
                             ImGui::ActivateItemByID(ImHashStr("X", 0, ImHashData(&axis, sizeof(axis), vectorId)));
                             queued = true;
                             return;
                         }
                         EXPECT_EQ(app.scene().lookup(entity)->transform.position(), glm::vec3(0.0f, 3.0f, 4.0f));
                         EXPECT_TRUE(editor.controller().undo(app));
                         EXPECT_EQ(app.scene().lookup(entity)->transform.position(), glm::vec3(2.0f, 3.0f, 4.0f));
                         EXPECT_FALSE(editor.controller().canUndo());
                         EXPECT_TRUE(editor.controller().redo(app));
                         EXPECT_EQ(app.scene().lookup(entity)->transform.position(), glm::vec3(0.0f, 3.0f, 4.0f));
                         verified = true;
                         app.requestExit();
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {},
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_TRUE(verified);
        cleanValidation();
    }

    TEST_F(EditorPanelControlsTest, OutlineSearchKeepsAncestorsAndExcludesUnrelatedRows)
    {
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        Scene::EntityId parent, child, unrelated;
        int frame = 0;
        int step = 0;
        session.run({[&](auto& app) {
                         editor.initialize(app, "");
                         parent = app.scene().createEntity({}, Scene::Transform{}, true, "Parent");
                         child = app.scene().createEntity({}, Scene::Transform{}, true, "Needle");
                         unrelated = app.scene().createEntity({}, Scene::Transform{}, true, "Other");
                         EXPECT_TRUE(app.scene().setParent(child, parent));
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 50)
                         {
                             app.requestExit();
                             return;
                         }
                         auto* outline = ImGui::FindWindowByName("Objects");
                         if (!outline || outline->DC.ChildWindows.empty())
                             return;
                         auto* list = outline->DC.ChildWindows.front();
                         const auto activateRow = [&](Scene::EntityId id, const char* control) {
                             ImGui::ActivateItemByID(ImHashStr(control, 0,
                                 list->GetID(std::to_string(id.value()).c_str())));
                         };
                         switch (step++)
                         {
                             case 0: activateRow(parent, "###expand"); break;
                             case 1:
                                 ImGui::SetWindowFocus("Objects");
                                 ImGui::ActivateItemByID(ImHashStr("##search", 0, outline->GetID("outline-filter")));
                                 break;
                             case 2: ImGui::GetIO().AddInputCharactersUTF8("needle"); break;
                             case 3: activateRow(unrelated, "##entity"); break;
                             case 4:
                                 EXPECT_FALSE(editor.controller().selected().valid());
                                 activateRow(parent, "##entity");
                                 break;
                             case 5:
                                 EXPECT_EQ(editor.controller().selected(), parent);
                                 activateRow(child, "##entity");
                                 break;
                             case 6:
                                 EXPECT_EQ(editor.controller().selected(), child);
                                 EXPECT_TRUE(editor.controller().beginPanelTransaction(
                                     app, Editor::PanelTransactionKind::Entity));
                                 EXPECT_TRUE(editor.controller().operations().rename(app.scene(), app.clearColor(),
                                                                                     "Needle renamed"));
                                 activateRow(parent, "###vis");
                                 break;
                             case 7:
                                 EXPECT_EQ(editor.controller().selected(), child);
                                 EXPECT_FALSE(app.scene().lookup(parent)->visible);
                                 EXPECT_TRUE(editor.controller().undo(app));
                                 EXPECT_TRUE(app.scene().lookup(parent)->visible);
                                 EXPECT_EQ(app.scene().lookup(child)->name, "Needle renamed");
                                 EXPECT_TRUE(editor.controller().undo(app));
                                 EXPECT_EQ(app.scene().lookup(child)->name, "Needle");
                                 app.requestExit();
                                 break;
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {},
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 8);
        cleanValidation();
    }

    TEST_F(EditorPanelControlsTest, NewToolbarActionProtectsTheOpenDocumentAndResetsItsAssociation)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        int step = 0;
        session.run({[&](auto& app) {
                         editor.initialize(app, "assets/scenes/mixed.json");
                         editor.controller().select(app, app.scene().entityAt(0).id);
                         EXPECT_TRUE(editor.controller().operations().rename(app.scene(), app.clearColor(), "Modified"));
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 50)
                         {
                             app.requestExit();
                             return;
                         }
                         if (step == 0)
                         {
                             if (auto* toolbar = ImGui::FindWindowByName("##toolbar"))
                             {
                                 ImGui::ActivateItemByID(toolbar->GetID("###toolbar-new"));
                                 ++step;
                             }
                         }
                         else if (step == 1)
                         {
                             EXPECT_EQ(editor.controller().pendingAction(), Editor::PendingAction::New);
                             EXPECT_FALSE(editor.controller().scenePath().empty());
                             if (auto* guard = ImGui::FindWindowByName("Unsaved changes"); guard && guard->Active)
                             {
                                 ImGui::ActivateItemByID(guard->GetID("Discard"));
                                 ++step;
                             }
                         }
                         else
                         {
                             EXPECT_TRUE(app.scene().entityCount() == 0);
                             EXPECT_TRUE(editor.controller().scenePath().empty());
                             EXPECT_FALSE(editor.controller().isDirty());
                             EXPECT_FALSE(editor.controller().canUndo());
                             EXPECT_TRUE(fs::exists("assets/scenes/mixed.json"));
                             ++step;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {},
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 3);
        cleanValidation();
    }

    TEST_F(EditorPanelControlsTest, HistoryJumpAndBatchResetAndShadingWorkWithSingleUndo)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720), userConfigDir());
        Editor::EditorView editor;
        Scene::EntityId a, b;
        int frame = 0;
        bool verified = false;
        session.run({[&](auto& app) {
                         editor.initialize(app, "assets/scenes/mixed.json");
                         ASSERT_GE(app.scene().entityCount(), 2u);
                         a = app.scene().entityAt(0).id;
                         b = app.scene().entityAt(1).id;
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 20)
                         {
                             app.requestExit();
                             return;
                         }
                         if (frame == 3)
                         {
                             // 1. 多选批量重置 Position 并验证单步 Undo。
                             ASSERT_TRUE(app.scene().setTransform(a, Scene::Transform({2.0f, 1.0f, 0.0f})));
                             ASSERT_TRUE(app.scene().setTransform(b, Scene::Transform({-3.0f, 2.0f, 1.0f})));
                             const std::array sel{a, b};
                             editor.controller().operations().selectMany(sel, a);
                             ASSERT_TRUE(editor.controller().resetSelectedTransform(app, true, false, false));
                             EXPECT_EQ(app.scene().lookup(a)->transform.position(), glm::vec3(0.0f));
                             EXPECT_EQ(app.scene().lookup(b)->transform.position(), glm::vec3(0.0f));
                             EXPECT_EQ(editor.controller().undoLabel(), "Reset position");

                             // 2. 多选批量切换 Shading 为 PBR 并验证单步 Undo。
                             ASSERT_TRUE(editor.controller().setSelectedShading(app, Render::ShadingMode::Pbr));
                             EXPECT_EQ(app.scene().lookup(a)->model->source().options().shading,
                                       Render::ShadingMode::Pbr);
                             EXPECT_EQ(app.scene().lookup(b)->model->source().options().shading,
                                       Render::ShadingMode::Pbr);
                             EXPECT_EQ(editor.controller().undoLabel(), "Set shading (PBR)");

                             // 3. 方向光连续事务折叠与历史跳转。
                             ASSERT_TRUE(editor.controller().beginPanelTransaction(
                                 app, Editor::PanelTransactionKind::Lighting, "Edit direction"));
                             auto lighting = app.scene().lighting();
                             lighting.direction = Editor::EditorWidgets::padCoordToDirection({0.4f, -0.3f});
                             ASSERT_TRUE(editor.controller().operations().setLighting(app.scene(), app.clearColor(),
                                                                                      lighting));
                             lighting.direction = Editor::EditorWidgets::padCoordToDirection({0.6f, 0.2f});
                             ASSERT_TRUE(editor.controller().operations().setLighting(app.scene(), app.clearColor(),
                                                                                      lighting));
                             editor.controller().commitPanelTransactions(app);
                             EXPECT_EQ(editor.controller().undoLabel(), "Edit direction");

                             const auto entries = editor.controller().operations().historyEntries();
                             ASSERT_EQ(entries.size(), 4u);
                             EXPECT_TRUE(entries[0].isSaved);
                             EXPECT_TRUE(entries[3].isCurrent);

                             ASSERT_TRUE(editor.controller().jumpToHistory(app, 1u));
                             EXPECT_EQ(app.scene().lookup(a)->transform.position(), glm::vec3(0.0f));
                             EXPECT_NE(app.scene().lookup(a)->model->source().options().shading,
                                       Render::ShadingMode::Pbr);
                             EXPECT_EQ(editor.controller().redoLabel(), "Set shading (PBR)");

                             ASSERT_TRUE(editor.controller().jumpToHistory(app, 0u));
                             EXPECT_FALSE(editor.controller().isDirty());
                             verified = true;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {},
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_TRUE(verified);
        cleanValidation();
    }
}  // namespace Incubator::Test
