#include "editor_test_fixture.h"

#include "app/common/startup_config.h"
#include "app/editor/editor_user_data.h"

namespace Incubator::Test
{
    TEST_F(EditorAppTest, FirstLaunchCopiesStudioTemplateAndPreservesUserEditsAcrossRestart)
    {
        const fs::path deployedTemplate = appDir_ / "assets/templates/studio";
        ASSERT_TRUE(Editor::isValidStudioTemplate(deployedTemplate));

        // 模拟旧构建树沙盒内存在历史技术场景残留，确保不进入新 Studio 项目的打开列表。
        fs::create_directories(sandbox_ / "assets/scenes");
        {
            std::ofstream stale(sandbox_ / "assets/scenes/shadows.json", std::ios::binary);
            stale << "{}";
        }
        const fs::path studioRoot = sandbox_ / "Documents/Incubator/Studio";
        const fs::path tempTemplateRoot = sandbox_ / "engine_copy/templates";
        fs::create_directories(tempTemplateRoot);
        fs::copy(deployedTemplate, tempTemplateRoot / "studio", fs::copy_options::recursive);
        const fs::path templateScene = tempTemplateRoot / "studio/scenes/studio.json";
        const auto templateTimeBefore = fs::last_write_time(templateScene);

        // 1. 首次启动（默认无参数、无 recent）：复制完整模板到 Studio 目录并直接加载，旧构建残留不可见。
        {
            auto io = FileIO::createPlatformFileIO();
            const auto target = Editor::resolveStartupTarget(
                {}, *io, userConfigDir() / "recent.txt",
                Utils::Utf8::toUtf8String(templateScene), tempTemplateRoot, studioRoot);
            ASSERT_EQ(target.studioStatus, Editor::StudioProjectStatus::CreatedFromTemplate);
            ASSERT_TRUE(fs::is_regular_file(studioRoot / "scenes/studio.json"));
            ASSERT_TRUE(fs::is_regular_file(studioRoot / "assets/models/studio/subject.obj"));
            ASSERT_TRUE(fs::is_regular_file(studioRoot / "assets/models/studio/pedestal.obj"));

            auto cfg = options(false, 1280, 720);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(studioRoot / "assets");
            Editor::EditorApp session(cfg, userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool saved = false;
            session.run({[&](auto& app) {
                             Editor::EditorLaunchConfig initCfg;
                             initCfg.startupScene = target.scenePath;
                             initCfg.projectRoot = studioRoot;
                             editor.initialize(app, initCfg);
                             app.scene().setIblEnabled(true);
                         },
                         [&](auto& app, const auto&) {
                             if (++frame == 3)
                             {
                                 ASSERT_EQ(app.scene().entities().size(), 2u);
                                 editor.controller().refreshSceneFiles(app);
                                 const std::vector<std::string> expectedScenes{"scenes/studio.json"};
                                 EXPECT_EQ(editor.controller().sceneFiles(), expectedScenes);

                                 // 在用户副本中新建一个几何体实体并保存。
                                 editor.controller().selectModel(false);
                                 const auto extra = editor.controller().createEntity(app);
                                 ASSERT_TRUE(extra.valid());
                                 ASSERT_TRUE(editor.controller().save(app));
                                 saved = true;
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) { editor.ui(app); },
                         [&](auto& app) { editor.controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                         [&](auto& app) { editor.layout(app); }});
            EXPECT_TRUE(saved);
        }

        // 2. 清掉 recent.txt 再次启动（模拟再次从默认 Studio 分支进入）：已存在直接复用并保留用户改动，模板保持原样。
        std::error_code ec;
        fs::remove(userConfigDir() / "recent.txt", ec);
        {
            auto io = FileIO::createPlatformFileIO();
            const auto target = Editor::resolveStartupTarget(
                {}, *io, userConfigDir() / "recent.txt",
                Utils::Utf8::toUtf8String(templateScene), tempTemplateRoot, studioRoot);
            ASSERT_EQ(target.studioStatus, Editor::StudioProjectStatus::Ready);

            auto cfg = options(false, 1280, 720);
            cfg.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
            cfg.projectAssetRoot = Utils::Utf8::toUtf8String(studioRoot / "assets");
            Editor::EditorApp session(cfg, userConfigDir());
            Editor::EditorView editor;
            int frame = 0;
            bool verified = false;
            session.run({[&](auto& app) {
                             Editor::EditorLaunchConfig initCfg;
                             initCfg.startupScene = target.scenePath;
                             initCfg.projectRoot = studioRoot;
                             editor.initialize(app, initCfg);
                         },
                         [&](auto& app, const auto&) {
                             if (++frame == 3)
                             {
                                 EXPECT_EQ(app.scene().entities().size(), 3u);
                                 EXPECT_TRUE(app.iblEnabled());
                                 verified = true;
                                 app.requestExit();
                             }
                         },
                         [&](auto& app) { editor.ui(app); },
                         [&](auto& app) { editor.controller().cancelInteraction(app); },
                         [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                         [&](auto& app) { editor.layout(app); }});
            EXPECT_TRUE(verified);
        }

        EXPECT_EQ(fs::last_write_time(templateScene), templateTimeBefore);
        cleanValidation();
    }

    TEST_F(EditorAppTest, PartialMissingPromptsRestoreCancelPreservesAndAlternateCopyRestoresUpgrade)
    {
        const fs::path deployedTemplate = appDir_ / "assets/templates/studio";
        ASSERT_TRUE(Editor::isValidStudioTemplate(deployedTemplate));

        const fs::path tempTemplateRoot = sandbox_ / "engine_copy/templates";
        const fs::path templateStudio = tempTemplateRoot / "studio";
        fs::create_directories(tempTemplateRoot);
        fs::copy(deployedTemplate, templateStudio, fs::copy_options::recursive);

        const fs::path oldStudio = sandbox_ / "Documents/Incubator/Studio";
        auto io = FileIO::createPlatformFileIO();
        ASSERT_EQ(Editor::ensureStudioProject(oldStudio, templateStudio, io.get()).status,
                  Editor::StudioProjectStatus::CreatedFromTemplate);

        // 在旧副本保存用户新增场景及标记文件，然后删除 scenes/studio.json 造成部分缺失。
        const fs::path userSideScene = oldStudio / "scenes/user_custom.json";
        const fs::path userMarker = oldStudio / "assets/user_marker.txt";
        fs::copy_file(oldStudio / "scenes/studio.json", userSideScene);
        {
            std::ofstream out(userMarker, std::ios::binary);
            out << "keep user custom asset";
        }
        fs::remove(oldStudio / "scenes/studio.json");

        // 模拟模板升级：在模板中增加一个全新资产，验证恢复仅生成初始作品而不污染旧副本。
        const fs::path upgradeProp = templateStudio / "assets/models/studio/upgrade_marker.obj";
        {
            std::ofstream prop(upgradeProp, std::ios::binary);
            prop << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
        }

        const fs::path recentFile = userConfigDir() / "recent.txt";
        const auto target = Editor::resolveStartupTarget(
            {}, *io, recentFile,
            Utils::Utf8::toUtf8String(templateStudio / "scenes/studio.json"), tempTemplateRoot, oldStudio);
        ASSERT_EQ(target.studioStatus, Editor::StudioProjectStatus::PartialMissing);
        ASSERT_TRUE(target.startupNoticeError);
        ASSERT_TRUE(fs::is_regular_file(userSideScene));

        auto cfg = options(false, 1280, 720);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(oldStudio / "assets");

        const fs::path expectedCopy2 = (sandbox_ / "Documents/Incubator/Studio (2)").lexically_normal();
        Editor::EditorApp session(cfg, userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        session.run({[&](auto& app) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.startupScene.clear();
                         initCfg.projectRoot = oldStudio;
                         initCfg.defaultStudioRoot = oldStudio;
                         initCfg.studioTemplateRoot = templateStudio;
                         initCfg.offerStudioRestorePrompt = true;
                         initCfg.startupNotice = target.startupNotice;
                         initCfg.startupNoticeError = true;
                         editor.initialize(app, initCfg);
                     },
                     [&](auto& app, const auto&) {
                         ++frame;
                         if (frame == 2)
                         {
                             // 进入空白状态并自动打开恢复弹窗，建议新建 Studio (2)。
                             EXPECT_TRUE(app.scene().entities().empty());
                             EXPECT_TRUE(editor.controller().isCreateStudioCopyOpen());
                             EXPECT_TRUE(editor.controller().messageError());
                             EXPECT_EQ(Utils::Utf8::toFsPath(editor.controller().studioCopyPathBuffer().data())
                                           .lexically_normal(),
                                       expectedCopy2);

                             // 尝试输入已存在非空目录 oldStudio：必须拒绝且不登记 recent。
                             editor.controller().setStudioCopyPath(Utils::Utf8::toUtf8String(oldStudio));
                             EXPECT_FALSE(editor.controller().confirmCreateStudioCopy(app));
                             EXPECT_TRUE(editor.controller().isCreateStudioCopyOpen());
                             EXPECT_TRUE(editor.controller().messageError());
                             EXPECT_TRUE(Editor::readRecentSceneList(app.fileIO(), recentFile).empty());
                         }
                         else if (frame == 3)
                         {
                             // 点击 Cancel 取消：关闭弹窗、旧目录内容未受损，Editor 仍处于空白可编辑态。
                             editor.controller().cancelCreateStudioCopy();
                             EXPECT_FALSE(editor.controller().isCreateStudioCopyOpen());
                             EXPECT_FALSE(fs::exists(expectedCopy2));
                             EXPECT_TRUE(fs::is_regular_file(userSideScene));
                             EXPECT_TRUE(fs::is_regular_file(userMarker));
                         }
                         else if (frame == 4)
                         {
                             // 重新调起恢复流程并确认另选新目录创建。
                             editor.controller().beginCreateStudioCopy();
                             EXPECT_EQ(Utils::Utf8::toFsPath(editor.controller().studioCopyPathBuffer().data())
                                           .lexically_normal(),
                                       expectedCopy2);
                             ASSERT_TRUE(editor.controller().confirmCreateStudioCopy(app));
                             EXPECT_FALSE(editor.controller().isCreateStudioCopyOpen());
                             EXPECT_FALSE(editor.controller().messageError());
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});

        // 旧目录用户作品与文件毫发无损，新目录拿到新版模板初始作品且登记于 recent.txt。
        EXPECT_TRUE(fs::is_regular_file(userSideScene));
        EXPECT_TRUE(fs::is_regular_file(userMarker));
        EXPECT_FALSE(fs::exists(oldStudio / "assets/models/studio/upgrade_marker.obj"));

        EXPECT_TRUE(fs::is_regular_file(expectedCopy2 / "scenes/studio.json"));
        EXPECT_TRUE(fs::is_regular_file(expectedCopy2 / "assets/models/studio/upgrade_marker.obj"));
        EXPECT_FALSE(fs::exists(expectedCopy2 / "scenes/user_custom.json"));
        const auto recents = Editor::readRecentSceneList(*io, recentFile);
        ASSERT_EQ(recents.size(), 1u);
        EXPECT_EQ(Utils::Utf8::toFsPath(recents.front()).lexically_normal(),
                  (expectedCopy2 / "scenes/studio.json").lexically_normal());
        cleanValidation();
    }

    TEST_F(EditorAppTest, MissingTemplateStartsEditorInBlankEditableStateWithErrorNotice)
    {
        const fs::path missingTemplateRoot = sandbox_ / "missing_templates";
        const fs::path missingStudioTemplate = missingTemplateRoot / "studio";
        const fs::path missingStudioRoot = sandbox_ / "Documents/Incubator/MissingStudio";
        auto io = FileIO::createPlatformFileIO();

        const auto target = Editor::resolveStartupTarget(
            {}, *io, userConfigDir() / "recent.txt",
            Utils::Utf8::toUtf8String(missingStudioTemplate / "scenes/studio.json"), missingTemplateRoot,
            missingStudioRoot);
        ASSERT_EQ(target.studioStatus, Editor::StudioProjectStatus::TemplateMissing);
        ASSERT_TRUE(target.startupNoticeError);
        ASSERT_TRUE(target.scenePath.empty());
        ASSERT_TRUE(target.projectRoot.empty());

        auto cfg = options(false, 1280, 720);
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(appDir_ / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(sandbox_ / "assets");

        Editor::EditorApp session(cfg, userConfigDir());
        Editor::EditorView editor;
        int frame = 0;
        session.run({[&](auto& app) {
                         Editor::EditorLaunchConfig initCfg;
                         initCfg.startupScene.clear();
                         initCfg.defaultStudioRoot = missingStudioRoot;
                         initCfg.studioTemplateRoot = missingStudioTemplate;
                         initCfg.offerStudioRestorePrompt = false;
                         initCfg.startupNotice = target.startupNotice;
                         initCfg.startupNoticeError = true;
                         editor.initialize(app, initCfg);
                     },
                     [&](auto& app, const auto&) {
                         ++frame;
                         if (frame == 2)
                         {
                             // 模板缺失时进入空白可编辑状态，给出错误提示且不误弹窗或创建空目录。
                             EXPECT_TRUE(app.scene().entities().empty());
                             EXPECT_TRUE(editor.controller().messageError());
                             EXPECT_NE(editor.controller().message().find("template"), std::string::npos);
                             EXPECT_FALSE(editor.controller().isCreateStudioCopyOpen());
                             EXPECT_FALSE(fs::exists(missingStudioRoot));

                             // 空白状态下仍可正常编辑并保存退出。
                             EXPECT_TRUE(editor.controller().addModel(app, GLTF));
                             EXPECT_EQ(app.scene().entities().size(), 1u);
                             app.requestExit();
                         }
                     },
                     [&](auto& app) { editor.ui(app); },
                     [&](auto& app) { editor.controller().cancelInteraction(app); },
                     [&](auto& app, auto extent, const auto& input) { editor.input(app, extent, input); },
                     [&](auto& app) { editor.layout(app); }});

        EXPECT_GE(frame, 2);
        EXPECT_FALSE(fs::exists(missingStudioRoot));
        cleanValidation();
    }
}  // namespace Incubator::Test
