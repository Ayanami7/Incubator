#include "app/editor/editing/editor_controller.h"
#include "app/editor/editor_user_data.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/scene/scene.h"
#include "runtime/scene/scene_file.h"

namespace
{
    using namespace Incubator;
    namespace fs = std::filesystem;

    struct RecoveryTempGuard
    {
        fs::path root;

        explicit RecoveryTempGuard(std::string_view prefix)
        {
            root = fs::temp_directory_path() /
                   (std::string(prefix) +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::error_code ec;
            fs::remove_all(root, ec);
            fs::create_directories(root);
        }

        ~RecoveryTempGuard()
        {
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    };

    void writeTextFile(const fs::path& filePath, std::string_view content)
    {
        fs::create_directories(filePath.parent_path());
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open()) << filePath;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        ASSERT_TRUE(out.good()) << filePath;
    }

    std::string readTextFile(const fs::path& filePath)
    {
        std::ifstream in(filePath, std::ios::binary);
        EXPECT_TRUE(in.is_open()) << filePath;
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    void createSampleStudioTemplate(const fs::path& templateRoot, std::string_view subjectObjText,
                                    std::string_view extraAssetRelative = {})
    {
        writeTextFile(templateRoot / "assets/models/studio/subject.obj", subjectObjText);
        writeTextFile(templateRoot / "assets/models/studio/pedestal.obj",
                      "v -1 0 -1\nv 1 0 -1\nv 0 0 1\nf 1 2 3\n");
        if (!extraAssetRelative.empty())
        {
            writeTextFile(templateRoot / "assets" / Utils::Utf8::toFsPath(extraAssetRelative),
                          "v 0 0 0\nv 0 1 0\nv 1 0 0\nf 1 2 3\n");
        }

        auto fileIO = FileIO::createPlatformFileIO();
        Scene::SceneDescription desc;
        desc.entities.push_back(Scene::EntityDescription{
            Model::ModelReference("models/studio/subject.obj"), Scene::Transform{}, true, "Subject", std::nullopt, {}});
        desc.entities.push_back(Scene::EntityDescription{
            Model::ModelReference("models/studio/pedestal.obj"), Scene::Transform{}, true, "Pedestal", std::nullopt,
            {}});
        fs::create_directories(templateRoot / "scenes");
        Scene::writeScene(*fileIO, Utils::Utf8::toUtf8String(templateRoot / "scenes/studio.json"), desc);
    }

    TEST(EditorStudioRecoveryCpuTest, SuggestNewStudioDirectoryAvoidsNonEmptyFolders)
    {
        RecoveryTempGuard guard("incubator_suggest_studio_");
        const fs::path base = guard.root / "Documents/Incubator/Studio";

        // 不存在时直接返回基目录。
        EXPECT_EQ(Editor::suggestNewStudioDirectory(base), base.lexically_normal());

        // 空目录可安全复写，也直接返回基目录。
        fs::create_directories(base);
        EXPECT_EQ(Editor::suggestNewStudioDirectory(base), base.lexically_normal());

        // 基目录一旦非空则自动顺延，并跳过已有占用的递增名称。
        writeTextFile(base / "user_work.txt", "keep");
        const fs::path copy2 = guard.root / "Documents/Incubator/Studio (2)";
        EXPECT_EQ(Editor::suggestNewStudioDirectory(base), copy2.lexically_normal());

        writeTextFile(copy2 / "occupied.txt", "keep 2");
        const fs::path copy3 = guard.root / "Documents/Incubator/Studio (3)";
        EXPECT_EQ(Editor::suggestNewStudioDirectory(base), copy3.lexically_normal());
    }

    TEST(EditorStudioRecoveryCpuTest, DeleteAllAndPartialMissingNeverOverwriteUserFiles)
    {
        RecoveryTempGuard guard("incubator_partial_missing_");
        auto fileIO = FileIO::createPlatformFileIO();
        const fs::path templateRoot = guard.root / "templates/studio";
        const fs::path studioRoot = guard.root / "Documents/Incubator/Studio";
        createSampleStudioTemplate(templateRoot, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

        // 1. 首次启动：从模板完整创建。
        const auto created = Editor::ensureStudioProject(studioRoot, templateRoot, fileIO.get());
        ASSERT_EQ(created.status, Editor::StudioProjectStatus::CreatedFromTemplate);
        ASSERT_TRUE(fs::is_regular_file(studioRoot / "scenes/studio.json"));

        // 2. 整目录删除后再检测：允许重新初始化恢复。
        fs::remove_all(studioRoot);
        const auto recreated = Editor::ensureStudioProject(studioRoot, templateRoot, fileIO.get());
        ASSERT_EQ(recreated.status, Editor::StudioProjectStatus::CreatedFromTemplate);
        ASSERT_TRUE(fs::is_regular_file(studioRoot / "scenes/studio.json"));

        // 在现有目录加入用户文件和自定义场景，模拟后续发生各种部分缺失。
        const fs::path userMarker = studioRoot / "assets/user_notes.txt";
        const fs::path userScene = studioRoot / "scenes/my_scene.json";
        writeTextFile(userMarker, "important user asset");
        writeTextFile(userScene, "{\"entities\":[]}");

        // 3a. 仅删除 studio.json（即使仍存在用户 my_scene.json）：报 PartialMissing 且保留用户文件。
        const std::string savedStudioJson = readTextFile(studioRoot / "scenes/studio.json");
        fs::remove(studioRoot / "scenes/studio.json");
        const auto missingMainScene = Editor::ensureStudioProject(studioRoot, templateRoot, fileIO.get());
        EXPECT_EQ(missingMainScene.status, Editor::StudioProjectStatus::PartialMissing);
        EXPECT_EQ(readTextFile(userMarker), "important user asset");
        EXPECT_EQ(readTextFile(userScene), "{\"entities\":[]}");

        // 3b. 恢复 studio.json 但删除引用模型 pedestal.obj：报 PartialMissing 且保留用户文件。
        writeTextFile(studioRoot / "scenes/studio.json", savedStudioJson);
        fs::remove(studioRoot / "assets/models/studio/pedestal.obj");
        const auto missingAsset = Editor::ensureStudioProject(studioRoot, templateRoot, fileIO.get());
        EXPECT_EQ(missingAsset.status, Editor::StudioProjectStatus::PartialMissing);
        EXPECT_EQ(readTextFile(userMarker), "important user asset");
        EXPECT_EQ(readTextFile(userScene), "{\"entities\":[]}");

        // 3c. 损坏 studio.json：报 PartialMissing 且保留用户文件。
        writeTextFile(studioRoot / "assets/models/studio/pedestal.obj",
                      "v -1 0 -1\nv 1 0 -1\nv 0 0 1\nf 1 2 3\n");
        writeTextFile(studioRoot / "scenes/studio.json", "{ broken json");
        const auto brokenJson = Editor::ensureStudioProject(studioRoot, templateRoot, fileIO.get());
        EXPECT_EQ(brokenJson.status, Editor::StudioProjectStatus::PartialMissing);
        EXPECT_EQ(readTextFile(userScene), "{\"entities\":[]}");

        // 3d. 删除整个 assets/ 目录：报 PartialMissing 且保留 scenes/my_scene.json。
        writeTextFile(studioRoot / "scenes/studio.json", savedStudioJson);
        fs::remove_all(studioRoot / "assets");
        const auto missingAssetsDir = Editor::ensureStudioProject(studioRoot, templateRoot, fileIO.get());
        EXPECT_EQ(missingAssetsDir.status, Editor::StudioProjectStatus::PartialMissing);
        EXPECT_EQ(readTextFile(userScene), "{\"entities\":[]}");
    }

    TEST(EditorStudioRecoveryCpuTest, MissingTemplateAndCopyFailuresDoNotTouchRecentOrExistingProject)
    {
        RecoveryTempGuard guard("incubator_copy_failure_");
        auto fileIO = FileIO::createPlatformFileIO();
        const fs::path templateRoot = guard.root / "templates";
        const fs::path studioTemplate = templateRoot / "studio";
        const fs::path studioRoot = guard.root / "Documents/Incubator/Studio";
        const fs::path recentFile = guard.root / "config/recent.txt";
        fs::create_directories(recentFile.parent_path());

        // 1. 模板缺失且无有效 recent 时 resolveStartupTarget 返回 TemplateMissing 与错误提示。
        const auto missingTemplateTarget = Editor::resolveStartupTarget(
            {}, *fileIO, recentFile,
            Utils::Utf8::toUtf8String(studioTemplate / "scenes/studio.json"), templateRoot, studioRoot);
        EXPECT_EQ(missingTemplateTarget.studioStatus, Editor::StudioProjectStatus::TemplateMissing);
        EXPECT_TRUE(missingTemplateTarget.scenePath.empty());
        EXPECT_TRUE(missingTemplateTarget.projectRoot.empty());
        EXPECT_TRUE(missingTemplateTarget.startupNoticeError);
        EXPECT_FALSE(missingTemplateTarget.startupNotice.empty());

        // 2. 创建有效模板与一个带用户改动的非空目录，以及一条既有的 recent 记录。
        createSampleStudioTemplate(studioTemplate, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
        writeTextFile(studioRoot / "scenes/studio.json", "user modified studio scene");
        const fs::path previousProjScene = guard.root / "OtherProj/scenes/prev.json";
        writeTextFile(previousProjScene, "{\"entities\":[]}");
        ASSERT_TRUE(Editor::writeRecentSceneList(
            *fileIO, recentFile, {Utils::Utf8::toUtf8String(previousProjScene.lexically_normal())}));

        Editor::EditorController controller;
        controller.setRecentStoragePath(Utils::Utf8::toUtf8String(recentFile));
        controller.setTemplateRoot(templateRoot);
        controller.loadRecentScenes(fileIO.get());
        controller.setStudioPaths(studioRoot, studioTemplate);

        // 2a. 目标重名且非空：复制失败、状态报错、旧文件未变、recent.txt 未被覆盖。
        controller.beginCreateStudioCopy();
        EXPECT_TRUE(controller.isCreateStudioCopyOpen());
        controller.setStudioCopyPath(Utils::Utf8::toUtf8String(studioRoot));
        EXPECT_FALSE(controller.confirmCreateStudioCopy(fileIO.get()));
        EXPECT_TRUE(controller.isCreateStudioCopyOpen());
        EXPECT_TRUE(controller.operations().messageError());
        EXPECT_FALSE(controller.lastCreatedStudioScene().has_value());
        EXPECT_EQ(readTextFile(studioRoot / "scenes/studio.json"), "user modified studio scene");
        const auto recents = Editor::readRecentSceneList(*fileIO, recentFile);
        ASSERT_EQ(recents.size(), 1u);
        EXPECT_EQ(Utils::Utf8::toFsPath(recents.front()).lexically_normal(), previousProjScene.lexically_normal());

        // 2b. 目标被普通文件占用：复制失败且不写 recent.txt。
        const fs::path fileOccupied = guard.root / "file_target";
        writeTextFile(fileOccupied, "sentinel");
        controller.setStudioCopyPath(Utils::Utf8::toUtf8String(fileOccupied));
        EXPECT_FALSE(controller.confirmCreateStudioCopy(fileIO.get()));
        EXPECT_TRUE(controller.operations().messageError());
        EXPECT_EQ(readTextFile(fileOccupied), "sentinel");
        EXPECT_EQ(Editor::readRecentSceneList(*fileIO, recentFile).size(), 1u);

        // 2c. 模板突然缺失时：复制失败且不写 recent.txt，即使目标是空目录。
        const fs::path freshTarget = guard.root / "Documents/Incubator/StudioClean";
        fs::remove_all(studioTemplate);
        controller.setStudioCopyPath(Utils::Utf8::toUtf8String(freshTarget));
        EXPECT_FALSE(controller.confirmCreateStudioCopy(fileIO.get()));
        EXPECT_TRUE(controller.operations().messageError());
        EXPECT_FALSE(fs::exists(freshTarget));
        EXPECT_EQ(Editor::readRecentSceneList(*fileIO, recentFile).size(), 1u);

        // 2d. 取消弹窗不触发复制且清除打开标志。
        controller.cancelCreateStudioCopy();
        EXPECT_FALSE(controller.isCreateStudioCopyOpen());
        EXPECT_FALSE(controller.lastCreatedStudioScene().has_value());
    }

    TEST(EditorStudioRecoveryCpuTest, TemplateUpgradeAndAlternateCopyPreserveOldEditsAndRestoreInitialWork)
    {
        RecoveryTempGuard guard("incubator_template_upgrade_");
        auto fileIO = FileIO::createPlatformFileIO();
        const fs::path templateRoot = guard.root / "templates";
        const fs::path studioTemplate = templateRoot / "studio";
        const fs::path oldStudio = guard.root / "Documents/Incubator/Studio";

        createSampleStudioTemplate(studioTemplate, "# subject v1\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
        ASSERT_EQ(Editor::ensureStudioProject(oldStudio, studioTemplate, fileIO.get()).status,
                  Editor::StudioProjectStatus::CreatedFromTemplate);

        // 用户修改旧副本作品并新增独立文件。
        writeTextFile(oldStudio / "scenes/studio.json", "USER_CUSTOM_V1_EDIT");
        writeTextFile(oldStudio / "assets/models/studio/subject.obj", "# USER_MODIFIED_MESH\n");
        writeTextFile(oldStudio / "scenes/user_side_work.json", "USER_SIDE_WORK");

        // 内置模板升级为 v2，带新版 subject 与新内置资产。
        fs::remove_all(studioTemplate);
        createSampleStudioTemplate(studioTemplate, "# subject v2\nv 0 0 0\nv 2 0 0\nv 0 2 0\nf 1 2 3\n",
                                   "models/studio/upgrade_prop.obj");

        const fs::path recentFile = guard.root / "config/recent.txt";
        fs::create_directories(recentFile.parent_path());

        Editor::EditorController controller;
        controller.setRecentStoragePath(Utils::Utf8::toUtf8String(recentFile));
        controller.setTemplateRoot(templateRoot);
        controller.setStudioPaths(oldStudio, studioTemplate);

        // 调起恢复流程应自动避开非空 oldStudio，建议新建 Studio (2)。
        controller.beginCreateStudioCopy("Old Studio missing", true);
        const fs::path expectedCopy2 = (guard.root / "Documents/Incubator/Studio (2)").lexically_normal();
        EXPECT_EQ(Utils::Utf8::toFsPath(controller.studioCopyPathBuffer().data()).lexically_normal(), expectedCopy2);
        ASSERT_TRUE(controller.confirmCreateStudioCopy(fileIO.get()));
        EXPECT_FALSE(controller.isCreateStudioCopyOpen());
        ASSERT_TRUE(controller.lastCreatedStudioScene().has_value());

        // 旧副本用户改动毫发无损，既没被覆盖也没被写入 v2 模板新资产。
        EXPECT_EQ(readTextFile(oldStudio / "scenes/studio.json"), "USER_CUSTOM_V1_EDIT");
        EXPECT_EQ(readTextFile(oldStudio / "assets/models/studio/subject.obj"), "# USER_MODIFIED_MESH\n");
        EXPECT_EQ(readTextFile(oldStudio / "scenes/user_side_work.json"), "USER_SIDE_WORK");
        EXPECT_FALSE(fs::exists(oldStudio / "assets/models/studio/upgrade_prop.obj"));

        // 新副本仅包含 v2 模板初始作品，并正确登记至 recent.txt。
        EXPECT_EQ(readTextFile(expectedCopy2 / "assets/models/studio/subject.obj"),
                  "# subject v2\nv 0 0 0\nv 2 0 0\nv 0 2 0\nf 1 2 3\n");
        EXPECT_TRUE(fs::is_regular_file(expectedCopy2 / "assets/models/studio/upgrade_prop.obj"));
        EXPECT_TRUE(fs::is_regular_file(expectedCopy2 / "scenes/studio.json"));
        EXPECT_FALSE(fs::exists(expectedCopy2 / "scenes/user_side_work.json"));
        const auto recents = Editor::readRecentSceneList(*fileIO, recentFile);
        ASSERT_EQ(recents.size(), 1u);
        EXPECT_EQ(Utils::Utf8::toFsPath(recents.front()).lexically_normal(),
                  (expectedCopy2 / "scenes/studio.json").lexically_normal());
    }

    TEST(EditorStudioRecoveryCpuTest, RejectsDestinationInsideTemplateResolvesRelativeCopyAndHandlesReadOnlyRecent)
    {
        RecoveryTempGuard guard("incubator_studio_edge_");
        auto fileIO = FileIO::createPlatformFileIO();
        const fs::path templateRoot = guard.root / "templates";
        const fs::path studioTemplate = templateRoot / "studio";
        const fs::path defaultStudio = guard.root / "Documents/Incubator/Studio";

        createSampleStudioTemplate(studioTemplate, "# subject\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

        // 禁止把副本创建到模板目录自身或子目录内，防止递归自复制。
        std::string copyError;
        EXPECT_FALSE(Editor::copyStudioTemplateToDirectory(studioTemplate, studioTemplate, copyError));
        EXPECT_FALSE(copyError.empty());
        copyError.clear();
        EXPECT_FALSE(Editor::copyStudioTemplateToDirectory(studioTemplate / "nested_copy", studioTemplate, copyError));
        EXPECT_FALSE(copyError.empty());
        EXPECT_FALSE(fs::exists(studioTemplate / "nested_copy"));

        // 自定义非模板 startupScene 时，resolveStudioTemplateRoot 仍应回退到有效的内置模板目录。
        const fs::path customProject = guard.root / "custom_proj";
        writeTextFile(customProject / "scenes/demo.json", "{}");
        const fs::path resolvedTemplate =
            Editor::resolveStudioTemplateRoot(Utils::Utf8::toUtf8String(customProject / "scenes/demo.json"), templateRoot);
        EXPECT_EQ(resolvedTemplate.lexically_normal(), studioTemplate.lexically_normal());

        // 相对副本路径应相对 defaultStudioRoot 的父目录解析；只读 recent.txt 不应吞掉成功状态。
        const fs::path recentFile = guard.root / "config/recent.txt";
        Editor::EditorController controller;
        controller.setRecentStoragePath(Utils::Utf8::toUtf8String(recentFile), false);
        controller.setTemplateRoot(templateRoot);
        controller.setStudioPaths(defaultStudio, studioTemplate);
        controller.beginCreateStudioCopy("", false);
        controller.setStudioCopyPath("MyCustomStudio");
        ASSERT_TRUE(controller.confirmCreateStudioCopy(fileIO.get()));
        EXPECT_FALSE(controller.messageError());
        EXPECT_NE(controller.message().find("Created Studio copy"), std::string::npos);
        const fs::path expectedCopy = (guard.root / "Documents/Incubator/MyCustomStudio").lexically_normal();
        EXPECT_TRUE(fs::is_regular_file(expectedCopy / "scenes/studio.json"));
        EXPECT_FALSE(fs::exists(recentFile));
    }

    TEST(EditorStudioRecoveryCpuTest, ProjectsRootConfigOverridesDefaultStudioDirectory)
    {
        RecoveryTempGuard guard("projects_root");
        auto fileIO = FileIO::createPlatformFileIO();
        const fs::path configDir = guard.root / "config";
        const auto layout = Editor::prepareUserConfigLayout(configDir);
        ASSERT_TRUE(layout.projectsRootWritable);
        ASSERT_FALSE(layout.projectsRootFilePath.empty());

        const fs::path configPath = Utils::Utf8::toFsPath(layout.projectsRootFilePath);
        EXPECT_TRUE(Editor::readProjectsRootDirectory(*fileIO, configPath).empty());

        std::string error;
        EXPECT_FALSE(Editor::writeProjectsRootDirectory(*fileIO, configPath, fs::path("relative/projects"), &error));
        EXPECT_FALSE(error.empty());

        const fs::path customRoot = (guard.root / "IncubatorProjects").lexically_normal();
        ASSERT_TRUE(Editor::writeProjectsRootDirectory(*fileIO, configPath, customRoot, &error));
        const fs::path loadedRoot = Editor::readProjectsRootDirectory(*fileIO, configPath);
        EXPECT_EQ(loadedRoot.lexically_normal(), customRoot);
        EXPECT_EQ(Editor::defaultProjectsDirectory(loadedRoot).lexically_normal(), customRoot);
        EXPECT_EQ(Editor::defaultStudioProjectDirectory(loadedRoot).lexically_normal(),
                  (customRoot / "Studio").lexically_normal());
    }

    TEST(EditorStudioRecoveryCpuTest, CreateBlankProjectAndPendingProjectActionsWorkSafely)
    {
        RecoveryTempGuard guard("incubator_blank_project_");
        auto fileIO = FileIO::createPlatformFileIO();

        // 1. 不存在目录创建空白项目成功，含合法 scenes/main.json 与 assets/。
        const fs::path blankA = guard.root / "projects/BlankA";
        std::string error;
        ASSERT_TRUE(Editor::createBlankProject(blankA, error, fileIO.get())) << error;
        EXPECT_TRUE(fs::is_directory(blankA / "assets"));
        EXPECT_TRUE(fs::is_regular_file(blankA / "scenes/main.json"));
        const auto blankDesc = Scene::readScene(*fileIO, Utils::Utf8::toUtf8String(blankA / "scenes/main.json"));
        EXPECT_TRUE(blankDesc.entities.empty());

        // 2. 已存在空目录创建成功。
        const fs::path blankB = guard.root / "projects/BlankB";
        fs::create_directories(blankB);
        ASSERT_TRUE(Editor::createBlankProject(blankB, error, fileIO.get())) << error;
        EXPECT_TRUE(fs::is_regular_file(blankB / "scenes/main.json"));

        // 3. 已存在非空目录拒绝且不覆写已有文件。
        const fs::path nonEmpty = guard.root / "projects/NonEmpty";
        writeTextFile(nonEmpty / "keep.txt", "do-not-delete");
        EXPECT_FALSE(Editor::createBlankProject(nonEmpty, error, fileIO.get()));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(readTextFile(nonEmpty / "keep.txt"), "do-not-delete");
        EXPECT_FALSE(fs::exists(nonEmpty / "scenes/main.json"));

        // 4. 普通文件占用拒绝且不破坏原文件。
        const fs::path filePath = guard.root / "projects/OccupiedFile";
        writeTextFile(filePath, "file-sentinel");
        EXPECT_FALSE(Editor::createBlankProject(filePath, error, fileIO.get()));
        EXPECT_EQ(readTextFile(filePath), "file-sentinel");

        // 5. PendingAction::NewProject / SwitchProject 在脏文档下挂起、取消与丢弃。
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.2f, 0.3f, 1.0f};
        Editor::EditorController controller;
        controller.operations().beginTransaction(scene, clearColor);
        scene.createEntity(nullptr, Scene::Transform{}, true, "UnsavedCube");
        ASSERT_TRUE(controller.operations().commitTransaction(scene, clearColor));
        ASSERT_TRUE(controller.isDirty());

        EXPECT_TRUE(controller.requestNewProject(scene, clearColor));
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::NewProject);
        EXPECT_FALSE(controller.isNewProjectOpen());
        controller.cancelPendingAction();
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
        EXPECT_FALSE(controller.isNewProjectOpen());

        EXPECT_TRUE(controller.requestNewProject(scene, clearColor));
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::NewProject);
        controller.discardPendingAction(scene, clearColor);
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
        EXPECT_TRUE(controller.isNewProjectOpen());
        controller.cancelNewProject();
        EXPECT_FALSE(controller.isNewProjectOpen());

        EXPECT_TRUE(controller.requestSwitchProject(scene, clearColor, blankA,
                                                    Utils::Utf8::toUtf8String(blankA / "scenes/main.json")));
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::SwitchProject);
        ASSERT_TRUE(controller.pendingProjectRoot().has_value());
        EXPECT_EQ(controller.pendingProjectRoot()->lexically_normal(), blankA.lexically_normal());
        controller.cancelPendingAction();
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
        EXPECT_FALSE(controller.pendingProjectRoot().has_value());

        // 6. confirmCreateNewProject 创建 Blank 项目并勾选设为默认项目根目录，更新 projects_root.txt。
        const fs::path configDir = guard.root / "user_config";
        const auto configLayout = Editor::prepareUserConfigLayout(configDir);
        const fs::path projectsRootCfg = Utils::Utf8::toFsPath(configLayout.projectsRootFilePath);
        const fs::path newParent = guard.root / "CustomProjectsRoot";
        fs::create_directories(newParent);
        controller.setProjectsRootConfig(projectsRootCfg, configLayout.projectsRootWritable, {});
        controller.setRecentStoragePath(configLayout.recentFilePath, configLayout.recentWritable);
        controller.beginNewProject();
        controller.setNewProjectTemplate(Editor::ProjectTemplate::Blank);
        controller.setNewProjectParentDir(Utils::Utf8::toUtf8String(newParent));
        controller.setNewProjectName("FreshBlank");
        controller.setNewProjectSetAsDefaultRoot(true);
        fs::path createdRoot;
        std::string createdScene;
        ASSERT_TRUE(controller.confirmCreateNewProject(fileIO.get(), &createdRoot, &createdScene));
        EXPECT_EQ(createdRoot.lexically_normal(), (newParent / "FreshBlank").lexically_normal());
        EXPECT_TRUE(fs::is_regular_file(createdRoot / "scenes/main.json"));
        EXPECT_EQ(Editor::readProjectsRootDirectory(*fileIO, projectsRootCfg).lexically_normal(),
                  newParent.lexically_normal());

        // 7. clearRecentScenes 同步清空内存与磁盘 recent.txt。
        controller.recordRecentScene(createdScene);
        ASSERT_TRUE(controller.saveRecentScenes(fileIO.get()));
        ASSERT_EQ(Editor::readRecentSceneList(*fileIO, Utils::Utf8::toFsPath(configLayout.recentFilePath)).size(), 1u);
        ASSERT_TRUE(controller.clearRecentScenes(fileIO.get()));
        EXPECT_TRUE(controller.recentScenes().empty());
        EXPECT_TRUE(Editor::readRecentSceneList(*fileIO, Utils::Utf8::toFsPath(configLayout.recentFilePath)).empty());
    }
}  // namespace
