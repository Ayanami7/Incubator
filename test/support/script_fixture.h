#pragma once

#include <filesystem>
#include <fstream>
#include <string_view>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"

namespace Incubator::Test
{
    /// @brief 向测试项目的 assets 目录下写入 UTF-8 Lua 脚本文件（自动创建父目录，覆写已有文件）。
    inline std::filesystem::path writeTestScript(const std::filesystem::path& assetRoot, std::string_view relativeUtf8,
                                                 std::string_view content)
    {
        const auto filePath = assetRoot / Utils::Utf8::toFsPath(relativeUtf8);
        std::filesystem::create_directories(filePath.parent_path());
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
            throw Error::Exception(Error::Code::IO, "Failed to open test script for write: " + std::string(relativeUtf8));
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out.good())
            throw Error::Exception(Error::Code::IO, "Failed to write test script: " + std::string(relativeUtf8));
        return filePath;
    }
}  // namespace Incubator::Test
