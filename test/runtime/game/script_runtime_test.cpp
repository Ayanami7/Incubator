#include "runtime/game/script/script_runtime.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_source.h"
#include "runtime/resource/script_source.h"

namespace Incubator::Game
{
    TEST(ScriptRuntimeTest, ExecutesValidChunkAndKeepsStackBalanced)
    {
        ScriptRuntime runtime;
        EXPECT_EQ(runtime.stackTop(), 0);

        const auto result = runtime.executeChunk(R"lua(
            assert(type(math.sin) == "function")
            assert(type(string.format) == "function")
            assert(type(table.insert) == "function")
            assert(type(utf8.len) == "function")
            assert(tonumber("42") == 42)
            assert(tostring(123) == "123")
            local t = {10, 20, 30}
            local sum = 0
            for _, v in ipairs(t) do sum = sum + v end
            assert(sum == 60)
            local count = 0
            for k, v in pairs({a = 1, b = 2}) do
                assert(type(k) == "string" and type(v) == "number")
                count = count + 1
            end
            assert(count == 2)
            assert(next({x = 1}) == "x")
            assert(select("#", 1, 2, 3) == 3)
        )lua",
                                                 "scripts/valid.lua");

        EXPECT_TRUE(result.ok) << result.error;
        EXPECT_TRUE(result.error.empty());
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptRuntimeTest, ReportsSyntaxErrorWithVirtualPathAndLine)
    {
        ScriptRuntime runtime;
        const auto result = runtime.executeChunk("local a = 1\nlocal b = (2 + \n", "scripts/syntax_bad.lua");

        EXPECT_FALSE(result.ok);
        EXPECT_NE(result.error.find("scripts/syntax_bad.lua"), std::string::npos) << result.error;
        EXPECT_NE(result.error.find(":3:"), std::string::npos) << result.error;
        EXPECT_EQ(runtime.stackTop(), 0);

        // 失败后再次执行合法脚本应正常恢复。
        const auto retry = runtime.executeChunk("assert(1 + 1 == 2)", "scripts/recover.lua");
        EXPECT_TRUE(retry.ok) << retry.error;
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptRuntimeTest, ReportsRuntimeErrorWithVirtualPathAndLine)
    {
        ScriptRuntime runtime;
        const auto result = runtime.executeChunk(
            "local function boom()\n"
            "    error('exploded')\n"
            "end\n"
            "boom()\n",
            "scripts/runtime_bad.lua");

        EXPECT_FALSE(result.ok);
        EXPECT_NE(result.error.find("scripts/runtime_bad.lua"), std::string::npos) << result.error;
        EXPECT_NE(result.error.find("exploded"), std::string::npos) << result.error;
        EXPECT_NE(result.error.find(":2:"), std::string::npos) << result.error;
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptRuntimeTest, RejectsBytecodeChunk)
    {
        ScriptRuntime runtime;
        // Lua 字节码以 ESC 'L' 'u' 'a' 开头。
        const std::string fakeBytecode("\x1bLua\x55\x00\x19\x93\r\n\x1a\n", 12);
        const auto result = runtime.executeChunk(fakeBytecode, "scripts/binary.luac");

        EXPECT_FALSE(result.ok);
        EXPECT_NE(result.error.find("binary"), std::string::npos) << result.error;
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptRuntimeTest, BlocksDisallowedGlobalsAndIsolatesChunks)
    {
        ScriptRuntime runtime;
        const auto checkBlocked = runtime.executeChunk(R"lua(
            assert(_G == nil)
            assert(io == nil)
            assert(os == nil)
            assert(debug == nil)
            assert(package == nil)
            assert(require == nil)
            assert(load == nil)
            assert(loadfile == nil)
            assert(dofile == nil)
            leakedGlobal = 123
            math.customField = 456
        )lua",
                                                       "scripts/sandbox.lua");
        EXPECT_TRUE(checkBlocked.ok) << checkBlocked.error;
        EXPECT_EQ(runtime.stackTop(), 0);

        const auto checkIsolated = runtime.executeChunk(R"lua(
            assert(leakedGlobal == nil)
            assert(math.customField == nil)
        )lua",
                                                        "scripts/isolated.lua");
        EXPECT_TRUE(checkIsolated.ok) << checkIsolated.error;
        EXPECT_EQ(runtime.stackTop(), 0);
    }

    TEST(ScriptRuntimeTest, RepeatedCreationAndDestructionStayClean)
    {
        for (int i = 0; i < 8; ++i)
        {
            ScriptRuntime runtime;
            const auto result = runtime.executeChunk("assert(math.abs(-3) == 3)", "scripts/repeat.lua");
            EXPECT_TRUE(result.ok) << result.error;
            EXPECT_EQ(runtime.stackTop(), 0);
        }
    }

    TEST(ScriptRuntimeTest, ExecutesSourceReadFromAssetSource)
    {
        const auto root = std::filesystem::temp_directory_path() / "incubator_script_runtime_asset_test";
        std::filesystem::remove_all(root);
        const auto scriptFile = root / Utils::Utf8::toFsPath("scripts/check.lua");
        std::filesystem::create_directories(scriptFile.parent_path());
        {
            std::ofstream out(scriptFile, std::ios::binary | std::ios::trunc);
            ASSERT_TRUE(out.is_open());
            out << "\xEF\xBB\xBF"
                << "assert(utf8.len('脚本') == 2)\n";
        }

        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource source(*fileIO, root);
        const std::string text = Resource::readScriptSource(source, "Scripts/Check.LUA");

        ScriptRuntime runtime;
        const auto result = runtime.executeChunk(text, "scripts/check.lua");
        EXPECT_TRUE(result.ok) << result.error;
        EXPECT_EQ(runtime.stackTop(), 0);

        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    TEST(ScriptRuntimeTest, CheckSyntaxCompilesOnlyAndReportsExactStructuredLocation)
    {
        ScriptRuntime runtime;
        const size_t instancesBefore = runtime.instanceCount();

        // 纯编译不执行顶层 error，也不校验返回表协议。
        const auto errorCall = runtime.checkSyntax("error('must not run')\n", "scripts/no_run.lua");
        EXPECT_TRUE(errorCall.ok) << errorCall.error;
        EXPECT_FALSE(errorCall.location.has_value());
        EXPECT_EQ(runtime.stackTop(), 0);
        EXPECT_EQ(runtime.instanceCount(), instancesBefore);

        const auto executed = runtime.executeChunk("error('must not run')\n", "scripts/no_run.lua");
        EXPECT_FALSE(executed.ok);
        ASSERT_TRUE(executed.location.has_value());
        EXPECT_EQ(executed.location->virtualPath, "scripts/no_run.lua");
        EXPECT_EQ(executed.location->line, 1u);
        EXPECT_EQ(runtime.stackTop(), 0);

        const auto returnNumber = runtime.checkSyntax("return 42\n", "scripts/not_table.lua");
        EXPECT_TRUE(returnNumber.ok) << returnNumber.error;
        EXPECT_EQ(runtime.stackTop(), 0);

        // 固定行语法错误。
        const auto badSyntax = runtime.checkSyntax("local B = {}\nfunction B:update( end\n", "scripts/bad.lua");
        EXPECT_FALSE(badSyntax.ok);
        ASSERT_TRUE(badSyntax.location.has_value());
        EXPECT_EQ(badSyntax.location->virtualPath, "scripts/bad.lua");
        EXPECT_EQ(badSyntax.location->line, 2u);
        EXPECT_EQ(runtime.stackTop(), 0);

        // 字节码同样被拒绝。
        const std::string fakeBytecode("\x1bLua\x55\x00\x19\x93\r\n\x1a\n", 12);
        const auto bytecode = runtime.checkSyntax(fakeBytecode, "scripts/bin.lua");
        EXPECT_FALSE(bytecode.ok);
        ASSERT_TRUE(bytecode.location.has_value());
        EXPECT_EQ(bytecode.location->virtualPath, "scripts/bin.lua");
        EXPECT_FALSE(bytecode.location->line.has_value());
        EXPECT_EQ(runtime.stackTop(), 0);

        // 连续成功与失败不泄漏栈或实例。
        for (int i = 0; i < 4; ++i)
        {
            EXPECT_TRUE(runtime.checkSyntax("return { update = function() end }\n", "scripts/ok.lua").ok);
            EXPECT_FALSE(runtime.checkSyntax("local = 1\n", "scripts/err.lua").ok);
        }
        EXPECT_EQ(runtime.stackTop(), 0);
        EXPECT_EQ(runtime.instanceCount(), instancesBefore);
    }
}  // namespace Incubator::Game
