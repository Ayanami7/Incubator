#include "editor_test_fixture.h"

#include "app/editor/editor_user_data.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace Incubator::Test
{
    namespace
    {
        void setReadOnlyAttr(const fs::path& path, bool readOnly)
        {
#ifdef _WIN32
            const DWORD attrs = GetFileAttributesW(path.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES)
                return;
            const DWORD next = readOnly ? (attrs | FILE_ATTRIBUTE_READONLY) : (attrs & ~FILE_ATTRIBUTE_READONLY);
            SetFileAttributesW(path.c_str(), next);
#else
            std::error_code ec;
            fs::permissions(path,
                            readOnly ? fs::perms::owner_read : (fs::perms::owner_read | fs::perms::owner_write),
                            fs::perm_options::replace, ec);
#endif
        }
    }  // namespace

    TEST_F(EditorAppTest, PersistsLayoutAndRecentAcrossSimulatedConfigurationsWithoutTouchingRealUserData)
    {
        const fs::path sharedUserConfig = sandbox_ / "shared_local_config";
        const fs::path projA = sandbox_ / Utils::Utf8::toFsPath("项目 Alpha");
        const fs::path templateScene = sandbox_ / "assets/templates/studio/scenes/studio.json";
        fs::create_directories(projA / "scenes");
        fs::create_directories(projA / "assets");
        fs::create_directories(templateScene.parent_path());

        {
            auto io = FileIO::createPlatformFileIO();
            Scene::Scene scene;
            scene.createEntity(nullptr, Scene::Transform{}, true, "AlphaBox");
            const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(projA / "scenes/alpha.json"),
                              Scene::captureScene(scene, clearColor));
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(templateScene), Scene::captureScene(scene, clearColor));
        }

        float savedRightWidth = 0.0f;
        // 会话 1（模拟 Debug 构建）：写入布局及有效最近用户场景，验证模板场景不被记入 recent.txt。
        {
            auto cfg = options(false, 1280, 720);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(projA / "assets");
            Editor::EditorApp session(cfg, sharedUserConfig);
            auto editor = std::make_shared<Editor::EditorView>();
            int frame = 0;
            bool done = false;
            session.run({[&](auto& app) {
                             Editor::EditorLaunchConfig initCfg;
                             initCfg.startupScene = Utils::Utf8::toUtf8String(projA / "scenes/alpha.json");
                             initCfg.projectRoot = projA;
                             editor->initialize(app, initCfg);
                         },
                         [&](auto& app, const auto&) {
                             ++frame;
                             if (frame == 4)
                             {
                                 auto* props = ImGui::FindWindowByName("Properties");
                                 ASSERT_NE(props, nullptr);
                                 ASSERT_NE(props->DockNode, nullptr);
                                 props->DockNode->SizeRef.x += 48.0f;
                             }
                             else if (frame == 7)
                             {
                                 savedRightWidth = ImGui::FindWindowByName("Properties")->DockNode->Size.x;
                                 // 打开模板路径或未绑定项目模板时不得污染 recent.txt。
                                 editor->controller().clearProjectRoot();
                                 EXPECT_TRUE(
                                     editor->controller().load(app, Utils::Utf8::toUtf8String(templateScene)));
                                 done = true;
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) { editor->ui(app); },
                         [&](auto& app) { editor->controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor->input(app, extent, input); },
                         [&](auto& app) { editor->layout(app); }});
            EXPECT_TRUE(done);
        }

        // 会话结束后 ImGui 自动保存 layout.ini 且无悬空指针崩溃。
        ASSERT_TRUE(fs::is_regular_file(sharedUserConfig / "layout.ini"));
        ASSERT_TRUE(fs::is_regular_file(sharedUserConfig / "recent.txt"));
        {
            auto io = FileIO::createPlatformFileIO();
            const auto recents = Editor::readRecentSceneList(*io, sharedUserConfig / "recent.txt");
            ASSERT_EQ(recents.size(), 1u);
            EXPECT_EQ(Utils::Utf8::toFsPath(recents.front()), (projA / "scenes/alpha.json").lexically_normal());
        }

        // 会话 2（模拟 Release 构建共用同一配置目录且无显式命令行参数）：自动恢复场景与面板尺寸。
        {
            auto io = FileIO::createPlatformFileIO();
            const auto target = Editor::resolveStartupTarget({}, *io, sharedUserConfig / "recent.txt",
                                                             "assets/scenes/missing.json",
                                                             sandbox_ / "assets/templates");
            ASSERT_TRUE(target.fromRecent);
            EXPECT_EQ(Utils::Utf8::toFsPath(target.projectRoot), projA.lexically_normal());

            auto cfg = options(false, 1280, 720);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(Utils::Utf8::toFsPath(target.projectRoot) / "assets");
            Editor::EditorApp session(cfg, sharedUserConfig);
            auto editor = std::make_shared<Editor::EditorView>();
            int frame = 0;
            bool restored = false;
            session.run({[&](auto& app) {
                             Editor::EditorLaunchConfig initCfg;
                             initCfg.startupScene = target.scenePath;
                             initCfg.projectRoot = Utils::Utf8::toFsPath(target.projectRoot);
                             editor->initialize(app, initCfg);
                         },
                         [&](auto& app, const auto&) {
                             ++frame;
                             if (frame == 4)
                             {
                                 EXPECT_EQ(app.scene().entities().size(), 1u);
                                 auto* props = ImGui::FindWindowByName("Properties");
                                 ASSERT_NE(props, nullptr);
                                 ASSERT_NE(props->DockNode, nullptr);
                                 EXPECT_NEAR(props->DockNode->Size.x, savedRightWidth, 2.0f);
                                 restored = true;
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) { editor->ui(app); },
                         [&](auto& app) { editor->controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor->input(app, extent, input); },
                         [&](auto& app) { editor->layout(app); }});
            EXPECT_TRUE(restored);
        }
        cleanValidation();
    }

    TEST_F(EditorAppTest, ReadOnlyConfigDirShowsWarningAndKeepsEditingFunctional)
    {
        const fs::path roConfig = sandbox_ / "ro_config";
        const fs::path proj = sandbox_ / "editable_proj";
        fs::create_directories(roConfig);
        fs::create_directories(proj / "scenes");
        fs::create_directories(proj / "assets");
        {
            std::ofstream layoutOut(roConfig / "layout.ini", std::ios::binary);
            std::ofstream recentOut(roConfig / "recent.txt", std::ios::binary);
            layoutOut << "[Window][Scene]\n";
            recentOut << "";
        }
        {
            auto io = FileIO::createPlatformFileIO();
            const Scene::Scene empty;
            const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
            Scene::writeScene(*io, Utils::Utf8::toUtf8String(proj / "scenes/main.json"),
                              Scene::captureScene(empty, clearColor));
        }

        setReadOnlyAttr(roConfig / "layout.ini", true);
        setReadOnlyAttr(roConfig / "recent.txt", true);
        struct RestoreAttr
        {
            fs::path a, b;
            ~RestoreAttr()
            {
                setReadOnlyAttr(a, false);
                setReadOnlyAttr(b, false);
            }
        } restore{roConfig / "layout.ini", roConfig / "recent.txt"};

        auto cfg = options(false, 800, 600);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(proj / "assets");

        Editor::EditorApp session(cfg, roConfig);
        EXPECT_FALSE(session.userConfig().layoutWritable);
        EXPECT_FALSE(session.userConfig().recentWritable);
        EXPECT_FALSE(session.userConfig().warning.empty());

        auto editor = std::make_shared<Editor::EditorView>();
        int frame = 0;
        bool saved = false;
        session.run({[&](auto& app) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.startupScene = Utils::Utf8::toUtf8String(proj / "scenes/main.json");
                         initCfg.projectRoot = proj;
                         editor->initialize(app, initCfg);
                     },
                     [&](auto& app, const auto&) {
                         ++frame;
                         if (frame == 2)
                         {
                             // 启动时即展示配置不可写警告，但场景编辑和保存仍正常可用。
                             EXPECT_TRUE(editor->controller().messageError());
                             EXPECT_EQ(ImGui::GetIO().IniFilename, nullptr);
                             app.scene().createEntity(nullptr, Scene::Transform{}, true, "EditedItem");
                             ASSERT_TRUE(editor->controller().save(app, "scenes/saved_despite_ro_cfg.json"));
                             EXPECT_TRUE(fs::is_regular_file(proj / "scenes/saved_despite_ro_cfg.json"));
                             saved = true;
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor->ui(app); },
                     [&](auto& app) { editor->controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor->input(app, extent, input); },
                     [&](auto& app) { editor->layout(app); }});
        EXPECT_TRUE(saved);
        cleanValidation();
    }
}  // namespace
