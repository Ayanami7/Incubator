#include "app/common/startup_config.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"

namespace
{
    using namespace Incubator;

    TEST(StartupConfigTest, DefaultsAndPartialFieldsLeaveOtherOptionsUnchanged)
    {
        const auto defaults = App::decodeStartupConfig("{}");
        EXPECT_EQ(defaults.options.window.title, "Incubator Engine");
        EXPECT_EQ(defaults.options.window.width, 1920);
        EXPECT_EQ(defaults.options.window.height, 1080);
        EXPECT_EQ(defaults.startupScene, App::DEFAULT_STARTUP_SCENE);
        const auto partial = App::decodeStartupConfig(R"({"window":{"width":900},"unknown":true})");
        EXPECT_EQ(partial.options.window.width, 900);
        EXPECT_EQ(partial.options.window.height, defaults.options.window.height);
        EXPECT_EQ(partial.options.vertexShader, defaults.options.vertexShader);
        EXPECT_EQ(partial.options.validation, defaults.options.validation);
        EXPECT_EQ(partial.options.clearColor, defaults.options.clearColor);
    }

    TEST(StartupConfigTest, ReadsUtf8TitleAndScenePathWithoutRebasing)
    {
        const auto config = App::decodeStartupConfig(
            R"({"window":{"title":"场景编辑","width":960,"height":540},"startupScene":"场景/主场景.json"})");
        EXPECT_EQ(config.options.window.title, "场景编辑");
        EXPECT_EQ(config.options.window.width, 960);
        EXPECT_EQ(config.options.window.height, 540);
        EXPECT_EQ(config.startupScene, "场景/主场景.json");
    }

    TEST(StartupConfigTest, RejectsInvalidFieldsWithContext)
    {
        const std::pair<std::string_view, std::string_view> cases[] = {
            {"[]", "JSON"}, {"{", "JSON"}, {"{}{}", "JSON"},
            {R"({"window":null})", "window"}, {R"({"window":{"width":0}})", "window.width"},
            {R"({"window":{"width":2147483648}})", "window.width"},
            {R"({"window":{"height":-1}})", "window.height"},
            {R"({"window":{"height":720.0}})", "window.height"},
            {R"({"window":{"title":1}})", "window.title"},
            {R"({"window":{"title":"a\u0000b"}})", "window.title"},
            {R"({"startupScene":null})", "startupScene"}, {R"({"startupScene":""})", "startupScene"},
            {R"({"startupScene":"a\u0000b"})", "startupScene"},
            {std::string_view("{}\0{}", 5), "JSON"}, {"\xff", "JSON"}};
        for (const auto& [json, field] : cases)
        {
            SCOPED_TRACE(json);
            try
            {
                App::decodeStartupConfig(json);
                FAIL() << "accepted invalid config";
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::CONFIG);
                EXPECT_NE(error.message().find(field), std::string::npos);
            }
        }
    }

    TEST(StartupConfigTest, FileReadsUseDefaultsOnlyWhenMissingAndKeepWorkingDirectory)
    {
        namespace fs = std::filesystem;
        const auto cwd = fs::current_path();
        const auto directory = cwd / "review/startup-config";
        fs::create_directories(directory);
        const auto path = directory / Utils::Utf8::toFsPath("启动.json");
        const auto utf8 = Utils::Utf8::toUtf8String(path);
        auto io = FileIO::createPlatformFileIO();
        fs::remove(path);
        EXPECT_EQ(App::readStartupConfig(*io, utf8).startupScene, App::DEFAULT_STARTUP_SCENE);
        {
            std::ofstream file(path, std::ios::binary);
            file << R"({"startupScene":"assets/scenes/主场景.json"})";
        }
        EXPECT_EQ(App::readStartupConfig(*io, utf8).startupScene, "assets/scenes/主场景.json");
        {
            std::ofstream file(path, std::ios::binary);
            file << R"({"window":{"width":0}})";
        }
        try
        {
            App::readStartupConfig(*io, utf8);
            FAIL() << "accepted invalid config file";
        }
        catch (const Error::Exception& error)
        {
            EXPECT_EQ(error.code(), Error::Code::CONFIG);
            EXPECT_NE(error.message().find(utf8), std::string::npos);
            EXPECT_NE(error.message().find("window.width"), std::string::npos);
        }
        EXPECT_THROW(App::readStartupConfig(*io, Utils::Utf8::toUtf8String(directory)), Error::Exception);
        EXPECT_EQ(fs::current_path(), cwd);
        fs::remove(path);
    }

    TEST(StartupConfigTest, ParsesProjectAndSceneLaunchArgsWithUtf8AndRelativePaths)
    {
        namespace fs = std::filesystem;
        const fs::path root =
            fs::temp_directory_path() /
            ("incubator-launch-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::remove_all(root);

        const fs::path launchCwd = root / Utils::Utf8::toFsPath("启动 目录");
        const fs::path projSingle = launchCwd / Utils::Utf8::toFsPath("项目 单场景");
        const fs::path projMulti = root / Utils::Utf8::toFsPath("项目 多场景");
        fs::create_directories(projSingle / "scenes");
        fs::create_directories(projSingle / "assets");
        fs::create_directories(projMulti / "scenes" / "nested");
        fs::create_directories(projMulti / "assets");

        {
            std::ofstream out(projSingle / "scenes" / Utils::Utf8::toFsPath("主场景.json"));
            out << "{}";
        }
        {
            std::ofstream out1(projMulti / "scenes" / "a.json");
            std::ofstream out2(projMulti / "scenes" / "nested" / Utils::Utf8::toFsPath("中文.json"));
            std::ofstream ignore(projMulti / "scenes" / "notes.txt");
            out1 << "{}";
            out2 << "{}";
            ignore << "ignored";
        }

        // 无参数保持 Default 模式。
        const auto emptyTarget = App::parseEditorLaunchArgs({}, launchCwd);
        EXPECT_EQ(emptyTarget.mode, App::EditorLaunchMode::Default);
        EXPECT_TRUE(emptyTarget.projectRoot.empty());
        EXPECT_TRUE(emptyTarget.scenePath.empty());

        // 相对 --project 解析带中文/空格且单场景直接选中，即使末尾带斜杠。
        const std::vector<std::string_view> singleArgs = {"--project", "项目 单场景/"};
        const auto singleTarget = App::parseEditorLaunchArgs(singleArgs, launchCwd);
        EXPECT_EQ(singleTarget.mode, App::EditorLaunchMode::Project);
        EXPECT_EQ(Utils::Utf8::toFsPath(singleTarget.projectRoot), projSingle.lexically_normal());
        EXPECT_EQ(Utils::Utf8::toFsPath(singleTarget.scenePath),
                  (projSingle / "scenes" / Utils::Utf8::toFsPath("主场景.json")).lexically_normal());
        ASSERT_EQ(singleTarget.projectScenes.size(), 1u);

        // --project 多场景时不直接选中场景，列出全部 .json 供选择器使用。
        const std::string multiRel = Utils::Utf8::toUtf8String(fs::path("..") / Utils::Utf8::toFsPath("项目 多场景"));
        const std::vector<std::string_view> multiArgs = {"--project", multiRel};
        const auto multiTarget = App::parseEditorLaunchArgs(multiArgs, launchCwd);
        EXPECT_EQ(multiTarget.mode, App::EditorLaunchMode::Project);
        EXPECT_EQ(Utils::Utf8::toFsPath(multiTarget.projectRoot), projMulti.lexically_normal());
        EXPECT_TRUE(multiTarget.scenePath.empty());
        EXPECT_EQ(multiTarget.projectScenes.size(), 2u);

        // --scene=<file> 位于子目录 scenes/nested/ 下时也能推导出正确项目根目录。
        const std::string nestedSceneArg =
            "--scene=" + Utils::Utf8::toUtf8String(projMulti / "scenes" / "nested" / Utils::Utf8::toFsPath("中文.json"));
        const std::vector<std::string_view> sceneArgs = {nestedSceneArg};
        const auto sceneTarget = App::parseEditorLaunchArgs(sceneArgs, launchCwd);
        EXPECT_EQ(sceneTarget.mode, App::EditorLaunchMode::Scene);
        EXPECT_EQ(Utils::Utf8::toFsPath(sceneTarget.projectRoot), projMulti.lexically_normal());
        EXPECT_EQ(Utils::Utf8::toFsPath(sceneTarget.scenePath),
                  (projMulti / "scenes" / "nested" / Utils::Utf8::toFsPath("中文.json")).lexically_normal());

        // 同名子目录不是项目边界。存在独立 assets 后才优先选取内层项目。
        const auto nestedRoot = projMulti / "scenes" / "nested";
        const auto nestedFile = nestedRoot / "scenes" / "level.json";
        fs::create_directories(nestedFile.parent_path());
        std::ofstream(nestedFile) << "{}";
        const std::string nestedArg = "--scene=" + Utils::Utf8::toUtf8String(nestedFile);
        const std::vector<std::string_view> args{nestedArg};
        const auto nestedTarget = App::parseEditorLaunchArgs(args, launchCwd);
        EXPECT_EQ(Utils::Utf8::toFsPath(nestedTarget.projectRoot), projMulti);
        fs::create_directories(nestedRoot / "assets");
        EXPECT_EQ(App::deriveProjectRootFromSceneFile(nestedFile), nestedRoot);

        fs::remove_all(root);
    }

    TEST(StartupConfigTest, RejectsInvalidAndConflictingLaunchArgs)
    {
        namespace fs = std::filesystem;
        const fs::path root =
            fs::temp_directory_path() /
            ("incubator-launch-bad-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::remove_all(root);
        fs::create_directories(root / "valid_proj" / "scenes");
        fs::create_directories(root / "not_a_project");
        fs::create_directories(root / "loose_dir");
        fs::create_directories(root / "legacy_assets" / "assets" / "scenes");
        {
            std::ofstream s1(root / "valid_proj" / "scenes" / "ok.json");
            std::ofstream s2(root / "loose_dir" / "loose.json");
            std::ofstream s3(root / "valid_proj" / "scenes" / "not_json.txt");
            std::ofstream s4(root / "legacy_assets" / "assets" / "scenes" / "flat.json");
            s1 << "{}";
            s2 << "{}";
            s3 << "{}";
            s4 << "{}";
        }

        EXPECT_EQ(App::deriveProjectRootFromSceneFile(root / "valid_proj/scenes/ok.json"), root / "valid_proj");
        const std::vector<std::vector<std::string_view>> badCases = {
            {"--project"},
            {"--scene"},
            {"--project="},
            {"--scene", ""},
            {"--unknown"},
            {"positional.json"},
            {"--project", "valid_proj", "--project", "valid_proj"},
            {"--scene", "valid_proj/scenes/ok.json", "--scene", "valid_proj/scenes/ok.json"},
            {"--project", "valid_proj", "--scene", "valid_proj/scenes/ok.json"},
            {"--project", "missing_dir"},
            {"--project", "valid_proj/scenes/ok.json"},
            {"--project", "not_a_project"},
            {"--scene", "valid_proj/scenes/missing.json"},
            {"--scene", "valid_proj/scenes/not_json.txt"},
            {"--scene", "loose_dir/loose.json"},
            {"--scene", "legacy_assets/assets/scenes/flat.json"},
        };

        for (const auto& args : badCases)
        {
            EXPECT_THROW(App::parseEditorLaunchArgs(args, root), Error::Exception);
        }

        fs::remove_all(root);
    }
}  // namespace
