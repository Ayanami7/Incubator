#include "editor_test_fixture.h"

#include "app/editor/assets/editor_asset_drag.h"
#include "support/hdr_fixture.h"

namespace Incubator::Test
{
    namespace
    {
        // 通过窗口回调从资产行发起真实的 ImGui 鼠标拖动。
        class AssetMouseDrag
        {
        public:
            explicit AssetMouseDrag(GLFWwindow* handle)
                : handle_(handle), hooks_(hookWindowCallbacks(handle))
            {
                enableGlfwCallbacks(handle);
            }

            bool start(const char* path)
            {
                if (ImGui::GetDragDropPayload())
                    return true;
                auto* panel = ImGui::FindWindowByName("Assets");
                const auto* table = panel ? ImGui::TableFindByID(panel->GetID("##assets")) : nullptr;
                if (!table)
                    return false;
                switch (step_)
                {
                    case 0:
                        if (ImGui::GetHoveredID() == assetRowAction(*panel, path, "##asset-item"))
                        {
                            const auto cursor = ImGui::GetMousePos();
                            sourceX_ = cursor.x;
                            sourceY_ = cursor.y;
                            hooks_.mouse(handle_, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
                            ++step_;
                            break;
                        }
                        if (sourceY_ < table->InnerClipRect.Min.y || sourceY_ > table->InnerClipRect.Max.y - 5.0f)
                            sourceY_ = table->InnerClipRect.Min.y + 5.0f;
                        else
                            sourceY_ += 8.0f;
                        move(table->Columns[0].WorkMinX + 20.0f, sourceY_);
                        break;
                    case 1:
                        move(sourceX_ + 24.0f, sourceY_);
                        ++step_;
                        break;
                }
                return false;
            }

            void move(double x, double y) const
            {
                hooks_.cursor(handle_, x, y);
            }

            void release() const
            {
                hooks_.mouse(handle_, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
            }

        private:
            GLFWwindow* handle_;
            WindowHooks hooks_;
            int step_ = 0;
            float sourceX_ = 0.0f;
            float sourceY_ = 0.0f;
        };
    }  // namespace

    class EditorAssetWorkflowTest : public EditorAppTest
    {};

    TEST_F(EditorAssetWorkflowTest, ModelDraggedFromFilteredAssetsCreatesSelectedEntityAndPersists)
    {
        constexpr auto path = "drop/model.glb";
        fs::create_directories("assets/drop");
        const auto fixtures = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR);
        fs::copy_file(fixtures / "models/embedded_textures.glb", "assets/drop/model.glb");
        fs::copy_file(fixtures / "textures/reference_rgba.png", "assets/drop/albedo.png");
        Editor::EditorApp session(options(false, 1600, 1000), userConfigDir());
        Editor::EditorView editor;
        AssetMouseDrag drag(static_cast<GLFWwindow*>(session.window().getNativeHandle()));
        int frame = 0;
        int step = 0;
        session.run({[&](auto& app) {
                         editor.initialize(app, "");
                         ASSERT_TRUE(editor.controller().browseDirectory("drop"));
                         const auto look = glm::quatLookAtRH(glm::normalize(glm::vec3(0, -5, -6)), {0, 1, 0});
                         app.scene().setCamera(Scene::Camera({0, 5, 6}, look));
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 100)
                         {
                             ADD_FAILURE() << "模型拖放停在步骤 " << step;
                             app.requestExit();
                             return;
                         }
                         auto* assets = ImGui::FindWindowByName("Assets");
                         if (frame < 5 || !assets)
                             return;
                         switch (step)
                         {
                             case 0:
                                 app.thumbnails().clear();
                                 ImGui::ActivateItemByID(assets->GetID("###assets-filter-texture"));
                                 ++step;
                                 break;
                             case 1:
                                 EXPECT_EQ(app.thumbnails().find("drop/albedo.png").state, Editor::AssetThumbnailState::Ready);
                                 EXPECT_EQ(app.thumbnails().find(path).state, Editor::AssetThumbnailState::Missing);
                                 ImGui::ActivateItemByID(assets->GetID("###assets-filter-model"));
                                 ++step;
                                 break;
                             case 2:
                                 if (drag.start(path))
                                 {
                                     EXPECT_TRUE(ImGui::GetDragDropPayload()->IsDataType(Editor::MODEL_ASSET_PAYLOAD));
                                     const auto& region = app.viewportRegion();
                                     drag.move(region.origin.x + region.size.x * 0.5, region.origin.y + region.size.y * 0.5);
                                     ++step;
                                 }
                                 break;
                             case 3:
                                 if (ImGui::GetCurrentContext()->DragDropAcceptIdCurr)
                                 {
                                     drag.release();
                                     ++step;
                                 }
                                 break;
                             case 4:
                                 if (app.scene().entities().empty())
                                     break;
                                 {
                                     ASSERT_EQ(app.scene().entities().size(), 1u);
                                     const auto id = editor.controller().selected();
                                     const auto* model = app.scene().find(id);
                                     ASSERT_NE(model, nullptr);
                                     EXPECT_EQ(model->model->source().path(), path);
                                     EXPECT_NEAR(glm::length(model->transform.position()), 0.0f, 0.15f);
                                     ASSERT_TRUE(editor.controller().undo(app));
                                     EXPECT_TRUE(app.scene().entities().empty());
                                     ASSERT_TRUE(editor.controller().redo(app));
                                     EXPECT_EQ(editor.controller().selected(), id);
                                     ASSERT_TRUE(editor.controller().save(app, "model-drop.json"));
                                     ASSERT_TRUE(editor.controller().load(app, "model-drop.json"));
                                     ASSERT_EQ(app.scene().entities().size(), 1u);
                                     EXPECT_EQ(app.scene().entities().front().model->source().path(), path);
                                     EXPECT_NEAR(glm::length(app.scene().entities().front().transform.position()), 0.0f, 0.15f);
                                     ++step;
                                     app.requestExit();
                                 }
                                 break;
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {},
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 5);
        cleanValidation();
    }

    TEST_F(EditorAssetWorkflowTest, HdriDraggedFromAssetsChangesPreviewAndPersistsWithUndo)
    {
        constexpr auto path = "drop/tint.hdr";
        fs::create_directories("assets/drop");
        fs::copy(Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "ibl", "assets/ibl", fs::copy_options::recursive);
        const auto bytes = makeHdrFixture({192, 0, 0, 128}, {192, 0, 0, 128});
        std::ofstream("assets/drop/tint.hdr", std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Editor::EditorApp session(options(false, 1600, 1000), userConfigDir());
        Editor::EditorView editor;
        AssetMouseDrag drag(static_cast<GLFWwindow*>(session.window().getNativeHandle()));
        int frame = 0;
        int step = 0;
        int settled = 0;
        float targetY = 0.0f;
        session.run({[&](auto& app) {
                         editor.initialize(app, "");
                         ASSERT_TRUE(editor.controller().browseDirectory("drop"));
                         app.scene().setIblEnabled(true);
                         auto display = app.scene().display();
                         display.skyboxEnabled = true;
                         display.toneMapping = Render::ToneMappingMode::Off;
                         app.scene().setDisplay(display);
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 120)
                         {
                             ADD_FAILURE() << "HDRI 拖放停在步骤 " << step;
                             app.requestExit();
                             return;
                         }
                         auto* props = ImGui::FindWindowByName("Properties");
                         if (frame < 5 || !props || !selectInspectorTab(*props, InspectorTab::Scene))
                             return;
                         switch (step)
                         {
                             case 0:
                                 props->Scroll.y = props->ScrollMax.y;
                                 if (drag.start(path))
                                 {
                                     EXPECT_TRUE(ImGui::GetDragDropPayload()->IsDataType(Editor::HDRI_ASSET_PAYLOAD));
                                     targetY = props->InnerRect.Max.y - 12.0f;
                                     drag.move(props->InnerRect.GetCenter().x, targetY);
                                     ++step;
                                 }
                                 break;
                             case 1:
                                 if (ImGui::GetCurrentContext()->DragDropAcceptIdCurr)
                                 {
                                     drag.release();
                                     ++step;
                                 }
                                 else
                                 {
                                     targetY -= 12.0f;
                                     drag.move(props->InnerRect.GetCenter().x, targetY);
                                 }
                                 break;
                             case 2:
                                 if (app.scene().environmentPath() != path || ++settled < 4)
                                     return;
                                 if (const auto pixels = app.renderer().captureLastSceneViewport())
                                 {
                                     ASSERT_GE(pixels->rgba8.size(), 4u);
                                     EXPECT_GT(pixels->rgba8[0], 210);
                                     EXPECT_LT(pixels->rgba8[1], 5);
                                 }
                                 else
                                     return;
                                 ASSERT_TRUE(editor.controller().undo(app));
                                 EXPECT_TRUE(app.scene().environmentPath().empty());
                                 ASSERT_TRUE(editor.controller().redo(app));
                                 EXPECT_EQ(app.scene().environmentPath(), path);
                                 ASSERT_TRUE(editor.controller().save(app, "hdri-drop.json"));
                                 ASSERT_TRUE(editor.controller().load(app, "hdri-drop.json"));
                                 EXPECT_EQ(app.scene().environmentPath(), path);
                                 ++step;
                                 app.requestExit();
                                 break;
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {},
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_EQ(step, 3);
        cleanValidation();
    }
}  // namespace Incubator::Test
