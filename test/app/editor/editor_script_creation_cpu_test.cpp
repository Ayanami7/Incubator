#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "app/editor/assets/editor_script_creation.h"
#include "app/editor/editing/editor_controller.h"
#include "runtime/core/error/error.h"
#include "runtime/game/script/script_runtime.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_source.h"
#include "runtime/resource/script_source.h"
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
                path = fs::temp_directory_path() / "incubator_script_creation_cpu" / name;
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

        std::string readBinaryFile(const fs::path& file)
        {
            std::ifstream in(file, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }

        void writeBinaryFile(const fs::path& file, std::string_view content)
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
        }
    }  // namespace

    TEST(EditorScriptCreationTest, NormalizesValidNamesAndRejectsInvalidOnes)
    {
        EXPECT_EQ(Editor::normalizeNewScriptPath("PlayerMove"), "scripts/playermove.lua");
        EXPECT_EQ(Editor::normalizeNewScriptPath("PlayerMove.LUA"), "scripts/playermove.lua");
        EXPECT_EQ(Editor::normalizeNewScriptPath("_Helper_01.lua"), "scripts/_helper_01.lua");

        for (const std::string_view bad : {
                 "",
                 ".lua",
                 ".LUA",
                 "1abc",
                 "a b",
                 " a",
                 "a ",
                 "dir/a",
                 "dir\\a",
                 "C:a",
                 "a.lua.lua",
                 "a.txt",
                 "a.foo.lua",
                 "脚本",
                 "CON",
                 "nul.lua",
                 "COM1",
                 "LPT9.LUA",
                 "aux",
                 "prn",
             })
        {
            EXPECT_THROW(Editor::normalizeNewScriptPath(bad), Error::Exception) << "应拒绝名称: '" << bad << "'";
        }

        // 限制仅用于新建名称，已有中文脚本路径仍可规范化挂载。
        EXPECT_EQ(Resource::normalizeScriptPath("scripts/玩家控制.lua"), "scripts/玩家控制.lua");
    }

    TEST(EditorScriptCreationTest, CreatesExclusiveTemplateWithoutOverwritingAndRunsInScriptRuntime)
    {
        ScopedTempDir temp("exclusive_template");
        const fs::path projectRoot = temp.path / "project";
        const fs::path assetsRoot = projectRoot / "assets";
        fs::create_directories(assetsRoot);

        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource source(*fileIO, assetsRoot);

        // scripts 目录尚不存在，自动创建。
        EXPECT_FALSE(fs::exists(assetsRoot / "scripts"));
        const std::string first = Editor::createProjectScript(source, "PlayerMove.LUA");
        EXPECT_EQ(first, "scripts/playermove.lua");

        const fs::path firstFile = assetsRoot / "scripts/playermove.lua";
        const std::string content = readBinaryFile(firstFile);
        EXPECT_EQ(content, Editor::DEFAULT_SCRIPT_TEMPLATE);
        EXPECT_FALSE(content.starts_with("\xEF\xBB\xBF"));
        EXPECT_EQ(content.find('\r'), std::string::npos);
        ASSERT_FALSE(content.empty());
        EXPECT_EQ(content.back(), '\n');
        EXPECT_NE(content.find("---@type IncubatorBehaviour"), std::string::npos);
        EXPECT_EQ(content.find("---@class"), std::string::npos);

        // scripts 目录已存在，创建第二个脚本，不重复声明类。
        const std::string second = Editor::createProjectScript(source, "EnemyAI");
        EXPECT_EQ(second, "scripts/enemyai.lua");
        const std::string secondContent = readBinaryFile(assetsRoot / "scripts/enemyai.lua");
        EXPECT_NE(secondContent.find("---@type IncubatorBehaviour"), std::string::npos);
        EXPECT_EQ(secondContent.find("---@class"), std::string::npos);

        // 修改首个文件内容，验证大小写重名拒绝覆盖且旧内容原样保留。
        constexpr std::string_view kMarker = "-- keep original content\nreturn {}\n";
        writeBinaryFile(firstFile, kMarker);
        EXPECT_THROW(Editor::createProjectScript(source, "PLAYERMOVE"), Error::Exception);
        EXPECT_THROW(Editor::createProjectScript(source, "playermove.lua"), Error::Exception);
        EXPECT_EQ(readBinaryFile(firstFile), kMarker);

        // 项目根外无任何文件生成。
        size_t outsideCount = 0;
        for (const auto& entry : fs::directory_iterator(temp.path))
        {
            if (entry.path() != projectRoot)
                ++outsideCount;
        }
        EXPECT_EQ(outsideCount, 0u);

        // 使用真实 ScriptRuntime 加载执行新建脚本模板，变换保持不变。
        const std::string scriptText = Resource::readScriptSource(source, second);
        Scene::Scene scene;
        const auto entityId = scene.createEntity(nullptr, Scene::Transform(glm::vec3(1.0f, 2.0f, 3.0f)), true, "Actor");
        const Scene::Transform initialTransform(glm::vec3(1.0f, 2.0f, 3.0f));

        Game::ScriptRuntime runtime;
        size_t instanceId = 0;
        const auto loadRes = runtime.loadInstance(scene, entityId, scriptText, second, instanceId);
        ASSERT_TRUE(loadRes.ok) << loadRes.error;
        const auto startRes = runtime.startInstance(instanceId);
        ASSERT_TRUE(startRes.ok) << startRes.error;
        const auto updateRes = runtime.updateInstance(instanceId, 0.5, glm::vec2(1.0f, 0.0f));
        ASSERT_TRUE(updateRes.ok) << updateRes.error;

        const auto after = scene.lookup(entityId);
        ASSERT_TRUE(after.has_value());
        EXPECT_EQ(after->transform.position(), initialTransform.position());
        EXPECT_EQ(after->transform.rotation(), initialTransform.rotation());
        EXPECT_EQ(after->transform.scale(), initialTransform.scale());
    }

    TEST(EditorScriptCreationTest, RejectsScriptsDirectoryOccupiedByFile)
    {
        ScopedTempDir temp("scripts_file_conflict");
        const fs::path assetsRoot = temp.path / "assets";
        fs::create_directories(assetsRoot);
        const fs::path conflictPath = assetsRoot / "scripts";
        constexpr std::string_view kOld = "not a directory";
        writeBinaryFile(conflictPath, kOld);

        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource source(*fileIO, assetsRoot);
        EXPECT_THROW(Editor::createProjectScript(source, "Player"), Error::Exception);
        EXPECT_TRUE(fs::is_regular_file(conflictPath));
        EXPECT_EQ(readBinaryFile(conflictPath), kOld);
    }

    TEST(EditorScriptCreationTest, ControllerRequiresActiveProjectAndLeavesSceneHistoryUntouched)
    {
        ScopedTempDir temp("controller_state");
        const fs::path projectRoot = temp.path / "studio_copy";
        const fs::path assetsRoot = projectRoot / "assets";
        fs::create_directories(assetsRoot);

        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource source(*fileIO, assetsRoot);
        Editor::EditorController controller;
        std::string error;

        // 未绑定活动项目时拒绝创建。
        EXPECT_FALSE(controller.createScript(source, "Player", &error).has_value());
        EXPECT_FALSE(error.empty());
        EXPECT_FALSE(fs::exists(assetsRoot / "scripts/player.lua"));

        // 绑定项目后创建，刷新至 scripts 并聚焦，场景状态与历史不受影响。
        controller.setProjectRoot(projectRoot);
        Scene::Scene scene;
        const auto entityId = scene.createEntity(nullptr, Scene::Transform{}, true, "Keep");
        controller.select(entityId);
        ASSERT_FALSE(controller.isDirty());
        ASSERT_FALSE(controller.canUndo());
        ASSERT_FALSE(controller.canRedo());

        const auto created = controller.createScript(source, "Player", &error);
        ASSERT_TRUE(created.has_value()) << error;
        EXPECT_EQ(*created, "scripts/player.lua");
        EXPECT_EQ(controller.assetDirectory(), "scripts");
        EXPECT_EQ(controller.focusedAssetPath(), "scripts/player.lua");
        EXPECT_EQ(scene.entityCount(), 1u);
        EXPECT_EQ(controller.selected(), entityId);
        EXPECT_FALSE(scene.lookup(entityId)->script.has_value());
        EXPECT_FALSE(controller.isDirty());
        EXPECT_FALSE(controller.canUndo());
        EXPECT_FALSE(controller.canRedo());
        EXPECT_TRUE(fs::exists(assetsRoot / "scripts/player.lua"));
    }
}  // namespace Incubator::Test
