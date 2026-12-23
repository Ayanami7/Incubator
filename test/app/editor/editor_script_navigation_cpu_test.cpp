#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "app/editor/assets/editor_script_creation.h"
#include "app/editor/assets/editor_script_navigation.h"
#include "app/editor/editing/editor_controller.h"
#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/game/game_session.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_source.h"
#include "runtime/resource/resource_manager.h"
#include "runtime/scene/scene.h"

namespace Incubator::Test
{
    namespace
    {
        namespace fs = std::filesystem;

        struct ScopedTempDir
        {
            fs::path path;
            explicit ScopedTempDir(const char* name)
            {
                path = fs::temp_directory_path() / "incubator_script_nav_cpu" / name;
                std::error_code ec;
                fs::remove_all(path, ec);
                fs::create_directories(path);
            }
            ~ScopedTempDir()
            {
                std::error_code ec;
                fs::remove_all(path, ec);
            }
        };

        void writeText(const fs::path& file, std::string_view content)
        {
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
        }

        Editor::FileExistsFn makeFakeExists(std::vector<fs::path> existingFiles)
        {
            std::set<std::wstring> normalized;
            for (const auto& p : existingFiles)
                normalized.insert(p.lexically_normal().wstring());
            return [normalized = std::move(normalized)](const fs::path& candidate) {
                return normalized.contains(candidate.lexically_normal().wstring());
            };
        }
    }  // namespace

    TEST(EditorScriptNavigationTest, BuildsRequestsWithCandidateOrderChineseSpacesAndFallback)
    {
        ScopedTempDir temp("requests");
        const fs::path projectRoot = temp.path / Utils::Utf8::toFsPath("中文 项目");
        const fs::path scriptPath = projectRoot / "assets" / "scripts" / Utils::Utf8::toFsPath("玩家 控制.lua");
        writeText(scriptPath, Editor::DEFAULT_SCRIPT_TEMPLATE);

        const fs::path localCode = "C:/Users/Test User/AppData/Local/Programs/Microsoft VS Code/Code.exe";
        const fs::path programCode = "C:/Program Files/Microsoft VS Code/Code.exe";
        const fs::path notepad = "C:/Windows/System32/notepad.exe";
        const fs::path explorer = "C:/Windows/explorer.exe";

        Editor::ExternalToolPaths env{
            fs::path("C:/Users/Test User/AppData/Local"),
            fs::path("C:/Program Files"),
            fs::path("C:/Windows/System32"),
            fs::path("C:/Windows"),
        };

        // 候选顺序：优先 LOCALAPPDATA。
        {
            const auto exists = makeFakeExists({scriptPath, localCode, programCode, notepad, explorer});
            const auto req = Editor::buildOpenScriptRequest(scriptPath, 12u, env, exists);
            EXPECT_EQ(req.executable, localCode.lexically_normal());
            ASSERT_EQ(req.arguments.size(), 2u);
            EXPECT_EQ(req.arguments[0], L"--goto");
            EXPECT_EQ(req.arguments[1], scriptPath.lexically_normal().wstring() + L":12:1");
            EXPECT_TRUE(req.lineJumpSupported);
            EXPECT_NE(req.commandLine.find(L"--goto "), std::wstring::npos);
            EXPECT_NE(req.commandLine.find(L":12:1\""), std::wstring::npos);

            // 无行号不带 --goto。
            const auto reqNoLine = Editor::buildOpenScriptRequest(scriptPath, std::nullopt, env, exists);
            ASSERT_EQ(reqNoLine.arguments.size(), 1u);
            EXPECT_EQ(reqNoLine.arguments[0], scriptPath.lexically_normal().wstring());

            // Explorer 定位使用 /select,"<绝对路径>"。
            const auto reveal = Editor::buildRevealScriptRequest(scriptPath, env, exists);
            EXPECT_EQ(reveal.executable, explorer.lexically_normal());
            EXPECT_NE(reveal.commandLine.find(L"/select,\"" + scriptPath.lexically_normal().wstring() + L"\""),
                      std::wstring::npos);

            // 打开项目根。
            const auto openProj = Editor::buildOpenProjectRequest(projectRoot, env, exists);
            EXPECT_EQ(openProj.executable, localCode.lexically_normal());
            ASSERT_EQ(openProj.arguments.size(), 1u);
            EXPECT_EQ(openProj.arguments[0], projectRoot.lexically_normal().wstring());
        }

        // 次优选择 ProgramFiles。
        {
            const auto exists = makeFakeExists({scriptPath, programCode, notepad, explorer});
            const auto req = Editor::buildOpenScriptRequest(scriptPath, std::nullopt, env, exists);
            EXPECT_EQ(req.executable, programCode.lexically_normal());
        }

        // 无 VS Code：单文件回退 notepad.exe 并提示不支持跳行；打开项目直接抛错，不用记事本。
        {
            const auto exists = makeFakeExists({scriptPath, notepad, explorer});
            const auto req = Editor::buildOpenScriptRequest(scriptPath, 7u, env, exists);
            EXPECT_EQ(req.executable, notepad.lexically_normal());
            EXPECT_FALSE(req.lineJumpSupported);
            ASSERT_EQ(req.arguments.size(), 1u);
            EXPECT_EQ(req.arguments[0], scriptPath.lexically_normal().wstring());
            EXPECT_NE(req.notice.find("7"), std::string::npos);

            EXPECT_THROW(Editor::buildOpenProjectRequest(projectRoot, env, exists), Error::Exception);
        }

        // 缺失文件报错。
        {
            const auto exists = makeFakeExists({localCode, notepad, explorer});
            EXPECT_THROW(Editor::buildOpenScriptRequest(projectRoot / "assets/scripts/missing.lua", 1u, env, exists),
                         Error::Exception);
            EXPECT_THROW(Editor::buildRevealScriptRequest(projectRoot / "assets/scripts/missing.lua", env, exists),
                         Error::Exception);
        }
    }

    TEST(EditorScriptNavigationTest, ControllerChecksSyntaxCapturesLaunchFailuresAndReportsStructuredLocations)
    {
        ScopedTempDir temp("controller_nav");
        const fs::path projectRoot = temp.path / "project_a";
        const fs::path assetsRoot = projectRoot / "assets";
        fs::create_directories(assetsRoot);

        const fs::path okPath = assetsRoot / "scripts/ok.lua";
        const fs::path syntaxBadPath = assetsRoot / "scripts/syntax_bad.lua";
        const fs::path topBadPath = assetsRoot / "scripts/top_bad.lua";
        const fs::path startBadPath = assetsRoot / "scripts/start_bad.lua";
        const fs::path updateBadPath = assetsRoot / "scripts/update_bad.lua";
        const fs::path protoBadPath = assetsRoot / "scripts/proto_bad.lua";
        writeText(okPath, Editor::DEFAULT_SCRIPT_TEMPLATE);
        writeText(syntaxBadPath, "local B = {}\nfunction B:update( end\n");
        writeText(topBadPath, "local a = 1\nerror('top boom')\nreturn {}\n");
        writeText(startBadPath,
                  "local B = {}\n"
                  "function B:start()\n"
                  "    error('start boom')\n"
                  "end\n"
                  "return B\n");
        writeText(updateBadPath,
                  "local B = {}\n"
                  "function B:update(dt)\n"
                  "    -- comment\n"
                  "    error('update boom')\n"
                  "end\n"
                  "return B\n");
        writeText(protoBadPath, "return 42\n");

        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource source(*fileIO, assetsRoot);
        Editor::EditorController controller;
        controller.setProjectRoot(projectRoot);

        // 注入可失败的假启动器，捕获请求而不启动外部程序。
        std::vector<Editor::ExternalLaunchRequest> captured;
        bool failNextLaunch = false;
        const fs::path fakeCode = "C:/Fake/Programs/Microsoft VS Code/Code.exe";
        const Editor::ExternalToolPaths env{fs::path("C:/Fake"), std::nullopt, std::nullopt, std::nullopt};
        controller.setExternalLauncher(
            [&](const Editor::ExternalLaunchRequest& req, std::string& errorOut) {
                captured.push_back(req);
                if (failNextLaunch)
                {
                    errorOut = "simulated launch failure";
                    return false;
                }
                return true;
            },
            env, makeFakeExists({okPath, syntaxBadPath, fakeCode}));

        // 浏览子目录仍打开项目根，绝不是 assets 或当前目录。
        Resource::ResourceManager::instance().bindAssetSource(&source);
        ASSERT_TRUE(controller.browseDirectory("scripts"));
        EXPECT_TRUE(controller.openProjectInVsCode());
        ASSERT_EQ(captured.size(), 1u);
        EXPECT_EQ(captured.back().arguments[0], projectRoot.lexically_normal().wstring());
        Resource::ResourceManager::instance().bindAssetSource(nullptr);

        // 启动失败返回 false 并保留可诊断错误信息，不重试。
        failNextLaunch = true;
        std::string launchErr;
        EXPECT_FALSE(controller.openScript(source, "scripts/ok.lua", 1u, &launchErr));
        EXPECT_NE(launchErr.find("simulated launch failure"), std::string::npos);
        EXPECT_EQ(captured.size(), 2u);
        failNextLaunch = false;

        // 语法检查：Task 01 模板通过，固定行语法错给出第 2 行，缺失文件无行号。
        const auto okCheck = controller.checkScriptSyntax(source, "scripts/ok.lua");
        EXPECT_TRUE(okCheck.ok);
        const auto badCheck = controller.checkScriptSyntax(source, "scripts/syntax_bad.lua");
        EXPECT_FALSE(badCheck.ok);
        EXPECT_EQ(badCheck.virtualPath, "scripts/syntax_bad.lua");
        EXPECT_EQ(badCheck.line, 2u);
        const auto missingCheck = controller.checkScriptSyntax(source, "scripts/missing.lua");
        EXPECT_FALSE(missingCheck.ok);
        EXPECT_EQ(missingCheck.virtualPath, "scripts/missing.lua");
        EXPECT_FALSE(missingCheck.line.has_value());

        // 返回非表通过纯编译但 Play 装载失败无行号。
        EXPECT_TRUE(controller.checkScriptSyntax(source, "scripts/proto_bad.lua").ok);
        {
            Scene::Scene scene;
            const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, "Proto");
            ASSERT_TRUE(scene.setScriptComponent(id, "scripts/proto_bad.lua"));
            try
            {
                Game::GameSession game(scene, {0, 0, 0, 1}, source);
                FAIL() << "预期抛出 ScriptLoadException";
            }
            catch (const Game::ScriptLoadException& ex)
            {
                EXPECT_EQ(ex.location().virtualPath, "scripts/proto_bad.lua");
                EXPECT_FALSE(ex.location().line.has_value());
            }
        }

        // 顶层、start、update 失败均返回准确行号。
        for (const auto& [path, expectedLine] :
             std::vector<std::pair<std::string, uint32_t>>{
                 {"scripts/top_bad.lua", 2u},
                 {"scripts/start_bad.lua", 3u},
             })
        {
            Scene::Scene scene;
            const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, "Fail");
            ASSERT_TRUE(scene.setScriptComponent(id, path));
            try
            {
                Game::GameSession game(scene, {0, 0, 0, 1}, source);
                FAIL() << "预期抛出 ScriptLoadException: " << path;
            }
            catch (const Game::ScriptLoadException& ex)
            {
                EXPECT_EQ(ex.location().virtualPath, path);
                EXPECT_EQ(ex.location().line, expectedLine);
            }
        }

        {
            Scene::Scene scene;
            const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, "UpdateFail");
            ASSERT_TRUE(scene.setScriptComponent(id, "scripts/update_bad.lua"));
            Game::GameSession game(scene, {0, 0, 0, 1}, source);
            game.tick(0.1);  // 首帧
            game.tick(0.1);  // 触发 update
            EXPECT_FALSE(game.scriptError().empty());
            ASSERT_TRUE(game.scriptErrorLocation().has_value());
            EXPECT_EQ(game.scriptErrorLocation()->virtualPath, "scripts/update_bad.lua");
            EXPECT_EQ(game.scriptErrorLocation()->line, 4u);
        }
    }
}  // namespace Incubator::Test
