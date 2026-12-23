#pragma once

#include <filesystem>
#include <string>

namespace Incubator::FileIO
{
    class FileIO;
}

namespace Incubator::Editor
{
    /// @brief 导出 Lua API 类型声明的结果状态。
    enum class LuaDefinitionsStatus
    {
        Created,
        Updated,
        UpToDate,
        NeedsOverwriteConfirmation,
    };

    /// @brief 导出 Lua API 类型声明的结果详情。
    struct LuaDefinitionsResult
    {
        LuaDefinitionsStatus status = LuaDefinitionsStatus::UpToDate;
        std::filesystem::path targetPath;
        std::string message;
    };

    /// @brief 返回运行目录下部署的 LuaLS 声明源路径（editor_resources/incubator.lua）。
    std::filesystem::path deployedLuaDefinitionsPath();

    /// @brief 返回项目内 LuaLS 声明导出目标路径（<projectRoot>/.incubator/scripting/incubator.lua）。
    std::filesystem::path projectLuaDefinitionsPath(const std::filesystem::path& projectRoot);

    /// @brief 将声明源导出到用户项目 .incubator/scripting/incubator.lua。
    /// @note 首次直接原子写入；内容一致时不写盘；内容不同且 confirmOverwrite=false 时仅返回确认请求。
    /// @throws Error::Exception(Error::Code::CONFIG) 项目根路径无效时。
    /// @throws Error::Exception(Error::Code::IO) 声明源缺失、读取或写入失败时。
    LuaDefinitionsResult exportLuaApiDefinitions(FileIO::FileIO& fileIO,
                                                 const std::filesystem::path& projectRoot,
                                                 const std::filesystem::path& sourcePath,
                                                 bool confirmOverwrite = false);
}  // namespace Incubator::Editor
