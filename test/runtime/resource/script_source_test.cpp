#include "runtime/resource/script_source.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_source.h"

namespace Incubator::Resource
{
    namespace
    {
        class TempAssetRoot
        {
        public:
            explicit TempAssetRoot(std::string_view tag)
            {
                const auto base = std::filesystem::temp_directory_path() / "incubator_script_source_tests";
                path_ = base / Utils::Utf8::toFsPath(tag);
                std::filesystem::remove_all(path_);
                std::filesystem::create_directories(path_);
            }

            ~TempAssetRoot()
            {
                std::error_code ec;
                std::filesystem::remove_all(path_, ec);
            }

            const std::filesystem::path& path() const noexcept
            {
                return path_;
            }

            void writeBytes(std::string_view relativeUtf8, const std::string& bytes) const
            {
                const auto filePath = path_ / Utils::Utf8::toFsPath(relativeUtf8);
                std::filesystem::create_directories(filePath.parent_path());
                std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
                ASSERT_TRUE(out.is_open()) << Utils::Utf8::toUtf8String(filePath);
                out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                ASSERT_TRUE(out.good());
            }

        private:
            std::filesystem::path path_;
        };

        void expectConfigError(std::string_view path)
        {
            try
            {
                (void)normalizeScriptPath(path);
                FAIL() << "Expected CONFIG error for path: " << path;
            }
            catch (const Error::Exception& ex)
            {
                EXPECT_EQ(ex.code(), Error::Code::CONFIG) << ex.message();
            }
        }
    }  // namespace

    TEST(ScriptSourceTest, DiscoversLuaFilesCaseInsensitivelyAndNormalizesPaths)
    {
        TempAssetRoot root("discover_and_normalize");
        root.writeBytes("scripts/Player.LUA", "return {}\n");
        root.writeBytes("scripts/中文 目录/行为 脚本.Lua", "return {}\n");
        root.writeBytes("scripts/notes.txt", "hello");

        auto fileIO = FileIO::createPlatformFileIO();
        AssetSource source(*fileIO, root.path());
        const auto entries = source.listDirectory("scripts");
        ASSERT_EQ(entries.size(), 3u);
        EXPECT_EQ(entries[0].path, "scripts/notes.txt");
        EXPECT_EQ(entries[0].kind, AssetKind::File);
        EXPECT_EQ(entries[1].path, "scripts/player.lua");
        EXPECT_EQ(entries[1].kind, AssetKind::Script);
        EXPECT_EQ(entries[2].path, "scripts/中文 目录");
        EXPECT_EQ(entries[2].kind, AssetKind::Directory);

        const auto subEntries = source.listDirectory("scripts/中文 目录");
        ASSERT_EQ(subEntries.size(), 1u);
        EXPECT_EQ(subEntries[0].kind, AssetKind::Script);

        EXPECT_EQ(normalizeScriptPath("Scripts\\Sub\\./Player.LUA"), "scripts/sub/player.lua");
        EXPECT_EQ(normalizeScriptPath("scripts/中文 目录/行为 脚本.Lua"), "scripts/中文 目录/行为 脚本.lua");
    }

    TEST(ScriptSourceTest, RejectsInvalidPathsWithConfigError)
    {
        expectConfigError("");
        expectConfigError(".");
        expectConfigError("..");
        expectConfigError("../outside.lua");
        expectConfigError("scripts/../../outside.lua");
        expectConfigError("/scripts/player.lua");
        expectConfigError("\\scripts\\player.lua");
        expectConfigError("C:/scripts/player.lua");
        expectConfigError("C:player.lua");
        expectConfigError("scripts/player.txt");
        expectConfigError("scripts/player");
        expectConfigError(std::string("scripts/\xff.lua", 13));
        expectConfigError(std::string("scripts/a\0b.lua", 15));
    }

    TEST(ScriptSourceTest, ReadsUtf8WithOptionalBomAndRejectsMissingOrInvalidEncoding)
    {
        TempAssetRoot root("read_and_validate");
        root.writeBytes("scripts/bom.lua", "\xEF\xBB\xBFreturn { name = '中文' }\n");
        root.writeBytes("scripts/bad_utf8.lua", std::string("\xff\xfe", 2));
        root.writeBytes("scripts/nul.lua", std::string("return '\0'", 10));

        auto fileIO = FileIO::createPlatformFileIO();
        AssetSource source(*fileIO, root.path());
        EXPECT_EQ(readScriptSource(source, "Scripts/BOM.LUA"), "return { name = '中文' }\n");

        EXPECT_THROW(
            {
                try
                {
                    (void)readScriptSource(source, "scripts/missing.lua");
                }
                catch (const Error::Exception& ex)
                {
                    EXPECT_EQ(ex.code(), Error::Code::IO);
                    EXPECT_NE(ex.message().find("scripts/missing.lua"), std::string::npos);
                    throw;
                }
            },
            Error::Exception);

        EXPECT_THROW(
            {
                try
                {
                    (void)readScriptSource(source, "scripts/bad_utf8.lua");
                }
                catch (const Error::Exception& ex)
                {
                    EXPECT_EQ(ex.code(), Error::Code::IO);
                    throw;
                }
            },
            Error::Exception);

        EXPECT_THROW(
            {
                try
                {
                    (void)readScriptSource(source, "scripts/nul.lua");
                }
                catch (const Error::Exception& ex)
                {
                    EXPECT_EQ(ex.code(), Error::Code::IO);
                    throw;
                }
            },
            Error::Exception);
    }

    TEST(ScriptSourceTest, ReloadsImmediatelyAfterOverwriteAndIsolatesRoots)
    {
        TempAssetRoot rootA("root_a");
        TempAssetRoot rootB("root_b");
        rootA.writeBytes("scripts/shared.lua", "return 1\n");
        rootB.writeBytes("scripts/shared.lua", "return 2\n");

        auto fileIO = FileIO::createPlatformFileIO();
        AssetSource sourceA(*fileIO, rootA.path());
        AssetSource sourceB(*fileIO, rootB.path());
        EXPECT_EQ(readScriptSource(sourceA, "scripts/shared.lua"), "return 1\n");
        EXPECT_EQ(readScriptSource(sourceB, "scripts/shared.lua"), "return 2\n");

        // 读取后句柄应立即释放，可立刻覆写并读到新内容。
        rootA.writeBytes("scripts/shared.lua", "return 99\n");
        EXPECT_EQ(readScriptSource(sourceA, "scripts/shared.lua"), "return 99\n");
        EXPECT_EQ(readScriptSource(sourceB, "scripts/shared.lua"), "return 2\n");
    }
}  // namespace Incubator::Resource
