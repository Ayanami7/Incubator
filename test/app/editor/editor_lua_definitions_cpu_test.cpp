#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "app/editor/assets/editor_lua_definitions.h"
#include "app/editor/editing/editor_controller.h"
#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/file_handle.h"
#include "runtime/platform/fileio/fileio.h"

namespace Incubator::Test
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace NativeIO = Incubator::FileIO;

        struct ScopedTempDir
        {
            fs::path path;
            explicit ScopedTempDir(const char* name)
            {
                path = fs::temp_directory_path() / "incubator_lua_defs_cpu" / name;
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

        std::string readFileText(const fs::path& file)
        {
            std::ifstream in(file, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }

        void writeFileText(const fs::path& file, std::string_view text)
        {
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
        }

        class FailingReplaceFileIO final : public NativeIO::FileIO
        {
        public:
            FailingReplaceFileIO() : inner_(NativeIO::createPlatformFileIO()) {}
            bool exists(const fs::path& p) override { return inner_->exists(p); }
            uint64_t getFileSize(const fs::path& p) override { return inner_->getFileSize(p); }
            bool remove(const fs::path& p) override { return inner_->remove(p); }
            std::unique_ptr<NativeIO::FileHandle> open(const fs::path& p, NativeIO::OpenMode m,
                                                       NativeIO::ShareMode s) override
            {
                return inner_->open(p, m, s);
            }
            std::pair<fs::path, std::unique_ptr<NativeIO::FileHandle>> createTemporarySibling(const fs::path& p) override
            {
                return inner_->createTemporarySibling(p);
            }
            void replaceFile(const fs::path&, const fs::path&) override
            {
                throw Error::Exception(Error::Code::IO, "simulated replace failure");
            }
            std::vector<NativeIO::DirectoryEntry> listDirectory(const fs::path& p) override
            {
                return inner_->listDirectory(p);
            }
            bool directoryExists(const fs::path& p) override { return inner_->directoryExists(p); }
            bool createDirectory(const fs::path& p) override { return inner_->createDirectory(p); }
            bool removeDirectory(const fs::path& p) override { return inner_->removeDirectory(p); }

        private:
            std::unique_ptr<NativeIO::FileIO> inner_;
        };
    }  // namespace

    TEST(EditorLuaDefinitionsTest, DeployedDefinitionsMatchSourceAndDeclareExpectedApi)
    {
        const fs::path sourceFile = Utils::Utf8::toFsPath(INCUBATOR_LUA_DEFINITIONS_SOURCE);
        const fs::path deployedFile = Utils::Utf8::toFsPath(TEST_APP_DIR) / "editor_resources" / "incubator.lua";
        ASSERT_TRUE(fs::exists(sourceFile)) << sourceFile.string();
        ASSERT_TRUE(fs::exists(deployedFile)) << deployedFile.string();

        const std::string src = readFileText(sourceFile);
        const std::string deployed = readFileText(deployedFile);
        EXPECT_EQ(src, deployed);
        EXPECT_NE(src.find("---@meta"), std::string::npos);
        for (const char* method : {
                 "IncubatorEntity:translate",
                 "IncubatorEntity:rotateY",
                 "IncubatorEntity:getPosition",
                 "IncubatorEntity:setPosition",
                 "IncubatorEntity:getScale",
                 "IncubatorEntity:setScale",
                 "IncubatorEntity:getWorldPosition",
                 "IncubatorEntity:isVisible",
                 "IncubatorEntity:setVisible",
                 "IncubatorEntity:getName",
                 "Input.movement()",
             })
        {
            EXPECT_NE(src.find(method), std::string::npos) << "缺少声明: " << method;
        }
    }

    TEST(EditorLuaDefinitionsTest, ExportsUpdatesSkipsIdenticalAndIsolatesProjectsAndErrors)
    {
        ScopedTempDir temp("export_flow");
        const fs::path deployedSource = Utils::Utf8::toFsPath(TEST_APP_DIR) / "editor_resources" / "incubator.lua";
        const std::string expectedContent = readFileText(deployedSource);

        const fs::path projectA = temp.path / "project_a";
        const fs::path projectB = temp.path / "project_b";
        fs::create_directories(projectA / "assets");
        fs::create_directories(projectB / "assets");
        const fs::path userConfig = projectA / ".vscode/settings.json";
        constexpr std::string_view kUserSettings = "{\n  \"editor.tabSize\": 2\n}\n";
        writeFileText(userConfig, kUserSettings);

        auto fileIO = FileIO::createPlatformFileIO();
        Editor::EditorController controller;
        controller.setLuaDefinitionsSourcePath(deployedSource);

        // 无活动项目时拒绝写入。
        EXPECT_FALSE(controller.generateLuaApiDefinitions(*fileIO, false).has_value());

        // 首次生成到项目 A 的 .incubator/scripting/incubator.lua，不污染 assets/ 与用户配置。
        controller.setProjectRoot(projectA);
        const auto created = controller.generateLuaApiDefinitions(*fileIO, false);
        ASSERT_TRUE(created.has_value());
        EXPECT_EQ(created->status, Editor::LuaDefinitionsStatus::Created);
        const fs::path targetA = projectA / ".incubator/scripting/incubator.lua";
        ASSERT_TRUE(fs::exists(targetA));
        EXPECT_EQ(readFileText(targetA), expectedContent);
        EXPECT_FALSE(fs::exists(projectA / "assets/incubator.lua"));
        EXPECT_FALSE(fs::exists(projectB / ".incubator/scripting/incubator.lua"));
        EXPECT_EQ(readFileText(userConfig), kUserSettings);

        // 相同内容不写盘，返回 UpToDate。
        const auto beforeTime = fs::last_write_time(targetA);
        const auto upToDate = controller.generateLuaApiDefinitions(*fileIO, false);
        ASSERT_TRUE(upToDate.has_value());
        EXPECT_EQ(upToDate->status, Editor::LuaDefinitionsStatus::UpToDate);
        EXPECT_EQ(fs::last_write_time(targetA), beforeTime);

        // 内容不同时先返回确认请求且不覆盖旧文件。
        constexpr std::string_view kCustom = "-- custom local defs\n";
        writeFileText(targetA, kCustom);
        const auto confirmNeeded = controller.generateLuaApiDefinitions(*fileIO, false);
        ASSERT_TRUE(confirmNeeded.has_value());
        EXPECT_EQ(confirmNeeded->status, Editor::LuaDefinitionsStatus::NeedsOverwriteConfirmation);
        EXPECT_EQ(readFileText(targetA), kCustom);

        // 写入失败保留已有内容。
        FailingReplaceFileIO failingIO;
        EXPECT_FALSE(controller.generateLuaApiDefinitions(failingIO, true).has_value());
        EXPECT_EQ(readFileText(targetA), kCustom);

        // 确认替换后更新为部署源内容。
        const auto updated = controller.generateLuaApiDefinitions(*fileIO, true);
        ASSERT_TRUE(updated.has_value());
        EXPECT_EQ(updated->status, Editor::LuaDefinitionsStatus::Updated);
        EXPECT_EQ(readFileText(targetA), expectedContent);

        // 缺失部署源仅此操作失败，不破坏已有副本。
        controller.setLuaDefinitionsSourcePath(temp.path / "missing_incubator.lua");
        EXPECT_FALSE(controller.generateLuaApiDefinitions(*fileIO, true).has_value());
        EXPECT_EQ(readFileText(targetA), expectedContent);

        // 项目 B 独立生成，A 副本保持不变。
        controller.setLuaDefinitionsSourcePath(deployedSource);
        controller.setProjectRoot(projectB);
        const auto createdB = controller.generateLuaApiDefinitions(*fileIO, false);
        ASSERT_TRUE(createdB.has_value());
        EXPECT_EQ(createdB->status, Editor::LuaDefinitionsStatus::Created);
        EXPECT_EQ(readFileText(projectB / ".incubator/scripting/incubator.lua"), expectedContent);
        EXPECT_EQ(readFileText(targetA), expectedContent);
        EXPECT_FALSE(controller.isDirty());
        EXPECT_FALSE(controller.canUndo());
    }
}  // namespace Incubator::Test
