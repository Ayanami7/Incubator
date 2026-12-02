#include "editor_test_fixture.h"

namespace
{
    using namespace Incubator;
    using namespace Incubator::Resource;
    using namespace Incubator::Test;
    namespace fs = std::filesystem;
    namespace NativeIO = Incubator::FileIO;

    class EditorWorkspaceDocsTest : public EditorAppTest
    {};

    TEST_F(EditorWorkspaceDocsTest, ReloadUpdatesSharedEntitiesUndoRedoAndRejectsIncompatibleOverrides)
    {
        Editor::EditorApp session(options());
        session.run({[&](auto& app) {
                         app.requestExit();
                         Scene::Scene scene;
                         auto clearColor = app.clearColor();
                         Editor::EditorOperations operations;
                         operations.initialize(app.renderer());
                         const auto uncached = operations.reloadModel(scene, GLTF);
                         ASSERT_TRUE(uncached);
                         EXPECT_EQ(uncached->reloadedVariants, 0u);

                         ASSERT_TRUE(operations.addModel(scene, clearColor, GLTF)) << operations.message();
                         const auto first = operations.selected();
                         ASSERT_TRUE(operations.setEntityShading(scene, clearColor, Render::ShadingMode::Pbr));
                         const Scene::MaterialOverride overrideValue{0, {0.9f, 0.5f, 0.2f}};
                         ASSERT_TRUE(operations.setMaterialOverride(scene, clearColor, overrideValue));
                         const auto child = operations.duplicate(scene, clearColor);
                         ASSERT_TRUE(child.valid());
                         ASSERT_TRUE(operations.setParent(scene, clearColor, child, first));
                         ASSERT_TRUE(operations.setVisible(scene, clearColor, child, false));
                         operations.select(first);
                         const auto oldModel = scene.find(first)->model;
                         const auto oldCompiled = scene.find(first)->materialOverrides[0].compiled;
                         ASSERT_TRUE(oldCompiled);
                         ASSERT_EQ(scene.find(child)->model, oldModel);
                         const auto childName = scene.find(child)->name;
                         const auto childTransform = scene.find(child)->transform.matrix();
                         const auto initialPosition = scene.find(first)->transform.position();
                         ASSERT_TRUE(operations.save(app.fileIO(), scene, clearColor, "reload-test.json"));
                         const glm::vec3 moved{2, 3, 4};
                         ASSERT_TRUE(operations.setTransform(scene, clearColor, Scene::Transform(moved)));

                         const auto modelFile = fs::path("assets") / GLTF;
                         std::ifstream input(modelFile, std::ios::binary);
                         std::string modelText{std::istreambuf_iterator<char>(input), {}};
                         input.close();
                         const auto translation = modelText.find("0.25");
                         ASSERT_NE(translation, std::string::npos);
                         modelText.replace(translation, 4, "0.75");
                         std::ofstream(modelFile, std::ios::binary) << modelText;

                         operations.beginTransaction(scene, clearColor);
                         EXPECT_FALSE(operations.reloadModel(scene, GLTF));
                         EXPECT_NE(operations.message().find("active edit"), std::string::npos);
                         EXPECT_EQ(scene.find(first)->model, oldModel);
                         EXPECT_FALSE(operations.commitTransaction(scene, clearColor));

                         const auto cached = operations.cachedModels();
                         ASSERT_TRUE(operations.isDirty());
                         const auto report = operations.reloadModel(scene, GLTF);
                         ASSERT_TRUE(report) << operations.message();
                         EXPECT_EQ(report->reloadedVariants, 2u);
                         EXPECT_EQ(report->updatedEntities, 2u);
                         EXPECT_GT(report->updatedHistorySnapshots, 0u);
                         EXPECT_EQ(operations.cachedModels(), cached);
                         EXPECT_TRUE(operations.isDirty());
                         EXPECT_EQ(operations.selected(), first);
                         const auto newModel = scene.find(first)->model;
                         EXPECT_NE(newModel, oldModel);
                         EXPECT_NE(newModel->draws().front().model, oldModel->draws().front().model);
                         EXPECT_EQ(scene.find(first)->id, first);
                         EXPECT_EQ(scene.find(first)->transform.position(), moved);
                         EXPECT_EQ(scene.find(child)->id, child);
                         EXPECT_EQ(scene.find(child)->parent, first);
                         EXPECT_EQ(scene.find(child)->name, childName);
                         EXPECT_EQ(scene.find(child)->transform.matrix(), childTransform);
                         EXPECT_FALSE(scene.find(child)->visible);
                         EXPECT_EQ(scene.find(child)->model, newModel);
                         ASSERT_EQ(scene.find(first)->materialOverrides.size(), 1u);
                         const auto newCompiled = scene.find(first)->materialOverrides[0].compiled;
                         ASSERT_TRUE(newCompiled);
                         EXPECT_NE(newCompiled, oldCompiled);
                         EXPECT_EQ(scene.find(first)->materialOverrides[0].value, overrideValue);

                         ASSERT_TRUE(operations.undo(scene, clearColor));
                         EXPECT_FALSE(operations.isDirty());
                         EXPECT_EQ(scene.find(first)->transform.position(), initialPosition);
                         EXPECT_EQ(scene.find(first)->model, newModel);
                         const auto cleanReload = operations.reloadModel(scene, GLTF);
                         ASSERT_TRUE(cleanReload) << operations.message();
                         EXPECT_GT(cleanReload->updatedHistorySnapshots, 1u);
                         EXPECT_FALSE(operations.isDirty());
                         const auto latestModel = scene.find(first)->model;
                         EXPECT_NE(latestModel, newModel);
                         ASSERT_TRUE(operations.redo(scene, clearColor));
                         EXPECT_EQ(scene.find(first)->transform.position(), moved);
                         EXPECT_EQ(scene.find(first)->model, latestModel);
                         const auto redoCompiled = scene.find(first)->materialOverrides[0].compiled;
                         EXPECT_NE(redoCompiled, newCompiled);
                         ASSERT_TRUE(operations.undo(scene, clearColor));
                         const auto beforeFailure = scene.find(first)->materialOverrides[0].compiled;

                         const std::string materialName = "\"name\": \"Direction\",";
                         const auto material = modelText.find(materialName);
                         ASSERT_NE(material, std::string::npos);
                         modelText.insert(material + materialName.size(),
                                          R"("extensions":{"KHR_materials_unlit":{}},)");
                         modelText.insert(1, R"("extensionsUsed":["KHR_materials_unlit"],)");
                         std::ofstream(modelFile, std::ios::binary) << modelText;
                         EXPECT_FALSE(operations.reloadModel(scene, GLTF));
                         EXPECT_TRUE(operations.messageError());
                         EXPECT_NE(operations.message().find("material slot 0"), std::string::npos)
                             << operations.message();
                         EXPECT_NE(operations.message().find("not PBR"), std::string::npos) << operations.message();
                         EXPECT_FALSE(operations.isDirty());
                         EXPECT_EQ(operations.cachedModels(), cached);
                         EXPECT_EQ(scene.find(first)->model, latestModel);
                         EXPECT_EQ(scene.find(child)->model, latestModel);
                         EXPECT_EQ(scene.find(first)->materialOverrides[0].compiled, beforeFailure);
                         ASSERT_TRUE(operations.redo(scene, clearColor));
                         EXPECT_EQ(scene.find(first)->model, latestModel);
                         EXPECT_EQ(scene.find(first)->materialOverrides[0].compiled, redoCompiled);
                         ASSERT_TRUE(operations.addModel(scene, clearColor, GLTF));
                         ASSERT_TRUE(operations.setEntityShading(scene, clearColor, Render::ShadingMode::Pbr));
                         EXPECT_EQ(scene.find(operations.selected())->model, latestModel);
                     }, {}, {}});
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, NewVirtualModelsShareAndFailuresPreserveEditingStateUntilRetry)
    {
        copyShowcaseModels();
        fs::copy("assets/models/minimal_gltf", "assets/models/imported_gltf", fs::copy_options::recursive);
        fs::copy("assets/models/minimal_obj", "assets/models/imported_obj", fs::copy_options::recursive);
        Editor::EditorApp session(options());
        bool uiVerified = false;
        session.run(
            {[&](auto& app) {
                 Editor::EditorScene editor;
                 editor.initialize(app);
                 editor.controller().select(app.scene().entities()[0].id);
                 const auto retry = [&](const char* model, const char* dep, const char* reason) {
                     const auto selected = editor.controller().selected();
                     const auto size = app.scene().entities().size();
                     const auto cached = editor.controller().cachedModels();
                     const std::string file(editor.controller().scenePath());
                     EXPECT_FALSE(editor.controller().addModel(app, model));
                     EXPECT_EQ(editor.controller().selected(), selected);
                     EXPECT_EQ(editor.controller().scenePath(), file);
                     EXPECT_EQ(app.scene().entities().size(), size);
                     EXPECT_EQ(editor.controller().cachedModels(), cached);
                     EXPECT_NE(editor.controller().message().find(model), std::string::npos);
                     EXPECT_NE(editor.controller().message().find(reason), std::string::npos) << editor.controller().message();
                     fs::remove(dep);
                     fs::rename(std::string(dep) + ".backup", dep);
                     ASSERT_TRUE(editor.controller().addModel(app, model)) << editor.controller().message();
                     const auto first = editor.controller().selected();
                     EXPECT_EQ(app.scene().find(first)->name, "model");
                     const auto shared = app.scene().find(first)->model;
                     ASSERT_TRUE(editor.controller().addModel(app, model));
                     EXPECT_NE(first, editor.controller().selected());
                     EXPECT_EQ(app.scene().find(editor.controller().selected())->model, shared);
                     EXPECT_EQ(editor.controller().cachedModels(), cached + 1);
                 };
                 fs::rename("assets/models/imported_gltf/geometry/mesh.bin",
                            "assets/models/imported_gltf/geometry/mesh.bin.backup");
                 retry("models/imported_gltf/model.gltf", "assets/models/imported_gltf/geometry/mesh.bin", "mesh.bin");
                 fs::rename("assets/models/imported_obj/materials/model.mtl",
                            "assets/models/imported_obj/materials/model.mtl.backup");
                 retry("models/imported_obj/model.obj", "assets/models/imported_obj/materials/model.mtl", "model.mtl");
                 fs::copy("assets/models/minimal_gltf", "assets/models/bad_json", fs::copy_options::recursive);
                 fs::copy_file("assets/models/bad_json/model.gltf", "assets/models/bad_json/model.gltf.backup");
                 std::ofstream("assets/models/bad_json/model.gltf") << "{invalid";
                 retry("models/bad_json/model.gltf", "assets/models/bad_json/model.gltf", "Invalid glTF JSON");
                 fs::copy("assets/models/minimal_gltf", "assets/models/missing_png", fs::copy_options::recursive);
                 fs::rename(std::string("assets/") + PNG, std::string("assets/") + PNG + ".backup");
                 retry("models/missing_png/model.gltf", "assets/textures/direction_rgba.png", "direction_rgba.png");
                 ASSERT_TRUE(editor.controller().save(app, "new-models.json"));
                 const auto desc = Scene::readScene(app.fileIO(), "new-models.json");
                 EXPECT_EQ(desc.entities.back().model->path(), "models/missing_png/model.gltf");
                 EXPECT_EQ(desc.entities.back().model->options(),
                           app.scene().entities().back().model->source().options());
             },
             {},
             [&](auto& app) {
                 if (uiVerified)
                     return;
                 uiVerified = true;
                 // 在同一会话 ui() 中补充验证 save/load/clear 后同帧 extractSceneFrame 与损坏文件失败保留语义。
                 Editor::EditorScene editor;
                 editor.initialize(app);
                 EditorTest::setSharedEditorScene(app, editor, false);
                 const auto original = app.scene().entities()[0].id;
                 const Scene::Transform edited({2, 1, 0}, {1, 0, 0, 0}, {-2, 0, 3});
                 ASSERT_TRUE(app.scene().setTransform(original, edited));
                 ASSERT_TRUE(editor.controller().save(app, "same-frame.json"));
                 app.scene().setTransform(original, Scene::Transform{});
                 ASSERT_TRUE(editor.controller().load(app, "same-frame.json"));
                 EXPECT_TRUE(app.scene().find(original) == nullptr && !editor.controller().selected().valid());
                 const auto sameFrame = Scene::extractSceneFrame(app.scene(), {640, 480}, false);
                 ASSERT_TRUE(sameFrame);
                 EXPECT_EQ(sameFrame->draws[0].model, edited.matrix() * app.scene().entities()[0].model->draws()[0].model);

                 auto invalidModel = Scene::captureScene(app.scene(), app.clearColor());
                 invalidModel.entities[0].model = Model::ModelReference("models/missing.gltf");
                 Scene::writeScene(app.fileIO(), "missing-model.json", invalidModel);
                 EXPECT_TRUE(!editor.controller().load(app, "missing-model.json") && editor.controller().scenePath() == "same-frame.json" &&
                             app.scene().entities().size() == 2u);

                 editor.controller().clear(app);
                 const auto cleared = Scene::extractSceneFrame(app.scene(), {640, 480});
                 ASSERT_TRUE(cleared && cleared->draws.empty());
                 app.requestExit();
             }});
        EXPECT_TRUE(uiVerified);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, UnsavedChangesDialogGuardsDirtyStateOpenClearExitAndWindowClose)
    {
        copyShowcaseModels();
        const auto cfg = options(false, 1280, 800);
        {
            Editor::EditorApp session(cfg);
            Editor::EditorScene editor;
            int frame = 0;
            session.run({[&](auto& app) {
                             editor.initialize(app, "assets/scenes/mixed.json");
                             EXPECT_FALSE(editor.controller().isDirty());
                             EXPECT_EQ(editor.controller().statusText().find(" * |"), std::string::npos);
                             editor.controller().requestClose(app);
                             EXPECT_FALSE(app.window().shouldClose());
                             editor.controller().requestOpen(app);
                             EXPECT_EQ(ImGui::FindWindowByName("Unsaved changes"), nullptr);
                             editor.controller().cancelFileAction();
                         },
                         [&](auto& app, const auto&) {
                             if (++frame > 40) { ADD_FAILURE() << "未保存拦截超时"; app.requestExit(); return; }
                             if (frame == 2)
                             {
                                 ASSERT_TRUE(editor.controller().addModel(app, GLTF));
                                 EXPECT_TRUE(editor.controller().isDirty() && editor.controller().statusText().find("assets/scenes/mixed.json * |") != std::string::npos);
                                 editor.controller().requestOpen(app);
                             }
                             else if (frame == 5) { EXPECT_TRUE(ImGui::FindWindowByName("Open scene") == nullptr && editor.controller().isDirty()); editor.controller().requestClear(app); }
                             else if (frame == 8)
                             {
                                 EXPECT_TRUE(app.scene().entities().empty());
                                 ASSERT_TRUE(editor.controller().load(app, "assets/scenes/mixed.json"));
                                 EXPECT_TRUE(!editor.controller().isDirty() && editor.controller().statusText().find(" * |") == std::string::npos);
                                 ASSERT_TRUE(editor.controller().save(app, "guarded-work.json"));
                                 ASSERT_TRUE(editor.controller().addModel(app, GLTF));
                                 EXPECT_TRUE(editor.controller().isDirty());
                                 editor.controller().requestOpen(app);
                             }
                             else if (frame == 11) { EXPECT_TRUE(!editor.controller().isDirty() && ImGui::FindWindowByName("Open scene") != nullptr); editor.controller().cancelFileAction(); }
                             else if (frame >= 13) app.requestExit();
                         },
                         [&](auto& app) {
                             if (frame == 4) activateWindowButton("Unsaved changes", "Cancel");
                             else if (frame == 7) activateWindowButton("Unsaved changes", "Discard");
                             else if (frame == 10) activateWindowButton("Unsaved changes", "Save");
                             editor.ui(app);
                         },
                         [&](auto& app) { editor.controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                         [&](auto& app) { editor.layout(app); },
                         [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_EQ(frame, 13);
        }
        {
            Editor::EditorApp closeSession(cfg);
            Editor::EditorScene closeEditor;
            int closeFrame = 0;
            bool closeSaved = false;
            closeSession.run({[&](auto& app) {
                                  closeEditor.initialize(app, "");
                                  EXPECT_TRUE(closeEditor.controller().scenePath().empty() && !closeEditor.controller().isDirty());
                                  ASSERT_TRUE(closeEditor.controller().addModel(app, GLTF));
                                  EXPECT_TRUE(closeEditor.controller().isDirty());
                                  EXPECT_NE(closeEditor.controller().statusText().find("(unsaved) * |"), std::string::npos);
                              },
                              [&](auto& app, const auto&) {
                                  if (++closeFrame > 40) { ADD_FAILURE() << "WM_CLOSE 拦截超时"; app.requestExit(); return; }
                                  if (closeFrame == 2 || closeFrame == 7)
                                      PostMessageW(glfwGetWin32Window(static_cast<GLFWwindow*>(app.window().getNativeHandle())), WM_CLOSE, 0, 0);
                              },
                              [&](auto& app) {
                                  if (closeFrame == 4 || closeFrame == 9) activateWindowButton("Unsaved changes", "Save");
                                  else if (closeFrame == 6) activateWindowButton("Save scene as", "Cancel");
                                  else if (closeFrame == 11) { closeEditor.controller().operationPath("saved-on-close.json"); activateWindowButton("Save scene as", "Save"); closeSaved = true; }
                                  closeEditor.ui(app);
                              },
                              [&](auto& app) { closeEditor.controller().cancelInteraction(app); },
                              [&](auto& app, auto extent, const auto& input) { closeEditor.input(app, extent, input); },
                              [&](auto& app) { closeEditor.layout(app); }, [&](auto& app) { closeEditor.controller().requestClose(app); }});
            EXPECT_TRUE(closeSaved && !closeEditor.controller().isDirty() && fs::exists("saved-on-close.json") && closeEditor.controller().scenePath() == "saved-on-close.json");
        }
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, ConfirmOpenRechecksDocumentRevisionAndResumesSelectedTarget)
    {
        copyShowcaseModels();
        constexpr auto source = "edited-scene.json";
        constexpr auto target = "assets/scenes/shadows.json";
        Editor::EditorScene editor;
        Editor::EditorApp session(options());
        bool done = false;
        session.run({[&](auto& app) {
                         app.requestExit();
                         editor.initialize(app, "assets/scenes/mixed.json");
                         auto& controller = editor.controller();
                         ASSERT_TRUE(controller.save(app, source));
                         ASSERT_FALSE(app.scene().entities().empty());
                         auto active = app.scene().entities().front().id;
                         const auto chooseTarget = [&]() {
                             controller.operationPath(target);
                             EXPECT_FALSE(controller.confirmFileAction(app));
                             EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::Open);
                             EXPECT_EQ(controller.fileAction(), Editor::FileAction::None);
                             EXPECT_EQ(controller.scenePath(), source);
                             EXPECT_TRUE(controller.isDirty());
                         };
                         const auto rename = [&](std::string name) {
                             controller.select(active);
                             return controller.operations().rename(app.scene(), app.clearColor(), std::move(name));
                         };

                         controller.requestOpen(app);
                         EXPECT_EQ(controller.fileAction(), Editor::FileAction::Open);
                         controller.select(active);
                         ASSERT_TRUE(controller.beginPanelTransaction(app, Editor::PanelTransactionKind::Entity));
                         ASSERT_TRUE(controller.operations().rename(app.scene(), app.clearColor(), "first edit"));
                         EXPECT_FALSE(controller.isDirty());
                         chooseTarget();
                         controller.cancelPendingAction();
                         ASSERT_NE(app.scene().find(active), nullptr);
                         EXPECT_EQ(app.scene().find(active)->name, "first edit");
                         EXPECT_TRUE(controller.canUndo());

                         controller.requestOpen(app);
                         controller.discardPendingAction(app);
                         ASSERT_EQ(controller.fileAction(), Editor::FileAction::Open);
                         ASSERT_TRUE(rename("edit after discard"));
                         chooseTarget();
                         const auto before = Scene::readScene(app.fileIO(), source);
                         {
                             auto lock = app.fileIO().open(source, FileIO::OpenMode::Read);
                             ASSERT_TRUE(lock);
                             controller.resolveUnsavedSave(app);
                             EXPECT_TRUE(controller.messageError());
                             EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::Open);
                             EXPECT_EQ(controller.fileAction(), Editor::FileAction::None);
                             EXPECT_EQ(controller.scenePath(), source);
                             ASSERT_NE(app.scene().find(active), nullptr);
                             EXPECT_EQ(app.scene().find(active)->name, "edit after discard");
                             EXPECT_TRUE(controller.isDirty());
                             EXPECT_TRUE(controller.canUndo());
                         }
                         EXPECT_EQ(Scene::encodeScene(Scene::readScene(app.fileIO(), source)),
                                   Scene::encodeScene(before));

                         controller.resolveUnsavedSave(app);
                         EXPECT_EQ(controller.scenePath(), target);
                         EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
                         EXPECT_FALSE(controller.canUndo());
                         EXPECT_EQ(Scene::readScene(app.fileIO(), source).entities.front().name,
                                   "edit after discard");

                         ASSERT_TRUE(controller.load(app, source));
                         active = app.scene().entities().front().id;
                         controller.requestOpen(app);
                         ASSERT_TRUE(rename("discard this edit"));
                         chooseTarget();
                         controller.discardPendingAction(app);
                         EXPECT_EQ(controller.scenePath(), target);
                         EXPECT_EQ(Scene::readScene(app.fileIO(), source).entities.front().name,
                                   "edit after discard");

                         ASSERT_TRUE(controller.load(app, source));
                         active = app.scene().entities().front().id;
                         ASSERT_TRUE(rename("edit before opening recent"));
                         controller.requestOpen(app);
                         controller.discardPendingAction(app);
                         controller.requestOpenRecent(app, target);
                         EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::Open);
                         EXPECT_EQ(controller.scenePath(), source);
                         controller.discardPendingAction(app);
                         EXPECT_EQ(controller.scenePath(), target);

                         Editor::EditorController untitled;
                         untitled.initialize(app, "");
                         untitled.requestOpen(app);
                         const auto untitledEntity = app.scene().entities().front().id;
                         untitled.select(untitledEntity);
                         ASSERT_TRUE(untitled.operations().rename(app.scene(), app.clearColor(), "save as first"));
                         untitled.operationPath(target);
                         EXPECT_FALSE(untitled.confirmFileAction(app));
                         untitled.resolveUnsavedSave(app);
                         ASSERT_EQ(untitled.fileAction(), Editor::FileAction::SaveAs);
                         EXPECT_EQ(untitled.pathBufferData().front(), '\0');
                         untitled.operationPath("missing-save-directory/saved-before-opening.json");
                         EXPECT_FALSE(untitled.confirmFileAction(app));
                         EXPECT_TRUE(untitled.messageError());
                         EXPECT_EQ(untitled.fileAction(), Editor::FileAction::SaveAs);
                         EXPECT_EQ(untitled.pendingAction(), Editor::PendingAction::Open);
                         EXPECT_TRUE(untitled.pendingSaveAs());
                         EXPECT_TRUE(untitled.isDirty());
                         EXPECT_TRUE(untitled.canUndo());
                         ASSERT_NE(app.scene().find(untitledEntity), nullptr);
                         EXPECT_EQ(app.scene().find(untitledEntity)->name, "save as first");

                         untitled.operationPath("saved-before-opening.json");
                         ASSERT_TRUE(untitled.confirmFileAction(app));
                         EXPECT_EQ(untitled.scenePath(), target);
                         EXPECT_EQ(untitled.pendingAction(), Editor::PendingAction::None);
                         EXPECT_EQ(Scene::readScene(app.fileIO(), "saved-before-opening.json").entities.front().name,
                                   "save as first");
                         done = true;
                     }});
        EXPECT_TRUE(done);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, HistoryStackFramesAndShadowCastersProtectCollectUnusedUntilLoad)
    {
        copyShowcaseModels();
        using Review = Render::Detail::RendererReviewAccess;
        auto state = std::make_shared<Lifetime>();
        Editor::EditorApp session(options(), std::make_unique<TrackedFileIO>(state));
        auto editor = std::make_shared<Editor::EditorScene>();
        int frame = 0;
        Review::ResourceCounts baseline{};
        std::weak_ptr<const Model::PreparedModel> removed;
        Render::Mesh mesh;
        Scene::EntityId source;
        session.run(
            {[&](auto& app) {
                 editor->initialize(app, "assets/scenes/shadows.json");
                 app.shadowSettings().enabled = true;
                 baseline = Review::resourceCounts(app.renderer());
             },
             [&](auto& app, const auto&) { if (++frame >= 5) app.requestExit(); },
             [&](auto& app) {
                 editor->ui(app);
                 if (frame == 1)
                 {
                     ASSERT_TRUE(editor->controller().addModel(app, GLTF));
                     source = editor->controller().selected();
                     const auto model = app.scene().find(source)->model;
                     removed = model;
                     mesh = model->meshes()[0];
                     EXPECT_EQ(editor->controller().cachedModels(), 4u);
                     const auto duplicate = editor->controller().duplicateSelected(app);
                     EXPECT_EQ(app.scene().find(duplicate)->model, model);
                     EXPECT_EQ(editor->controller().collectUnusedModels(), 0u);
                 }
                 else if (frame == 2)
                 {
                     // 独家边界 #4：删除实例后历史栈 + 阴影投射仍保护模型，Undo 恢复 0 打开/上传，并保持当前帧在 GPU 槽中。
                     editor->controller().deleteSelected(app);
                     editor->controller().select(source);
                     editor->controller().deleteSelected(app);
                     EXPECT_EQ(editor->controller().collectUnusedModels(), 0u);
                     EXPECT_FALSE(removed.expired());
                     EXPECT_TRUE(mesh.valid());
                     EXPECT_GT(Review::resourceCounts(app.renderer()).meshes, baseline.meshes);
                     const auto snap = Scene::extractSceneFrame(app.scene(), {384, 256}, true, app.shadowSettings());
                     ASSERT_TRUE(snap && !snap->shadowDraws.empty());
                     const auto opens = state->opens, uploads = count("Uploaded mesh:");
                     ASSERT_TRUE(editor->controller().undo(app));
                     ASSERT_NE(app.scene().find(source), nullptr);
                     EXPECT_EQ(state->opens, opens);
                     EXPECT_EQ(count("Uploaded mesh:"), uploads);
                 }
                 else if (frame == 3)
                 {
                     editor->controller().select(source);
                     editor->controller().deleteSelected(app);
                     EXPECT_FALSE(editor->controller().load(app, "missing-scene.json"));
                     EXPECT_FALSE(editor->controller().save(app, "missing-dir/bad.json"));
                     EXPECT_TRUE(editor->controller().canUndo());

                     // loadScene 清空历史栈使 GLTF+ground 可清理，飞行中 GPU 槽仍保活 mesh 直至 waitForFrames。
                     ASSERT_TRUE(editor->controller().load(app, "assets/scenes/mixed.json"));
                     EXPECT_FALSE(editor->controller().canUndo() || editor->controller().canRedo() || editor->controller().isDirty());
                     EXPECT_EQ(editor->controller().collectUnusedModels(), 2u);
                     EXPECT_TRUE(removed.expired());
                     EXPECT_EQ(editor->controller().cachedModels(), 2u);
                     EXPECT_TRUE(mesh.valid());
                     Review::waitForFrames(app.renderer());
                     EXPECT_FALSE(mesh.valid());
                 }
                 else if (frame == 4)
                 {
                     ASSERT_TRUE(editor->controller().addModel(app, GLTF));
                     EXPECT_EQ(editor->controller().cachedModels(), 3u);
                     editor->controller().deleteSelected(app);
                     EXPECT_EQ(editor->controller().collectUnusedModels(), 0u);
                     const auto otherId = app.scene().entities().front().id;
                     for (size_t s = 0; s < Editor::EditorOperations::MAX_HISTORY; ++s)
                         ASSERT_TRUE(app.scene().setTransform(otherId, Scene::Transform({float(s + 1), 0, 0})));
                     editor->controller().clear(app);
                     EXPECT_EQ(editor->controller().collectUnusedModels(), 0u);
                     ASSERT_TRUE(editor->controller().save(app, "empty-history-reset.json"));
                     ASSERT_TRUE(editor->controller().load(app, "empty-history-reset.json"));
                     EXPECT_EQ(editor->controller().collectUnusedModels(), 3u);
                     EXPECT_EQ(editor->controller().cachedModels(), 0u);
                     Review::waitForFrames(app.renderer());
                     const auto empty = Review::resourceCounts(app.renderer());
                     EXPECT_TRUE(empty.meshes == 0u && empty.textures == 0u && empty.materials == 0u);
                 }
             },
             {}, {}, [editor](auto& app) { editor->layout(app); }});
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, StartupFailuresRouteGuardsAndShaderErrorCleanup)
    {
        {
            const auto type = static_cast<ResourceType>(0x12345678);
            auto& manager = ResourceManager::instance();
            auto destroyed = std::make_shared<bool>(false);
            manager.registerLoader(type, std::make_unique<OriginalLoader>(type, destroyed));
            auto state = std::make_shared<Lifetime>();
            EXPECT_THROW(Editor::EditorApp(options(), std::make_unique<TrackedFileIO>(state)), Error::Exception);
            EXPECT_TRUE(state->ioDestroyed && !state->routesEmptyAtIoClose && !*destroyed && manager.hasLoader(type));
            EXPECT_FALSE(manager.hasLoader(ResourceType::SHADER) || manager.hasLoader(ResourceType::TEXTURE) ||
                         manager.hasLoader(ResourceType::MODEL));
            { const auto hold = manager.hold<OriginalResource>(type, "original.txt"); ASSERT_TRUE(hold); EXPECT_EQ(hold.get<OriginalResource>()->type(), type); }
            manager.reset();
            EXPECT_TRUE(*destroyed);
        }
        EXPECT_EQ(count("Created Vulkan"), 0u);
        {
            auto state = std::make_shared<Lifetime>();
            auto cfg = options(); cfg.vertexShader = "shaders/missing.vert.spv";
            EXPECT_THROW(Editor::EditorApp(cfg, std::make_unique<TrackedFileIO>(state)), Error::Exception);
            closed(state); unloaded(ResourceType::SHADER, "shaders/missing.vert.spv"); unloaded(ResourceType::SHADER, "shaders/cube.frag.spv");
        }
        {
            auto io = NativeIO::createPlatformFileIO();
            Scene::SceneDescription desc;
            desc.entities.push_back({Model::ModelReference("models/missing.gltf"), Scene::Transform{}, true});
            Scene::writeScene(*io, "missing-model-scene.json", desc);
            auto state = std::make_shared<Lifetime>();
            Editor::EditorApp session(options(), std::make_unique<TrackedFileIO>(state));
            auto callbacks = Editor::makeCallbacks("missing-model-scene.json");
            int updates = 0; callbacks.update = [&](auto&, const auto&) { ++updates; };
            EXPECT_THROW(session.run(std::move(callbacks)), Error::Exception);
            EXPECT_TRUE(updates == 0 && !session.isOpen());
            closed(state);
        }
        {
            const fs::path shadowSrc = "assets/shaders/shadow.vert.spv", shadowBak = "assets/shaders/shadow.vert.spv.bak";
            fs::rename(shadowSrc, shadowBak);
            Editor::EditorApp session(options());
            EXPECT_THROW(session.run({[](auto& app) { app.shadowSettings().enabled = true; }, {}, {}, {}, {}, [](auto& app) { app.sceneViewport("Scene"); }}),
                         Error::Exception);
            EXPECT_TRUE(!session.isOpen() && ResourceManager::instance().loadersEmpty());
            fs::rename(shadowBak, shadowSrc);
        }
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, InspectorTabSwitchCommitsEditsAcrossViewportToolbarAndUndo)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720));
        Editor::EditorScene editor;
        Scene::EntityId selected;
        Scene::EntityId other;
        Scene::Transform originalTransform;
        Render::DisplaySettings originalDisplay;
        int step = 0;
        int frame = 0;
        auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
        auto hooks = hookWindowCallbacks(handle);
        session.run({[&](auto& app) {
                         editor.initialize(app, "assets/scenes/shadows.json");
                         selected = app.scene().entities().front().id;
                         other = app.scene().entities()[1].id;
                         editor.controller().select(app, selected);
                         originalTransform = app.scene().find(selected)->transform;
                         originalDisplay = app.scene().display();
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 40)
                         {
                             ADD_FAILURE() << "检查器切页超时 step=" << step;
                             app.requestExit();
                             return;
                         }
                         auto* inspector = ImGui::FindWindowByName("Properties");
                         if (!inspector || frame < 5)
                             return;
                         hooks.focus(handle, GLFW_TRUE);
                         auto& controller = editor.controller();
                         auto& operations = controller.operations();
                         if (step == 0 && inspectorTabVisible(*inspector, InspectorTab::Object))
                         {
                             EXPECT_EQ(ImGui::FindWindowByName("Material"), nullptr);
                             ASSERT_TRUE(controller.beginPanelTransaction(app, Editor::PanelTransactionKind::Entity));
                             auto edited = originalTransform;
                             for (float offset : {0.125f, 0.25f})
                             {
                                 edited.setPosition(originalTransform.position() + glm::vec3(offset, 0.0f, 0.0f));
                                 ASSERT_TRUE(operations.setTransform(app.scene(), app.clearColor(), edited));
                             }
                             EXPECT_FALSE(controller.canUndo());
                             EXPECT_FALSE(selectInspectorTab(*inspector, InspectorTab::Scene));
                             ++step;
                         }
                         else if (step == 1 && inspectorTabVisible(*inspector, InspectorTab::Scene))
                         {
                             EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::None);
                             EXPECT_TRUE(controller.isDirty());
                             ImGui::ActivateItemByID(ImGui::FindWindowByName("Scene")->GetID("###viewport-rotate"));
                             ASSERT_TRUE(controller.beginPanelTransaction(app, Editor::PanelTransactionKind::Display));
                             auto edited = originalDisplay;
                             for (float ev : {0.5f, 1.0f})
                             {
                                 edited.exposureEv = ev;
                                 ASSERT_TRUE(operations.setDisplay(app.scene(), app.clearColor(), edited));
                             }
                             EXPECT_FALSE(selectInspectorTab(*inspector, InspectorTab::Object));
                             ++step;
                         }
                         else if (step == 2 && inspectorTabVisible(*inspector, InspectorTab::Object))
                         {
                             EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::None);
                             EXPECT_EQ(controller.gizmoMode(), Editor::GizmoMode::Rotate);
                             EXPECT_FLOAT_EQ(app.scene().display().exposureEv, 1.0f);
                             ASSERT_TRUE(controller.undo(app));
                             EXPECT_EQ(app.scene().display(), originalDisplay);
                             EXPECT_NE(app.scene().find(selected)->transform.position(), originalTransform.position());
                             ASSERT_TRUE(controller.undo(app));
                             EXPECT_EQ(app.scene().find(selected)->transform.position(), originalTransform.position());
                             EXPECT_FALSE(controller.isDirty());
                             ASSERT_TRUE(controller.redo(app));
                             ASSERT_TRUE(controller.redo(app));
                             EXPECT_FLOAT_EQ(app.scene().display().exposureEv, 1.0f);
                             ASSERT_TRUE(controller.beginPanelTransaction(app, Editor::PanelTransactionKind::Entity));
                             ASSERT_TRUE(operations.setTransform(app.scene(), app.clearColor(), originalTransform));
                             operations.selectMany(std::array{selected, other}, selected);
                             ++step;
                         }
                         else if (step == 3)
                         {
                             EXPECT_TRUE(inspectorTabVisible(*inspector, InspectorTab::Object));
                             EXPECT_EQ(controller.selectedEntities().size(), 2u);
                             EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::None);
                             ASSERT_TRUE(controller.undo(app));
                             EXPECT_NE(app.scene().find(selected)->transform.position(), originalTransform.position());
                             ++step;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 4);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, WorkspacePersistsDockingResetAndStartupCustomScene)
    {
        copyShowcaseModels();
        float savedRightWidth = 0.0f;
        for (int pass = 0; pass < 2; ++pass)
        {
            Editor::EditorApp session(options(false, pass ? 1280 : 1920, pass ? 720 : 1080));
            auto demo = std::make_shared<Editor::EditorScene>();
            int frame = 0;
            session.run({[demo](auto& app) { demo->initialize(app); demo->controller().select(app.scene().entities()[0].id); },
                         [&](auto& app, const auto&) { if (++frame >= 8) app.requestExit(); },
                         [&, demo](auto& app) {
                             demo->ui(app);
                             if (frame == 2) ImGui::SetWindowFocus("Assets");
                             for (const char* name : {"Objects", "Assets", "Console", "Properties", "Scene"})
                             { const auto* p = ImGui::FindWindowByName(name); ASSERT_NE(p, nullptr); EXPECT_NE(p->DockId, 0u) << name; }
                             EXPECT_TRUE(ImGui::FindWindowByName("Files") == nullptr && ImGui::FindWindowByName("Status") == nullptr);
                             if (frame == 5 || (pass && frame > 5))
                             {
                                 const auto size = ImGui::GetMainViewport()->Size;
                                 const auto* left = ImGui::FindWindowByName("Objects")->DockNode;
                                 const auto* right = ImGui::FindWindowByName("Properties")->DockNode;
                                 const auto* scene = ImGui::FindWindowByName("Scene")->DockNode;
                                 const auto* bottom = ImGui::FindWindowByName("Assets")->DockNode;
                                 ASSERT_TRUE(left && right && scene && bottom);
                                 EXPECT_EQ(bottom, ImGui::FindWindowByName("Console")->DockNode);
                                 EXPECT_EQ(scene->ParentNode, bottom->ParentNode);
                                 EXPECT_LT(left->Pos.x, scene->Pos.x);
                                 EXPECT_GT(right->Pos.x, scene->Pos.x);
                                 EXPECT_GT(bottom->Pos.y, scene->Pos.y);
                                 const auto workSize = ImGui::GetMainViewport()->WorkSize;
                                 const auto split = Editor::defaultWorkspaceSplit(workSize.x, workSize.y);
                                 EXPECT_NEAR(left->Size.x, workSize.x * split.left, 4.0f);
                                 EXPECT_NEAR(right->Size.x, (workSize.x - left->Size.x) * split.right, 4.0f);
                                 EXPECT_NEAR(bottom->Size.y, workSize.y * split.bottom, 4.0f);
                                 const float minHeightRatio = pass ? 0.24f : 0.39f;
                                 EXPECT_TRUE(app.viewportRegion().size.y > size.y * minHeightRatio &&
                                             app.viewportRegion().size.x > size.x * 0.32f);
                             }
                             if (frame == 3)
                             {
                                 if (pass)
                                     EXPECT_NEAR(ImGui::FindWindowByName("Properties")->DockNode->Size.x,
                                                 savedRightWidth, 2.0f);
                                 const auto n = app.scene().entities().size();
                                 demo->restoreLayout();
                                 EXPECT_EQ(app.scene().entities().size(), n);
                             }
                             if (!pass && frame == 6)
                                 ImGui::FindWindowByName("Properties")->DockNode->SizeRef.x += 48.0f;
                             if (frame == 7)
                             {
                                 if (!pass)
                                     savedRightWidth = ImGui::FindWindowByName("Properties")->DockNode->Size.x;
                                 ImGui::SaveIniSettingsToDisk("incubator-editor-layout.ini");
                             }
                             glfwWaitEventsTimeout(0.04);
                         },
                         {}, {}, [demo](auto& app) { demo->layout(app); }});
            EXPECT_TRUE(fs::exists("incubator-editor-layout.ini"));
        }

        ResourceRegistry::instance().clear();
        auto io = NativeIO::createPlatformFileIO();
        Scene::SceneDescription content;
        content.entities = {{Model::ModelReference(GLTF), Scene::Transform({1, 2, 0}), false},
                            {std::nullopt, Scene::Transform({4, 5, 6}), true}};
        content.camera = Scene::Camera({0, 1, 9});
        content.lighting = {{0, -2, -3}, {0.2f, 0.6f, 0.8f}, 2, 0.3f};
        content.clearColor = {0.2f, 0.3f, 0.4f, 1};
        Scene::writeScene(*io, "custom-scene.json", content);
        std::ofstream("incubator.json") << R"({"window":{"title":"配置窗口","width":640,"height":480},"startupScene":"custom-scene.json"})";
        auto cfg = App::readStartupConfig(*io);
        cfg.options.window.visible = false;
        cfg.options.validation = Render::RendererValidationMode::Required;
        Editor::EditorApp session(cfg.options, std::move(io));
        session.run({[&](auto& app) {
                         Editor::EditorScene demo;
                         demo.initialize(app, cfg.startupScene);
                         EXPECT_TRUE(demo.controller().scenePath() == "custom-scene.json" && app.scene().entities().size() == 2u &&
                                     !app.scene().entities()[0].visible && app.scene().entities()[1].model == nullptr &&
                                     app.scene().camera().position() == content.camera.position() &&
                                     app.scene().lighting() == content.lighting && app.clearColor() == content.clearColor);
                         EXPECT_FALSE(ResourceRegistry::instance().lookup(ResourceType::MODEL, DEMO_GLTF).valid() ||
                                      ResourceRegistry::instance().lookup(ResourceType::MODEL, DEMO_OBJ).valid());
                         demo.controller().select(app.scene().entities()[0].id);
                         EXPECT_FALSE(demo.controller().load(app, "missing-scene.json"));
                         EXPECT_TRUE(demo.controller().scenePath() == "custom-scene.json" && demo.controller().selected().valid());
                         ASSERT_TRUE(demo.controller().save(app, "另存场景.json"));
                         EXPECT_EQ(demo.controller().scenePath(), "另存场景.json");
                         EXPECT_FALSE(demo.controller().save(app, "missing-directory/scene.json"));
                         EXPECT_EQ(demo.controller().scenePath(), "另存场景.json");
                         ASSERT_TRUE(demo.controller().load(app, "custom-scene.json"));
                         EXPECT_TRUE(demo.controller().scenePath() == "custom-scene.json" && !demo.controller().selected().valid());
                         app.requestExit();
                     },
                     {}, {}});
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, DetachingPanelsSizesFloatingWindowsOnceAndKeepsGroupedTabs)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1920, 1080));
        Editor::EditorScene editor;
        int frame = 0;
        session.run({[&](auto& app) { editor.initialize(app); },
                     [&](auto& app, const auto&) { if (++frame == 14) app.requestExit(); },
                     [&](auto& app) {
                         editor.ui(app);
                         auto* objects = ImGui::FindWindowByName("Objects");
                         auto* assets = ImGui::FindWindowByName("Assets");
                         auto* console = ImGui::FindWindowByName("Console");
                         if (frame == 5)
                         {
                             ASSERT_TRUE(objects && objects->DockNode && assets && assets->DockNode && console);
                             ASSERT_EQ(assets->DockNode, console->DockNode);
                             ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(), objects);
                             ImGui::DockContextQueueUndockNode(ImGui::GetCurrentContext(), assets->DockNode);
                         }
                         if (frame == 8)
                         {
                             EXPECT_EQ(objects->DockId, 0u);
                             EXPECT_NEAR(objects->SizeFull.x / objects->SizeFull.y, 19.0f / 20.0f, 0.02f);
                             ASSERT_TRUE(assets->DockNode && assets->DockNode->HostWindow);
                             EXPECT_EQ(assets->DockNode, console->DockNode);
                             EXPECT_TRUE(assets->DockNode->IsFloatingNode());
                             EXPECT_NEAR(assets->DockNode->Size.x / assets->DockNode->Size.y, 32.0f / 23.0f, 0.03f);
                             ImGui::SetWindowSize(objects, {410.0f, 330.0f});
                         }
                         if (frame == 11)
                         {
                             EXPECT_FLOAT_EQ(objects->SizeFull.x, 410.0f);
                             EXPECT_FLOAT_EQ(objects->SizeFull.y, 330.0f);
                             editor.restoreLayout();
                         }
                         if (frame == 13)
                         {
                             EXPECT_NE(objects->DockId, 0u);
                             EXPECT_NE(assets->DockId, 0u);
                             EXPECT_EQ(assets->DockId, console->DockId);
                         }
                     }, {}, {}, [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(frame, 14);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, NarrowDockedViewportFitsToolbarAndKeepsDisplayActionsReachable)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720));
        Editor::EditorScene editor;
        constexpr std::array actions{"Rotate (E)", "World (X)###gizmo-space", "Snap off###toolbar-snap",
                                     "Grid", "Selection bounds", "Shadow bounds", "Wireframe"};
        size_t action = 0;
        int frame = 0;
        bool narrowed = false;
        bool activated = false;
        bool verified = false;
        session.run({[&](auto& app) { editor.initialize(app); },
                     [&](auto& app, const auto&) {
                         if (++frame > 55)
                         {
                             ADD_FAILURE() << "窄视口工具条测试超时，当前菜单项 " << action;
                             app.requestExit();
                             return;
                         }
                         auto* scene = ImGui::FindWindowByName("Scene");
                         if (frame < 5 || !scene || !scene->DockNode || !app.sceneOutput().valid())
                             return;

                         const auto& region = app.viewportRegion();
                         EXPECT_GT(region.size.x, 0.0);
                         EXPECT_GT(region.size.y, 0.0);
                         EXPECT_GT(region.origin.y, scene->WorkRect.Min.y + ImGui::GetFrameHeight() * 0.5f);
                         EXPECT_LE(region.origin.x + region.size.x, scene->InnerRect.Max.x + 0.5f);
                         EXPECT_EQ(app.sceneOutput().extent(), app.sceneExtent());
                         if (!narrowed)
                         {
                             auto* properties = ImGui::FindWindowByName("Properties")->DockNode;
                             ASSERT_NE(properties, nullptr);
                             EXPECT_GT(scene->Size.x, 430.0f);
                             // 将右栏的参照宽度增至拖动分隔条后的位置，观察停靠树重新分配中央剩余宽度。
                             properties->SizeRef.x += scene->Size.x - 220.0f;
                             narrowed = true;
                             return;
                         }
                         if (scene->Size.x > 240.0f)
                             return;
                         if (activated)
                         {
                             activated = false;
                             ++action;
                         }
                         if (action == actions.size())
                         {
                             EXPECT_FLOAT_EQ(scene->ScrollMax.x, 0.0f);
                             EXPECT_FLOAT_EQ(scene->ScrollMax.y, 0.0f);
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Rotate);
                             EXPECT_EQ(editor.controller().gizmoSpace(), Editor::GizmoSpace::Local);
                             EXPECT_TRUE(editor.controller().snapSettings().enabled);
                             EXPECT_FALSE(editor.debugOptions().showGrid);
                             EXPECT_FALSE(editor.debugOptions().showSelectionBounds);
                             EXPECT_TRUE(editor.debugOptions().showShadowBounds);
                             EXPECT_EQ(app.wireframeEnabled(), app.renderer().wireframeSupported());
                             verified = true;
                             app.requestExit();
                             return;
                         }
                         auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                         if (popups.empty())
                         {
                             ImGui::ActivateItemByID(scene->GetID("###viewport-display"));
                         }
                         else if (auto* popup = popups.back().Window; popup && !popup->Hidden)
                         {
                             EXPECT_EQ(popups.back().PopupId, scene->GetID("Viewport display"));
                             ImGui::ActivateItemByID(ImHashStr("", 0, popup->GetID(actions[action])));
                             activated = true;
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {},
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_TRUE(verified);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, LocateSourceReopensAssetsAndScrollsOnlyOnce)
    {
        copyShowcaseModels();
        for (int i = 10; i < 42; ++i)
            std::ofstream(fs::path("assets/models/avocado/gltf") / (std::to_string(i) + "-fixture.txt"));
        Editor::EditorApp session(options(false, 1280, 720));
        Editor::EditorScene editor;
        std::string sourcePath;
        int step = 0;
        int frame = 0;
        session.run({[&](auto& app) {
                         editor.initialize(app, "assets/scenes/mixed.json");
                         const auto& target = app.scene().entities().front();
                         sourcePath = target.model->source().path();
                         editor.controller().select(app, target.id);
                         EXPECT_TRUE(editor.controller().browseDirectory("models/utah_teapot"));
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 55)
                         {
                             ADD_FAILURE() << "定位源资产测试超时 step=" << step;
                             app.requestExit();
                             return;
                         }
                         auto* assets = ImGui::FindWindowByName("Assets");
                         auto* props = ImGui::FindWindowByName("Properties");
                         if (frame < 5 || !assets || !props)
                             return;
                         const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                         if (step == 0)
                         {
                             auto* bar = ImGui::FindWindowByName("##MainMenuBar");
                             ImGui::ActivateItemByID(ImHashStr("", 0, ImHashStr("View", 0, bar->GetID("##MenuBar"))));
                             ++step;
                         }
                         else if (step == 1)
                         {
                             auto* popup = popups.empty() ? nullptr : popups.back().Window;
                             if (!popup || popup->Hidden)
                                 return;
                             ImGui::ActivateItemByID(ImHashStr("", 0, popup->GetID("Assets")));
                             ++step;
                         }
                         else if (step == 2)
                         {
                             EXPECT_FALSE(assets->Active);
                             ImGui::ActivateItemByID(inspectorItemId(*props, InspectorTab::Object, "Locate in Assets"));
                             ++step;
                         }
                         else
                         {
                             auto* table = ImGui::TableFindByID(assets->GetID("##assets"));
                             if (!assets->Active || assets->Hidden || !table || !table->InnerWindow)
                                 return;
                             EXPECT_EQ(editor.controller().focusedAssetPath(), sourcePath);
                             EXPECT_EQ(editor.controller().assetDirectory(), "models/avocado/gltf");
                             if (step == 3)
                             {
                                 if (table->InnerWindow->Scroll.y <= 0.0f)
                                     return;
                                 EXPECT_EQ(assets->DockNode->VisibleWindow, assets);
                                 ImGui::SetScrollY(table->InnerWindow, 0.0f);
                                 ++step;
                             }
                             else
                             {
                                 EXPECT_FLOAT_EQ(table->InnerWindow->Scroll.y, 0.0f);
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 ++step;
                                 app.requestExit();
                             }
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {}, [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 5);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, ViewMenuClosesAndRestoresDockedBottomPanels)
    {
        copyShowcaseModels();
        Editor::EditorApp session(options(false, 1280, 720));
        Editor::EditorScene editor;
        constexpr std::array actions{"Assets", "Console", "Assets", "Restore default layout"};
        size_t action = 0;
        int frame = 0;
        bool dispatched = false;
        session.run({[&](auto& app) { editor.initialize(app); },
                     [&](auto& app, const auto&) {
                         if (++frame > 50)
                         {
                             ADD_FAILURE() << "底栏开关测试超时，当前菜单项 " << action;
                             app.requestExit();
                             return;
                         }
                         auto* bar = ImGui::FindWindowByName("##MainMenuBar");
                         auto* assets = ImGui::FindWindowByName("Assets");
                         auto* console = ImGui::FindWindowByName("Console");
                         if (frame < 5 || !bar || !assets || !console)
                             return;
                         if (dispatched)
                         {
                             dispatched = false;
                             ++action;
                             EXPECT_EQ(assets->Active, action >= 3);
                             EXPECT_EQ(console->Active, action == 1 || action == 4);
                         }
                         if (action == actions.size())
                         {
                             EXPECT_NE(assets->DockId, 0u);
                             EXPECT_EQ(assets->DockId, console->DockId);
                             app.requestExit();
                             return;
                         }
                         auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
                         if (popups.empty())
                             ImGui::ActivateItemByID(ImHashStr("", 0, ImHashStr("View", 0, bar->GetID("##MenuBar"))));
                         else if (auto* popup = popups.back().Window; popup && !popup->Hidden)
                         {
                             ImGui::ActivateItemByID(ImHashStr("", 0, popup->GetID(actions[action])));
                             dispatched = true;
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {}, [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(action, actions.size());
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, InitializeUpdateUiCallbacksMinimizedAndExitLifecycle)
    {
        for (int phase = 0; phase < 3; ++phase)
        {
            auto state = std::make_shared<Lifetime>();
            Editor::EditorApp session(options(), std::make_unique<TrackedFileIO>(state));
            auto hold = std::make_shared<CallbackHold>(state);
            int updates = 0, uis = 0;
            Editor::Callbacks cb{[&, hold](auto& app) {
                                     auto m = Model::prepareModel(app.renderer(), GLTF);
                                     track(app, m, state);
                                     app.scene().createEntity(m);
                                     hold->cpu = ResourceManager::instance().hold<TextureResource>(ResourceType::TEXTURE, PNG);
                                     if (phase == 0) throw std::runtime_error("init fail");
                                 },
                                 [&, hold](auto&, const auto&) { ++updates; if (phase == 1) throw std::runtime_error("update fail"); },
                                 [&, hold](auto&) { ++uis; throw std::runtime_error("ui fail"); }};
            hold.reset();
            EXPECT_THROW(session.run(std::move(cb)), std::runtime_error);
            EXPECT_TRUE(!session.isOpen() && updates == (phase == 0 ? 0 : 1) && uis == (phase == 2 ? 1 : 0));
            closed(state);
            unloaded(ResourceType::MODEL, GLTF);
            unloaded(ResourceType::TEXTURE, PNG);
        }

        for (const int mode : {1, 2, 3})
        {
            auto state = std::make_shared<Lifetime>();
            int updates = 0, uis = 0;
            {
                Editor::EditorApp session(options(), std::make_unique<TrackedFileIO>(state));
                auto m = Model::prepareModel(session.renderer(), GLTF);
                track(session, m, state);
                session.scene().createEntity(m);
                m.reset();
                if (mode < 3)
                    session.run({{},
                                 [&](auto& app, const auto&) { if (++updates == 3 && mode == 1) app.window().setShouldClose(true); },
                                 [&](auto& app) { ++uis; if (mode == 2) app.requestExit(); }});
                else session.requestExit();
            }
            EXPECT_TRUE(updates == (mode == 1 ? 3 : mode == 2 ? 1 : 0) && uis == (mode == 1 ? 2 : mode == 2 ? 1 : 0));
            closed(state);
        }

        // 独家边界 #5：窗口最小化 (0x0) 期间持续推进 update(dt) 与逻辑，跳过 ui/layout，恢复新尺寸后重建交换链。
        {
            auto state = std::make_shared<Lifetime>();
            Editor::EditorApp session(options(true), std::make_unique<TrackedFileIO>(state));
            std::vector<Editor::FrameTime> times;
            std::vector<int> uiUpdates;
            int updates = 0, cancellations = 0;
            session.run({[&](auto& app) {
                             const auto m = Model::prepareModel(app.renderer(), GLTF);
                             track(app, m, state);
                             app.scene().setCamera(Scene::Camera({0, 0, 1}, {1, 0, 0, 0}, {glm::radians(90.0f), 0.1f, 10}));
                             app.scene().createEntity(m, Scene::Transform({0, 0, 0}, {1, 0, 0, 0}, glm::vec3(0.5f)));
                         },
                         [&](auto& app, const Editor::FrameTime& time) {
                             const int frame = updates++;
                             if (frame >= 30)
                             {
                                 ADD_FAILURE() << "Minimized lifecycle timeout";
                                 app.requestExit();
                                 return;
                             }
                             times.push_back(time);
                             EXPECT_GE(time.delta, Clock::Duration::zero());
                             if (times.size() > 1) EXPECT_EQ(time.delta, time.now - times[times.size() - 2].now);
                             app.scene().createEntity();
                             auto* handle = static_cast<GLFWwindow*>(app.window().getNativeHandle());
                             if (frame == 1)
                             {
                                 glfwIconifyWindow(handle);
                                 for (int i = 0; i < 100 && !app.window().isIconified(); ++i, glfwWaitEventsTimeout(0.005)) app.window().pollEvents();
                                 ASSERT_TRUE(app.window().isIconified());
                             }
                             else if (frame == 5)
                             {
                                 EXPECT_TRUE(uiUpdates == (std::vector<int>{0}) && app.scene().entities().size() == 7u);
                                 glfwRestoreWindow(handle);
                                 for (int i = 0; i < 100 && app.window().isIconified(); ++i, glfwWaitEventsTimeout(0.005)) app.window().pollEvents();
                                 ASSERT_FALSE(app.window().isIconified());
                                 glfwSetWindowSize(handle, 800, 400);
                             }
                             else if (frame == 10)
                             {
                                 int w = 0, h = 0;
                                 app.window().getFramebufferSize(w, h);
                                 EXPECT_TRUE(w == 800 && h == 400);
                                 const auto restored = Scene::extractSceneFrame(app.scene(), {uint32_t(w), uint32_t(h)});
                                 ASSERT_TRUE(restored && !restored->draws.empty());
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) { uiUpdates.push_back(updates - 1); EXPECT_FALSE(app.window().isIconified()); glfwWaitEventsTimeout(0.04); },
                         [&](auto&) { ++cancellations; }});
            EXPECT_TRUE(updates == 11 && cancellations >= 4 && uiUpdates == (std::vector<int>{0, 5, 6, 7, 8, 9}));
            closed(state);
        }
        cleanValidation();
    }
    TEST_F(EditorWorkspaceDocsTest, AssetsImportCancelRefreshAddSaveAndReopen)
    {
        const auto external = sandbox_ / "external";
        fs::copy("assets/models/minimal_gltf", external, fs::copy_options::recursive);
        fs::create_directories(external / "textures");
        fs::copy_file(fs::path("assets") / PNG, external / PNG);
        const auto modelFile = external / "model.gltf";
        std::ifstream input(modelFile, std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(input), {}};
        input.close();
        const auto uri = text.find("../../textures/direction_rgba.png");
        ASSERT_NE(uri, std::string::npos);
        text.erase(uri, 6);
        std::ofstream(modelFile, std::ios::binary) << text;

        Editor::EditorApp session(options(false, 1280, 800));
        int pickerCalls = 0;
        Editor::EditorScene editor([&](Editor::EditorApp&) -> std::optional<fs::path> {
            if (++pickerCalls == 1)
                return std::nullopt;
            return modelFile;
        });
        constexpr auto imported = "models/model/model.gltf";
        std::string originalMessage;
        Scene::EntityId addedId{};
        std::shared_ptr<const Model::PreparedModel> oldModel;
        const glm::vec3 edited{2, 3, 4};
        int step = 0;
        int frames = 0;
        const auto hasNote = [&] {
            return std::ranges::any_of(editor.controller().assetEntries(), [](const auto& entry) { return entry.name == "note.txt"; });
        };
        session.run({[&](auto& app) {
                         editor.initialize(app, "");
                         originalMessage = editor.controller().message();
                     },
                     [&](auto& app, const auto&) {
                         if (++frames > 120)
                         {
                             ADD_FAILURE() << "Assets import timed out at step " << step;
                             app.requestExit();
                             return;
                         }
                         auto* panel = ImGui::FindWindowByName("Assets");
                         if (!panel || frames < 4)
                             return;
                         if (step == 0)
                         {
                             ImGui::SetWindowFocus("Assets");
                             ++step;
                             return;
                         }
                         if (panel->Hidden)
                             return;
                         switch (step)
                         {
                             case 1:
                                 ImGui::ActivateItemByID(panel->GetID("Import..."));
                                 break;
                             case 2:
                                 EXPECT_EQ(pickerCalls, 1);
                                 EXPECT_EQ(editor.controller().message(), originalMessage);
                                 EXPECT_FALSE(editor.controller().messageError());
                                 EXPECT_TRUE(editor.controller().assetDirectory().empty());
                                 EXPECT_TRUE(editor.controller().focusedAssetPath().empty());
                                 EXPECT_FALSE(fs::exists("assets/models/model"));
                                 ImGui::ActivateItemByID(panel->GetID("Import..."));
                                 break;
                             case 3:
                                 EXPECT_EQ(pickerCalls, 2);
                                 EXPECT_EQ(editor.controller().assetDirectory(), "models/model");
                                 EXPECT_EQ(editor.controller().focusedAssetPath(), imported);
                                 EXPECT_EQ(editor.controller().message(), std::string("Imported: ") + imported);
                                 EXPECT_TRUE(app.scene().entities().empty());
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 EXPECT_EQ(editor.controller().cachedModels(), 0u);
                                 std::ofstream("assets/models/model/note.txt") << "refresh";
                                 EXPECT_FALSE(hasNote());
                                 ImGui::ActivateItemByID(panel->GetID("Refresh"));
                                 break;
                             case 4:
                                 EXPECT_TRUE(hasNote());
                                 EXPECT_EQ(editor.controller().focusedAssetPath(), imported);
                                 ImGui::ActivateItemByID(assetRowAction(*panel, imported, "Add"));
                                 break;
                             case 5: {
                                 ASSERT_EQ(app.scene().entities().size(), 1u) << editor.controller().message();
                                 addedId = app.scene().entities().front().id;
                                 oldModel = app.scene().find(addedId)->model;
                                 EXPECT_EQ(oldModel->source().path(), imported);
                                 EXPECT_TRUE(editor.controller().isDirty());
                                 ASSERT_TRUE(editor.controller().save(app, "imported-scene.json"));
                                 ASSERT_TRUE(editor.controller().operations().setTransform(
                                     app.scene(), app.clearColor(), Scene::Transform(edited)));
                                 const auto importedFile = fs::path("assets") / imported;
                                 std::ifstream inFile(importedFile, std::ios::binary);
                                 std::string gltfText{std::istreambuf_iterator<char>(inFile), {}};
                                 inFile.close();
                                 const auto translation = gltfText.find("0.25");
                                 ASSERT_NE(translation, std::string::npos);
                                 gltfText.replace(translation, 4, "0.75");
                                 std::ofstream(importedFile, std::ios::binary) << gltfText;
                                 ImGui::ActivateItemByID(assetRowAction(*panel, imported, "Reload"));
                                 break;
                             }
                             case 6: {
                                 const auto* entity = app.scene().find(addedId);
                                 ASSERT_NE(entity, nullptr);
                                 const auto reloaded = entity->model;
                                 ASSERT_NE(reloaded, oldModel) << editor.controller().message();
                                 EXPECT_NE(reloaded->draws().front().model, oldModel->draws().front().model);
                                 EXPECT_EQ(entity->transform.position(), edited);
                                 EXPECT_EQ(editor.controller().cachedModels(), 1u);
                                 EXPECT_TRUE(editor.controller().isDirty());
                                 EXPECT_FALSE(editor.controller().messageError());
                                 ASSERT_TRUE(editor.controller().undo(app));
                                 EXPECT_EQ(app.scene().find(addedId)->transform.position(), glm::vec3(0));
                                 EXPECT_EQ(app.scene().find(addedId)->model, reloaded);
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 ASSERT_TRUE(editor.controller().save(app, "imported-scene.json"));
                                 editor.controller().clear(app);
                                 ASSERT_TRUE(app.scene().entities().empty());
                                 ASSERT_TRUE(editor.controller().load(app, "imported-scene.json", true));
                                 ASSERT_EQ(app.scene().entities().size(), 1u);
                                 EXPECT_EQ(app.scene().entities().front().model->source().path(), imported);
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 app.requestExit();
                                 break;
                             }
                         }
                         ++step;
                     },
                     [&](auto& app) { editor.ui(app); },
                     {}, {}, [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 7);
        cleanValidation();
    }

    TEST_F(EditorWorkspaceDocsTest, ToolbarBreadcrumbsTransformResetAndSceneFileBrowserUnderValidation)
    {
        copyShowcaseModels();
        {
            Editor::EditorApp session(options(false, 1280, 800));
            Editor::EditorScene editor;
            Scene::EntityId firstId, secondId;
            int step = 0, totalFrames = 0;
            bool done = false;

            session.run(
                {[&](auto& app) {
                     editor.initialize(app, "assets/scenes/mixed.json");
                     app.shadowSettings().enabled = true;
                     ASSERT_GE(app.scene().entities().size(), 2u);
                     firstId = app.scene().entities()[0].id;
                     secondId = app.scene().entities()[1].id;
                     editor.controller().select(app, firstId);
                     editor.controller().operations().setTransform(
                         app.scene(), app.clearColor(),
                         Scene::Transform({2.0f, 3.0f, 4.0f},
                                          glm::angleAxis(0.6f, glm::vec3(0.0f, 1.0f, 0.0f)),
                                          {2.0f, 2.0f, 2.0f}));
                 },
                 [&](auto& app, const auto&) {
                     if (++totalFrames > 160)
                     {
                         ADD_FAILURE() << "Task04 UI test timeout step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* toolbarWin = ImGui::FindWindowByName("##toolbar");
                     auto* viewportWin = ImGui::FindWindowByName("Scene");
                     auto* propsWin = ImGui::FindWindowByName("Properties");
                     auto* objectsWin = ImGui::FindWindowByName("Objects");
                     auto* assetsWin = ImGui::FindWindowByName("Assets");
                     if (!toolbarWin || !viewportWin || !propsWin || !objectsWin || !assetsWin)
                         return;

                     switch (step)
                     {
                         case 0:
                             // 点击视口工具条的旋转按钮。
                             ImGui::ActivateItemByID(viewportWin->GetID("###viewport-rotate"));
                             ++step;
                             break;
                         case 1:
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Rotate);
                             ImGui::ActivateItemByID(viewportWin->GetID("###viewport-scale"));
                             ++step;
                             break;
                         case 2:
                             EXPECT_EQ(editor.controller().gizmoMode(), Editor::GizmoMode::Scale);
                             // 验证 Properties 分项重置按钮（R##reset-pos/rot/scale）。
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Object, "R##reset-pos"));
                             ++step;
                             break;
                         case 3:
                             EXPECT_EQ(app.scene().find(firstId)->transform.position(), glm::vec3(0.0f));
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Object, "R##reset-rot"));
                             ++step;
                             break;
                         case 4:
                             EXPECT_NEAR(std::abs(app.scene().find(firstId)->transform.rotation().w), 1.0f, 1e-4f);
                             ImGui::ActivateItemByID(inspectorItemId(*propsWin, InspectorTab::Object, "R##reset-scale"));
                             ++step;
                             break;
                         case 5:
                             EXPECT_EQ(app.scene().find(firstId)->transform.scale(), glm::vec3(1.0f));
                             // 验证 Objects 列表内联 ##vis 不抢占当前选中实体。
                             if (!objectsWin->DC.ChildWindows.empty())
                             {
                                 auto* listChild = objectsWin->DC.ChildWindows[0];
                                 const ImGuiID secondVisId = ImHashStr(
                                     "##vis", 0, listChild->GetID(std::to_string(secondId.value()).c_str()));
                                 ImGui::ActivateItemByID(secondVisId);
                                 ++step;
                             }
                             break;
                         case 6:
                             EXPECT_EQ(editor.controller().selected(), firstId);
                             EXPECT_FALSE(app.scene().find(secondId)->visible);
                             // 验证 Assets 进入子目录后切换标签页焦点并通过面包屑导航跳回根 "/"。
                             editor.controller().browseDirectory("models/avocado/glTF");
                             ImGui::SetWindowFocus("Assets");
                             ++step;
                             break;
                         case 7:
                             EXPECT_EQ(editor.controller().assetDirectory(), "models/avocado/glTF");
                             {
                                 const ImGuiID rootCrumb =
                                     ImHashStr("/", 0, assetsWin->GetID("breadcrumb"));
                                 ImGui::ActivateItemByID(rootCrumb);
                             }
                             ++step;
                             break;
                         case 8:
                             EXPECT_TRUE(editor.controller().assetDirectory().empty());
                             // 验证工具栏固定 ID 保存按钮与 Open... 弹窗场景文件列表。
                             ImGui::ActivateItemByID(toolbarWin->GetID("###toolbar-save"));
                             ++step;
                             break;
                         case 9:
                             EXPECT_FALSE(editor.controller().isDirty());
                             ImGui::ActivateItemByID(toolbarWin->GetID("Open..."));
                             ++step;
                             break;
                         case 10:
                             if (auto* openWin = ImGui::FindWindowByName("Open scene");
                                 openWin && !openWin->DC.ChildWindows.empty())
                             {
                                 auto* filesChild = openWin->DC.ChildWindows[0];
                                 const auto& files = editor.controller().sceneFiles();
                                 EXPECT_FALSE(files.empty());
                                 if (!files.empty())
                                 {
                                     ImGui::ActivateItemByID(filesChild->GetID(files.front().c_str()));
                                     ++step;
                                 }
                             }
                             break;
                         case 11:
                             EXPECT_EQ(std::string(editor.controller().pathBufferData().data()),
                                       editor.controller().sceneFiles().front());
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

    TEST_F(EditorWorkspaceDocsTest, GlbImportMaterialOverridesPreservedAcrossSaveReopenAndReloadUnderValidation)
    {
        const auto writeTestGlb = [](const fs::path& path, float maskCutoff) {
            std::vector<uint8_t> bin(104, 0);
            const std::array<float, 9> positions{-0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.0f, 0.5f, 0.0f};
            const std::array<float, 6> uvs{0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 1.0f};
            const std::array<float, 9> normals{0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
            const std::array<uint16_t, 3> indices{0, 1, 2};
            std::memcpy(bin.data() + 0, positions.data(), sizeof(positions));
            std::memcpy(bin.data() + 36, uvs.data(), sizeof(uvs));
            std::memcpy(bin.data() + 60, normals.data(), sizeof(normals));
            std::memcpy(bin.data() + 96, indices.data(), sizeof(indices));

            std::string json = fmt::format(
                R"({{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[0]}}],"nodes":[{{"mesh":0}}],)"
                R"("buffers":[{{"byteLength":104}}],)"
                R"("bufferViews":[)"
                R"({{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962}},)"
                R"({{"buffer":0,"byteOffset":36,"byteLength":24,"target":34962}},)"
                R"({{"buffer":0,"byteOffset":60,"byteLength":36,"target":34962}},)"
                R"({{"buffer":0,"byteOffset":96,"byteLength":6,"target":34963}}],)"
                R"("accessors":[)"
                R"({{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-0.5,-0.5,0],"max":[0.5,0.5,0]}},)"
                R"({{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}},)"
                R"({{"bufferView":2,"componentType":5126,"count":3,"type":"VEC3"}},)"
                R"({{"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}}],)"
                R"("materials":[)"
                R"({{"name":"MaskMat","alphaMode":"MASK","alphaCutoff":{:.2f},"doubleSided":true,"emissiveFactor":[0.25,0.5,0.75],"pbrMetallicRoughness":{{"baseColorFactor":[1,1,1,0.9],"metallicFactor":0.2,"roughnessFactor":0.8}}}},)"
                R"({{"name":"BlendMat","alphaMode":"BLEND","doubleSided":true,"pbrMetallicRoughness":{{"baseColorFactor":[0.8,0.9,1.0,0.4],"metallicFactor":0.1,"roughnessFactor":0.6}}}}],)"
                R"("meshes":[{{"primitives":[)"
                R"({{"attributes":{{"POSITION":0,"TEXCOORD_0":1,"NORMAL":2}},"indices":3,"material":0}},)"
                R"({{"attributes":{{"POSITION":0,"TEXCOORD_0":1,"NORMAL":2}},"indices":3,"material":1}}]}}]}})",
                maskCutoff);
            while (json.size() % 4 != 0)
                json.push_back(' ');

            const uint32_t jsonLen = static_cast<uint32_t>(json.size());
            const uint32_t binLen = static_cast<uint32_t>(bin.size());
            const uint32_t totalLen = 12u + 8u + jsonLen + 8u + binLen;
            std::vector<uint8_t> glb;
            glb.reserve(totalLen);
            const auto appendU32 = [&](uint32_t v) {
                const uint8_t bytes[4]{uint8_t(v & 0xFFu), uint8_t((v >> 8) & 0xFFu), uint8_t((v >> 16) & 0xFFu),
                                       uint8_t((v >> 24) & 0xFFu)};
                glb.insert(glb.end(), bytes, bytes + 4);
            };
            appendU32(0x46546C67u);
            appendU32(2u);
            appendU32(totalLen);
            appendU32(jsonLen);
            appendU32(0x4E4F534Au);
            glb.insert(glb.end(), json.begin(), json.end());
            appendU32(binLen);
            appendU32(0x004E4942u);
            glb.insert(glb.end(), bin.begin(), bin.end());

            fs::create_directories(path.parent_path());
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(glb.data()), std::streamsize(glb.size()));
            ASSERT_TRUE(out.good());
        };

        const fs::path externalGlb = sandbox_ / "external" / "extended_pbr.glb";
        writeTestGlb(externalGlb, 0.50f);
        constexpr const char* importedPath = "models/extended_pbr/extended_pbr.glb";

        {
            Editor::EditorApp session(options(false, 1280, 800));
            Editor::EditorScene editor([&](Editor::EditorApp&) -> std::optional<fs::path> { return externalGlb; });
            int frame = 0, step = 0;
            bool done = false;
            auto* handle = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            enableGlfwCallbacks(handle, false);

            const auto checkMaterialExtensions = [&](const Scene::Entity& entity, float expectedCutoff) {
                ASSERT_TRUE(entity.model);
                ASSERT_EQ(entity.model->materialSlots().size(), 2u);
                const auto& slot0 = entity.model->materialSlots()[0].sourceDesc;
                EXPECT_EQ(slot0.alphaMode, Render::AlphaMode::Mask);
                EXPECT_NEAR(slot0.alphaCutoff, expectedCutoff, 1e-4f);
                EXPECT_NEAR(slot0.baseAlpha, 0.9f, 1e-4f);
                EXPECT_TRUE(slot0.doubleSided);
                EXPECT_EQ(slot0.emissiveFactor, (std::array{0.25f, 0.5f, 0.75f}));

                const auto& slot1 = entity.model->materialSlots()[1].sourceDesc;
                EXPECT_EQ(slot1.alphaMode, Render::AlphaMode::Blend);
                EXPECT_NEAR(slot1.baseAlpha, 0.4f, 1e-4f);
                EXPECT_TRUE(slot1.doubleSided);

                ASSERT_EQ(entity.materialOverrides.size(), 2u);
                const auto& compiled0 = Render::Detail::RendererReviewAccess::materialDescription(
                    entity.materialOverrides[0].compiled->material);
                EXPECT_EQ(compiled0.alphaMode, Render::AlphaMode::Mask);
                EXPECT_NEAR(compiled0.alphaCutoff, expectedCutoff, 1e-4f);
                EXPECT_NEAR(compiled0.baseAlpha, 0.9f, 1e-4f);
                EXPECT_TRUE(compiled0.doubleSided);
                EXPECT_EQ(compiled0.emissiveFactor, (std::array{0.25f, 0.5f, 0.75f}));
                EXPECT_EQ(compiled0.color, (std::array{0.4f, 0.6f, 0.8f}));

                const auto& compiled1 = Render::Detail::RendererReviewAccess::materialDescription(
                    entity.materialOverrides[1].compiled->material);
                EXPECT_EQ(compiled1.alphaMode, Render::AlphaMode::Blend);
                EXPECT_NEAR(compiled1.baseAlpha, 0.4f, 1e-4f);
                EXPECT_TRUE(compiled1.doubleSided);
                EXPECT_EQ(compiled1.color, (std::array{0.9f, 0.5f, 0.3f}));
            };

            session.run(
                {[&](auto& app) { editor.initialize(app, ""); },
                 [&](auto& app, const auto&) {
                     if (++frame > 180)
                     {
                         ADD_FAILURE() << "GLB extension editor test timeout at step=" << step;
                         app.requestExit();
                         return;
                     }
                     auto* assetsWin = ImGui::FindWindowByName("Assets");
                     auto* matWin = ImGui::FindWindowByName("Properties");
                     if (frame < 5 || !assetsWin || !matWin || !app.sceneOutput().valid())
                         return;

                     switch (step)
                     {
                         case 0:
                             ImGui::SetWindowFocus("Assets");
                             if (assetsWin->Hidden)
                                 return;
                             ImGui::ActivateItemByID(assetsWin->GetID("Import..."));
                             ++step;
                             break;
                         case 1:
                             EXPECT_EQ(editor.controller().focusedAssetPath(), importedPath);
                             EXPECT_EQ(editor.controller().message(), std::string("Imported: ") + importedPath);
                             ASSERT_EQ(editor.controller().assetEntries().size(), 1u);
                             EXPECT_EQ(editor.controller().assetEntries()[0].kind, Resource::AssetKind::Model);
                             ImGui::ActivateItemByID(assetRowAction(*assetsWin, importedPath, "Add"));
                             ++step;
                             break;
                         case 2:
                         {
                             ASSERT_EQ(app.scene().entities().size(), 1u) << editor.controller().message();
                             const auto id = app.scene().entities()[0].id;
                             editor.controller().select(app, id);
                             ASSERT_TRUE(editor.controller().setEntityShading(app, Render::ShadingMode::Pbr));
                             EXPECT_TRUE(editor.controller().setMaterialOverride(
                                 app, {0u, {0.4f, 0.6f, 0.8f}, Render::MaterialParameterMode::FixedValue, 0.25f,
                                       Render::MaterialParameterMode::FixedValue, 0.9f}));
                             EXPECT_TRUE(editor.controller().setMaterialOverride(
                                 app, {1u, {0.9f, 0.5f, 0.3f}, Render::MaterialParameterMode::FixedValue, 0.3f,
                                       Render::MaterialParameterMode::FixedValue, 0.1f}));
                             checkMaterialExtensions(*app.scene().find(id), 0.50f);

                             // 在对象页展示材质源扩展摘要，不破坏槽位切换与控件 ID。
                             ImGui::SetWindowFocus("Properties");
                             ++step;
                             break;
                         }
                         case 3:
                         {
                             if (matWin->Hidden)
                                 return;
                             EXPECT_NE(inspectorItemId(*matWin, InspectorTab::Object, "##mat-slot"), 0u);
                             EXPECT_NE(inspectorItemId(*matWin, InspectorTab::Object, "##mat-color"), 0u);

                             const std::string scenePath = "glb-extended-v12.json";
                             ASSERT_TRUE(editor.controller().save(app, scenePath));
                             editor.controller().clear(app);
                             ASSERT_TRUE(app.scene().entities().empty());
                             ASSERT_TRUE(editor.controller().load(app, scenePath, true));
                             ASSERT_EQ(app.scene().entities().size(), 1u);
                             const auto reopenedId = app.scene().entities()[0].id;
                             editor.controller().select(app, reopenedId);
                             checkMaterialExtensions(*app.scene().find(reopenedId), 0.50f);

                             // 磁盘改写 GLB（更新 alphaCutoff 为 0.35）后执行显式热重载，验证覆盖与新源属性一并保留。
                             writeTestGlb(fs::path("assets") / importedPath, 0.35f);
                             ASSERT_TRUE(editor.controller().reloadAsset(app, importedPath)) << editor.controller().message();
                             checkMaterialExtensions(*app.scene().find(reopenedId), 0.35f);
                             done = true;
                             app.requestExit();
                             break;
                         }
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
