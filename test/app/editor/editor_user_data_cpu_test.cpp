#include "app/editor/editor_user_data.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/scene/scene.h"
#include "runtime/scene/scene_file.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#endif

namespace
{
    using namespace Incubator;
    namespace fs = std::filesystem;

    void setReadOnlyAttribute(const fs::path& path, bool readOnly)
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

    struct TempRootGuard
    {
        fs::path root;
        std::vector<fs::path> readOnlyFiles;

        explicit TempRootGuard(std::string_view prefix)
        {
            root = fs::temp_directory_path() /
                   (std::string(prefix) +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::error_code ec;
            fs::remove_all(root, ec);
            fs::create_directories(root);
        }

        ~TempRootGuard()
        {
            for (const auto& file : readOnlyFiles)
                setReadOnlyAttribute(file, false);
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    };

    TEST(EditorUserDataTest, DefaultUserConfigDirectoryUsesSharedIncubatorFolderInLocalAppData)
    {
        const fs::path dir = Editor::defaultUserConfigDirectory();
        ASSERT_FALSE(dir.empty());
        EXPECT_TRUE(dir.is_absolute());
        EXPECT_EQ(dir.filename(), "Incubator");
#ifdef _WIN32
        PWSTR known = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &known)) && known)
        {
            const fs::path expected = (fs::path(known) / "Incubator").lexically_normal();
            CoTaskMemFree(known);
            EXPECT_EQ(dir, expected);
        }
        else if (const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA"))
        {
            const fs::path expected = (fs::path(localAppData) / "Incubator").lexically_normal();
            EXPECT_EQ(dir, expected);
        }
#endif
    }

    TEST(EditorUserDataTest, RecentFilterRejectsTemplatesTestFixturesAndUnlocatedScenes)
    {
        const fs::path base = fs::temp_directory_path() / "incubator_recent_filter";
        const fs::path templateRoot = base / "engine_assets/templates";

        EXPECT_TRUE(Editor::isRecentSceneRecordable(
            base / Utils::Utf8::toFsPath("工作区/我的 项目/scenes/main.json"), templateRoot));
        EXPECT_FALSE(Editor::isRecentSceneRecordable("scenes/relative_only.json", templateRoot));
        EXPECT_FALSE(Editor::isRecentSceneRecordable(base / "loose/scene.json", templateRoot));
        EXPECT_FALSE(Editor::isRecentSceneRecordable(base / "assets/scenes/shadows.json", templateRoot));
        EXPECT_FALSE(Editor::isRecentSceneRecordable(templateRoot / "studio/scenes/studio.json", templateRoot));
        EXPECT_FALSE(Editor::isRecentSceneRecordable(base / "assets/templates/studio/scenes/studio.json", {}));
        EXPECT_FALSE(Editor::isRecentSceneRecordable(base / "build/test-fixtures/proj/scenes/a.json", templateRoot));
        EXPECT_FALSE(Editor::isRecentSceneRecordable(base / "repo/test/fixtures/proj/scenes/a.json", templateRoot));
    }

    TEST(EditorUserDataTest, ResolveStartupTargetFollowsPriorityAndSkipsMissingOrCorruptRecents)
    {
        TempRootGuard guard("incubator_startup_priority_");
        auto fileIO = FileIO::createPlatformFileIO();
        const fs::path configDir = guard.root / "config";
        const fs::path recentFile = configDir / "recent.txt";
        fs::create_directories(configDir);

        const fs::path projA = guard.root / Utils::Utf8::toFsPath("项目 A");
        const fs::path projB = guard.root / Utils::Utf8::toFsPath("项目 B");
        fs::create_directories(projA / "scenes");
        fs::create_directories(projA / "assets");
        fs::create_directories(projB / "scenes");
        fs::create_directories(projB / "assets");

        const Scene::Scene emptyScene;
        const std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        const fs::path sceneA = projA / "scenes" / "valid_a.json";
        const fs::path sceneB = projB / "scenes" / "valid_b.json";
        const fs::path corruptScene = projA / "scenes" / "corrupt.json";
        const fs::path missingScene = projA / "scenes" / "deleted.json";
        const fs::path templateScene = guard.root / "assets/templates/studio/scenes/studio.json";

        fs::create_directories(templateScene.parent_path());
        Scene::writeScene(*fileIO, Utils::Utf8::toUtf8String(sceneA), Scene::captureScene(emptyScene, clearColor));
        Scene::writeScene(*fileIO, Utils::Utf8::toUtf8String(sceneB), Scene::captureScene(emptyScene, clearColor));
        Scene::writeScene(*fileIO, Utils::Utf8::toUtf8String(templateScene), Scene::captureScene(emptyScene, clearColor));
        {
            std::ofstream bad(corruptScene, std::ios::binary);
            bad << "{ invalid json";
        }

        const std::string fallbackDefault = "assets/scenes/default_fallback.json";
        const App::EditorLaunchTarget noArgs{};

        // 1. 无 recent.txt 时退回默认启动内容。
        const auto noRecentTarget =
            Editor::resolveStartupTarget(noArgs, *fileIO, recentFile, fallbackDefault, guard.root / "assets/templates");
        EXPECT_FALSE(noRecentTarget.fromExplicitArgs);
        EXPECT_FALSE(noRecentTarget.fromRecent);
        EXPECT_TRUE(noRecentTarget.projectRoot.empty());
        EXPECT_EQ(noRecentTarget.scenePath, fallbackDefault);

        // 2. recent.txt 仅包含缺失、损坏或被排除条目时，退回默认启动内容。
        ASSERT_TRUE(Editor::writeRecentSceneList(*fileIO, recentFile, {
            Utils::Utf8::toUtf8String(missingScene),
            Utils::Utf8::toUtf8String(corruptScene),
            Utils::Utf8::toUtf8String(templateScene),
        }));
        const auto allInvalidTarget =
            Editor::resolveStartupTarget(noArgs, *fileIO, recentFile, fallbackDefault, guard.root / "assets/templates");
        EXPECT_FALSE(allInvalidTarget.fromRecent);
        EXPECT_EQ(allInvalidTarget.scenePath, fallbackDefault);

        // 3. 头部条目失效、后部条目有效时，自动跳过前面失效条选用第一条有效用户场景。
        ASSERT_TRUE(Editor::writeRecentSceneList(*fileIO, recentFile, {
            Utils::Utf8::toUtf8String(missingScene),
            Utils::Utf8::toUtf8String(corruptScene),
            Utils::Utf8::toUtf8String(templateScene),
            Utils::Utf8::toUtf8String(sceneA),
            Utils::Utf8::toUtf8String(sceneB),
        }));
        const auto recoveredTarget =
            Editor::resolveStartupTarget(noArgs, *fileIO, recentFile, fallbackDefault, guard.root / "assets/templates");
        EXPECT_TRUE(recoveredTarget.fromRecent);
        EXPECT_EQ(Utils::Utf8::toFsPath(recoveredTarget.projectRoot), projA.lexically_normal());
        EXPECT_EQ(Utils::Utf8::toFsPath(recoveredTarget.scenePath), sceneA.lexically_normal());

        // 4. 显式命令行参数优先级高于有效最近场景。
        const std::string projBStr = Utils::Utf8::toUtf8String(projB);
        const std::vector<std::string_view> explicitArgs = {"--project", projBStr};
        const auto explicitLaunch = App::parseEditorLaunchArgs(explicitArgs, guard.root);
        const auto explicitTarget = Editor::resolveStartupTarget(explicitLaunch, *fileIO, recentFile, fallbackDefault,
                                                                 guard.root / "assets/templates");
        EXPECT_TRUE(explicitTarget.fromExplicitArgs);
        EXPECT_FALSE(explicitTarget.fromRecent);
        EXPECT_EQ(Utils::Utf8::toFsPath(explicitTarget.projectRoot), projB.lexically_normal());
        EXPECT_EQ(Utils::Utf8::toFsPath(explicitTarget.scenePath), sceneB.lexically_normal());
    }

    TEST(EditorUserDataTest, PrepareUserConfigHandlesReadOnlyOrFileOccupiedConfigDirectory)
    {
        TempRootGuard guard("incubator_config_readonly_");

        // 目录路径被普通文件占用时提示警告而不阻断启动。
        const fs::path occupiedPath = guard.root / "occupied";
        {
            std::ofstream file(occupiedPath, std::ios::binary);
            file << "not a dir";
        }
        const auto occupiedLayout = Editor::prepareUserConfigLayout(occupiedPath);
        EXPECT_FALSE(occupiedLayout.layoutWritable);
        EXPECT_FALSE(occupiedLayout.recentWritable);
        EXPECT_FALSE(occupiedLayout.warning.empty());

        // layout.ini 和 recent.txt 只读时仍保留既有可读 ini 路径并给出警告。
        const fs::path roDir = guard.root / "ro_dir";
        fs::create_directories(roDir);
        const fs::path roLayoutIni = roDir / "layout.ini";
        const fs::path roRecent = roDir / "recent.txt";
        {
            std::ofstream f1(roLayoutIni, std::ios::binary);
            std::ofstream f2(roRecent, std::ios::binary);
            f1 << "[Window][Scene]\n";
            f2 << "";
        }
        setReadOnlyAttribute(roLayoutIni, true);
        setReadOnlyAttribute(roRecent, true);
        guard.readOnlyFiles.push_back(roLayoutIni);
        guard.readOnlyFiles.push_back(roRecent);

        const auto roLayout = Editor::prepareUserConfigLayout(roDir);
        EXPECT_FALSE(roLayout.layoutWritable);
        EXPECT_FALSE(roLayout.recentWritable);
        EXPECT_FALSE(roLayout.layoutIniPath.empty());
        EXPECT_FALSE(roLayout.warning.empty());
    }
}  // namespace
