#include "editor_test_fixture.h"

#include "app/common/startup_config.h"
#include "support/hdr_fixture.h"

namespace Incubator::Test
{
    namespace
    {
        std::string normalizeForwardSlashes(const fs::path& path)
        {
            std::string text = Utils::Utf8::toUtf8String(path);
            std::replace(text.begin(), text.end(), '\\', '/');
            return text;
        }
    }  // namespace

    TEST_F(EditorAppTest, LaunchWithChineseSpaceProjectImportsSavesMovesAndReopensAcrossCwd)
    {
        const fs::path fixtureRoot = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR);
        const fs::path sourceRoot = sandbox_ / Utils::Utf8::toFsPath("工作 区");
        const fs::path altCwd = sandbox_ / Utils::Utf8::toFsPath("其他 启动目录");
        const fs::path projectOriginal = sourceRoot / Utils::Utf8::toFsPath("中文 项目");
        const fs::path projectMoved = sandbox_ / Utils::Utf8::toFsPath("迁移 目标/新 项目 目录");
        const fs::path externalDir = sandbox_ / "external_drop";

        fs::create_directories(altCwd);
        fs::create_directories(projectOriginal / "scenes");
        fs::create_directories(projectOriginal / "assets" / "env");
        fs::create_directories(externalDir);
        fs::copy(fixtureRoot / "ibl", sandbox_ / "assets/ibl", fs::copy_options::recursive);

        // 在独立项目目录中只放入一个初始空场景和自定义 HDRI。
        {
            const Scene::Scene initialScene;
            const std::array<float, 4> clearColor{0.15f, 0.2f, 0.25f, 1.0f};
            auto io = FileIO::createPlatformFileIO();
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(projectOriginal / "scenes" / "main.json"),
                              Scene::captureScene(initialScene, clearColor));
        }
        {
            const auto bytes = makeHdrFixture({180, 70, 30, 128}, {30, 60, 120, 128});
            std::ofstream hdr(projectOriginal / "assets" / "env" / "studio_custom.hdr", std::ios::binary);
            hdr.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            ASSERT_TRUE(hdr.good());
        }
        fs::copy(fixtureRoot / "models/avocado", externalDir / "imported_asset", fs::copy_options::recursive);

        // 模拟从完全不同的启动 cwd 以相对 --project 参数启动（在切换到执行目录之前解析）。
        const std::vector<std::string_view> launchArgs = {"--project", "../工作 区/中文 项目"};
        const auto launch = App::parseEditorLaunchArgs(launchArgs, altCwd);
        ASSERT_EQ(launch.mode, App::EditorLaunchMode::Project);
        ASSERT_FALSE(launch.scenePath.empty());
        ASSERT_EQ(Utils::Utf8::toFsPath(launch.projectRoot), projectOriginal.lexically_normal());

        std::string savedSceneRel;
        {
            auto cfg = options(false, 800, 600);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(Utils::Utf8::toFsPath(launch.projectRoot) / "assets");

            Editor::EditorApp session(cfg, userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool done = false;
            session.run({[&](auto& app) {
                             Editor::EditorLaunchConfig initCfg;
                             initCfg.startupScene = launch.scenePath;
                             initCfg.projectRoot = Utils::Utf8::toFsPath(launch.projectRoot);
                             editor.initialize(app, initCfg);
                             EXPECT_TRUE(app.shadowSettings().enabled);
                         },
                         [&](auto& app, const auto&) {
                             if (++frame > 40)
                             {
                                 ADD_FAILURE() << "单项目导入保存超时";
                                 app.requestExit();
                                 return;
                             }
                             if (frame == 2)
                             {
                                 const auto imported = editor.controller().importExternalModel(
                                     app, externalDir / "imported_asset/glTF/Avocado.gltf");
                                 ASSERT_TRUE(imported.has_value());
                                 ASSERT_TRUE(editor.controller().addModel(app, *imported));
                                 ASSERT_TRUE(editor.controller().setEnvironmentPath(app, "env/studio_custom.hdr"));
                                 ASSERT_TRUE(editor.controller().setIblEnabled(app, true));
                                 ASSERT_TRUE(editor.controller().save(app));
                                 savedSceneRel = editor.controller().displayScenePath(editor.controller().scenePath());
                             }
                             else if (frame == 5)
                             {
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 EXPECT_EQ(app.scene().entities().size(), 1u);
                                 EXPECT_EQ(app.scene().environmentPath(), "env/studio_custom.hdr");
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

        EXPECT_EQ(savedSceneRel, "scenes/main.json");
        EXPECT_TRUE(fs::exists(projectOriginal / "assets/models"));

        // 将整个项目目录移动到新的含中文、空格路径后重新以 --scene 打开。
        fs::create_directories(projectMoved.parent_path());
        fs::rename(projectOriginal, projectMoved);
        ASSERT_FALSE(fs::exists(projectOriginal));

        const std::string movedSceneArg =
            "--scene=" + normalizeForwardSlashes(projectMoved / "scenes" / "main.json");
        const std::vector<std::string_view> reopenArgs = {movedSceneArg};
        const auto reopenLaunch = App::parseEditorLaunchArgs(reopenArgs, altCwd);
        ASSERT_EQ(reopenLaunch.mode, App::EditorLaunchMode::Scene);
        ASSERT_EQ(Utils::Utf8::toFsPath(reopenLaunch.projectRoot), projectMoved.lexically_normal());

        {
            auto cfg = options(false, 800, 600);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(Utils::Utf8::toFsPath(reopenLaunch.projectRoot) / "assets");

            Editor::EditorApp session(cfg, userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool verified = false;
            session.run({[&](auto& app) {
                             Editor::EditorLaunchConfig initCfg;
                             initCfg.startupScene = reopenLaunch.scenePath;
                             initCfg.projectRoot = Utils::Utf8::toFsPath(reopenLaunch.projectRoot);
                             editor.initialize(app, initCfg);
                             EXPECT_TRUE(app.iblEnabled());
                         },
                         [&](auto& app, const auto&) {
                             if (++frame > 30)
                             {
                                 ADD_FAILURE() << "项目移动后重开超时";
                                 app.requestExit();
                                 return;
                             }
                             if (frame == 4)
                             {
                                 ASSERT_EQ(app.scene().entities().size(), 1u);
                                 ASSERT_NE(app.scene().entities()[0].model, nullptr);
                                 EXPECT_EQ(app.scene().environmentPath(), "env/studio_custom.hdr");
                                 EXPECT_FALSE(editor.controller().isDirty());
                                 verified = true;
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) { editor.ui(app); },
                         [&](auto& app) { editor.controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                         [&](auto& app) { editor.layout(app); },
                         [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(verified);
        }
        cleanValidation();
    }

    TEST_F(EditorAppTest, MultiSceneProjectOpensSelectorCancelStartsBlankAndProtectsUnsavedAndCrossProjectOps)
    {
        const fs::path project = sandbox_ / "multi_proj";
        const fs::path otherProject = sandbox_ / "other_proj";
        fs::create_directories(project / "scenes");
        fs::create_directories(project / "assets" / "models");
        fs::create_directories(project / "assets" / "textures");
        fs::create_directories(otherProject / "scenes");
        fs::create_directories(otherProject / "assets");
        fs::copy(Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "models/minimal_gltf",
                 project / "assets/models/minimal_gltf", fs::copy_options::recursive);
        fs::copy_file(Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "textures/direction_rgba.png",
                      project / "assets/textures/direction_rgba.png");

        {
            auto io = FileIO::createPlatformFileIO();
            Scene::Scene s1;
            s1.createEntity(nullptr, Scene::Transform{}, true, "SceneOne");
            Scene::Scene s2;
            s2.createEntity(nullptr, Scene::Transform{}, true, "SceneTwo");
            const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(project / "scenes/first.json"),
                              Scene::captureScene(s1, clearColor));
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(project / "scenes/second.json"),
                              Scene::captureScene(s2, clearColor));
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(otherProject / "scenes/foreign.json"),
                              Scene::captureScene(s2, clearColor));
        }

        const std::vector<std::string_view> args = {"--project", "multi_proj"};
        const auto launch = App::parseEditorLaunchArgs(args, sandbox_);
        ASSERT_EQ(launch.mode, App::EditorLaunchMode::Project);
        EXPECT_TRUE(launch.scenePath.empty());
        ASSERT_EQ(launch.projectScenes.size(), 2u);

        {
            auto cfg = options(false, 800, 600);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(project / "assets");

            Editor::EditorApp session(cfg, userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool finished = false;
            session.run({[&](auto& app) {
                             Editor::EditorLaunchConfig initCfg;
                             initCfg.startupScene = launch.scenePath;
                             initCfg.projectRoot = project;
                             initCfg.openScenePrompt = launch.scenePath.empty() && launch.projectScenes.size() >= 2u;
                             editor.initialize(app, initCfg);
                         },
                         [&](auto& app, const auto&) {
                             if (++frame > 60)
                             {
                                 ADD_FAILURE() << "多场景项目选择器测试超时";
                                 app.requestExit();
                                 return;
                             }
                             if (frame == 4)
                             {
                                 // 资产面板仅浏览当前项目 assets/，不包含沙盒或全局残留。
                                 for (const auto& entry : editor.controller().assetEntries())
                                     EXPECT_EQ(entry.path.find("avocado"), std::string::npos);

                                 // 取消多场景初始选择框后保留当前项目空白场景。
                                 EXPECT_TRUE(editor.controller().scenePath().empty());
                                 EXPECT_TRUE(app.scene().entities().empty());
                                 ASSERT_TRUE(editor.controller().addModel(app, "models/minimal_gltf/model.gltf"));
                                 EXPECT_TRUE(editor.controller().isDirty());

                                 // 跨项目请求直接拦截提示重启，不弹出 Unsaved changes。
                                 editor.controller().requestOpenPath(
                                     app, normalizeForwardSlashes(otherProject / "scenes/foreign.json"));
                                 EXPECT_TRUE(editor.controller().messageError());
                                 EXPECT_EQ(editor.controller().pendingAction(), Editor::PendingAction::None);

                                 // 同项目内未保存切换触发 Unsaved changes 保护。
                                 editor.controller().requestOpenPath(app, "scenes/first.json");
                             }
                             else if (frame == 12)
                             {
                                 // 确认加载后可保存新场景到 <project>/scenes/ 下。
                                 ASSERT_FALSE(editor.controller().isDirty());
                                 ASSERT_EQ(app.scene().entities().size(), 1u);
                                 ASSERT_TRUE(editor.controller().save(app, "created_in_project.json"));
                                 EXPECT_TRUE(fs::is_regular_file(project / "scenes/created_in_project.json"));
                                 finished = true;
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) {
                             if (frame == 2)
                             {
                                 ASSERT_NE(ImGui::FindWindowByName("Open scene"), nullptr);
                                 const std::vector<std::string> expected{"scenes/first.json", "scenes/second.json"};
                                 EXPECT_EQ(editor.controller().sceneFiles(), expected);
                                 activateWindowButton("Open scene", "Cancel");
                             }
                             else if (frame == 7)
                             {
                                 ASSERT_NE(ImGui::FindWindowByName("Unsaved changes"), nullptr);
                                 activateWindowButton("Unsaved changes", "Discard");
                             }
                             editor.ui(app);
                         },
                         [&](auto& app) { editor.controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                         [&](auto& app) { editor.layout(app); },
                         [&](auto& app) { editor.controller().requestClose(app); }});
            EXPECT_TRUE(finished);
        }
        cleanValidation();
    }

    TEST_F(EditorAppTest, RuntimeProjectSwitchRebindsAssetRootClearsThumbnailsAndSupportsOpenRecent)
    {
        const fs::path fixtureRoot = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR);
        const fs::path projA = sandbox_ / "proj_alpha";
        const fs::path projB = sandbox_ / "proj_beta";

        fs::create_directories(projA / "scenes");
        fs::create_directories(projA / "assets/models");
        fs::create_directories(projA / "assets/textures");
        fs::create_directories(projB / "scenes");
        fs::create_directories(projB / "assets/models");
        fs::create_directories(projB / "assets/textures");

        fs::copy(fixtureRoot / "models/minimal_gltf", projA / "assets/models/minimal_gltf",
                 fs::copy_options::recursive);
        fs::copy_file(fixtureRoot / "textures/direction_rgba.png", projA / "assets/textures/direction_rgba.png");
        fs::copy_file(fixtureRoot / "textures/direction_rgba.png", projA / "assets/textures/alpha_only.png");

        fs::copy(fixtureRoot / "models/minimal_obj", projB / "assets/models/minimal_obj",
                 fs::copy_options::recursive);
        fs::copy_file(fixtureRoot / "textures/direction_rgba.png", projB / "assets/textures/direction_rgba.png");
        fs::copy_file(fixtureRoot / "textures/direction_rgba.png", projB / "assets/textures/beta_only.png");

        {
            auto io = FileIO::createPlatformFileIO();
            Scene::Scene sA;
            sA.createEntity(nullptr, Scene::Transform{}, true, "AlphaMarker");
            Scene::Scene sB;
            sB.createEntity(nullptr, Scene::Transform{}, true, "BetaMarker");
            const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(projA / "scenes/alpha.json"),
                              Scene::captureScene(sA, clearColor));
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(projB / "scenes/beta.json"),
                              Scene::captureScene(sB, clearColor));
        }

        auto cfg = options(false, 800, 600);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(projA / "assets");

        Editor::EditorApp session(cfg, userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        bool finished = false;
        size_t thumbsBeforeSwitch = 0;
        session.run({[&](auto& app) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.startupScene = normalizeForwardSlashes(projA / "scenes/alpha.json");
                         initCfg.projectRoot = projA;
                         editor.initialize(app, initCfg);
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 80)
                         {
                             ADD_FAILURE() << "运行期项目切换测试超时";
                             app.requestExit();
                             return;
                         }
                         if (frame == 2)
                         {
                             // 在 projA 中加载资产并生成缩略图缓存。
                             EXPECT_EQ(app.assetSource().root().lexically_normal(), (projA / "assets").lexically_normal());
                             ASSERT_TRUE(editor.controller().addModel(app, "models/minimal_gltf/model.gltf"));
                             app.thumbnails().beginFrame();
                             const Resource::AssetEntry texEntry{"alpha_only.png",
                                                                 "textures/alpha_only.png",
                                                                 Resource::AssetKind::Texture};
                             const auto preview = editor.controller().assetThumbnail(app, texEntry);
                             EXPECT_EQ(preview.state, Editor::AssetThumbnailState::Ready);
                             thumbsBeforeSwitch = app.thumbnails().size();
                             ASSERT_GT(thumbsBeforeSwitch, 0u);

                             // 脏状态下请求切换到 projB：应触发 Unsaved changes。
                             ASSERT_TRUE(editor.controller().isDirty());
                             EXPECT_TRUE(editor.controller().requestSwitchProject(app, projB));
                             EXPECT_EQ(editor.controller().pendingAction(), Editor::PendingAction::SwitchProject);
                         }
                         else if (frame == 6)
                         {
                             // Cancel 后仍停留在 projA，资产根与缩略图缓存未被清空。
                             EXPECT_EQ(editor.controller().pendingAction(), Editor::PendingAction::None);
                             EXPECT_EQ(app.assetSource().root().lexically_normal(), (projA / "assets").lexically_normal());
                             EXPECT_EQ(app.thumbnails().size(), thumbsBeforeSwitch);

                             // 再次切换并在 Unsaved changes 中选择 Discard。
                             EXPECT_TRUE(editor.controller().requestSwitchProject(app, projB));
                         }
                         else if (frame == 12)
                         {
                             // 已切换到 projB：检查资产根、缩略图缓存清空、场景加载与模型可用性。
                             EXPECT_EQ(app.assetSource().root().lexically_normal(), (projB / "assets").lexically_normal());
                             EXPECT_EQ(app.thumbnails().size(), 0u);
                             EXPECT_FALSE(editor.controller().isDirty());
                             ASSERT_EQ(app.scene().entities().size(), 1u);
                             EXPECT_EQ(app.scene().entities()[0].name, "BetaMarker");

                             ASSERT_TRUE(editor.controller().browseDirectory("textures"));
                             bool sawBeta = false;
                             bool sawAlpha = false;
                             for (const auto& entry : editor.controller().assetEntries())
                             {
                                 if (entry.path == "textures/beta_only.png")
                                     sawBeta = true;
                                 if (entry.path == "textures/alpha_only.png")
                                     sawAlpha = true;
                             }
                             EXPECT_TRUE(sawBeta);
                             EXPECT_FALSE(sawAlpha);
                             ASSERT_TRUE(editor.controller().addModel(app, "models/minimal_obj/model.obj"));
                             ASSERT_EQ(app.scene().entities().size(), 2u);

                             // 通过 Open Recent 跨项目切回 projA（脏状态 -> Discard）。
                             editor.controller().requestOpenRecent(app, normalizeForwardSlashes(projA / "scenes/alpha.json"));
                         }
                         else if (frame == 18)
                         {
                             EXPECT_EQ(app.assetSource().root().lexically_normal(), (projA / "assets").lexically_normal());
                             ASSERT_EQ(app.scene().entities().size(), 1u);
                             EXPECT_EQ(app.scene().entities()[0].name, "AlphaMarker");
                             finished = true;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) {
                         if (frame == 4)
                         {
                             ASSERT_NE(ImGui::FindWindowByName("Unsaved changes"), nullptr);
                             activateWindowButton("Unsaved changes", "Cancel");
                         }
                         else if (frame == 9)
                         {
                             ASSERT_NE(ImGui::FindWindowByName("Unsaved changes"), nullptr);
                             activateWindowButton("Unsaved changes", "Discard");
                         }
                         else if (frame == 15)
                         {
                             ASSERT_NE(ImGui::FindWindowByName("Unsaved changes"), nullptr);
                             activateWindowButton("Unsaved changes", "Discard");
                         }
                         editor.ui(app);
                     },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); },
                     [&](auto& app) { editor.controller().requestClose(app); }});
        EXPECT_TRUE(finished);
        cleanValidation();
    }

    TEST_F(EditorAppTest, ProjectsDialogShowsCardsAndRemovesMissingEntry)
    {
        const fs::path validScene = sandbox_ / "CardProj" / "scenes" / "main.json";
        const fs::path missingScene = sandbox_ / "MissingProj" / "scenes" / "gone.json";
        fs::create_directories(validScene.parent_path());
        fs::create_directories(sandbox_ / "CardProj" / "assets");
        {
            auto io = FileIO::createPlatformFileIO();
            Scene::Scene initial;
            const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(validScene),
                              Scene::captureScene(initial, clearColor));
        }

        auto cfg = options(false, 1280, 720);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "CardProj" / "assets");
        Editor::EditorApp session(cfg, userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        bool finished = false;
        session.run({[&](auto& app) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.projectRoot = sandbox_ / "CardProj";
                         initCfg.startupScene = normalizeForwardSlashes(validScene);
                         editor.initialize(app, initCfg);
                         editor.controller().recordRecentScene(normalizeForwardSlashes(missingScene));
                         editor.controller().recordRecentScene(normalizeForwardSlashes(validScene));
                         editor.openProjectsDialog();
                     },
                     [&](auto& app, const auto&) {
                         if (++frame > 30)
                         {
                             ADD_FAILURE() << "Projects 弹窗测试超时";
                             app.requestExit();
                             return;
                         }
                         if (frame == 4)
                         {
                             ASSERT_NE(ImGui::FindWindowByName("Projects"), nullptr);
                             const auto entries = editor.controller().recentProjectEntries();
                             ASSERT_EQ(entries.size(), 2u);
                             EXPECT_TRUE(entries[0].exists);
                             EXPECT_FALSE(entries[1].exists);
                             ASSERT_TRUE(editor.controller().removeRecentScene(&app.fileIO(),
                                                                               normalizeForwardSlashes(missingScene)));
                             ASSERT_EQ(editor.controller().recentProjectEntries().size(), 1u);
                             finished = true;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); }, {}, {},
                     [&](auto& app) { editor.layout(app); }});
        EXPECT_TRUE(finished);
        cleanValidation();
    }
}  // namespace
