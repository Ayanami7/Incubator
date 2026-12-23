#pragma once

#include <string>
#include <string_view>

namespace Incubator::Resource
{
    class AssetSource;
}

namespace Incubator::Editor
{
    /// @brief 新建 Lua 行为脚本固定存放的虚拟子目录。
    inline constexpr std::string_view DEFAULT_SCRIPT_DIRECTORY = "scripts";

    /// @brief 新建 Lua 行为脚本使用的固定空模板（UTF-8 无 BOM、LF、末尾换行）。
    inline constexpr std::string_view DEFAULT_SCRIPT_TEMPLATE =
        "---@type IncubatorBehaviour\n"
        "local Behaviour = {}\n"
        "\n"
        "---@param entity IncubatorEntity\n"
        "function Behaviour:start(entity)\n"
        "end\n"
        "\n"
        "---@param dt number\n"
        "function Behaviour:update(dt)\n"
        "end\n"
        "\n"
        "return Behaviour\n";

    /// @brief 校验新建脚本文件名并经 Resource::normalizeScriptPath 生成规范化虚拟路径。
    /// @note 允许省略一个不区分大小写的 .lua 后缀；仅用于新建脚本，不影响已有中文路径浏览与挂载。
    /// @throws Error::Exception(Error::Code::CONFIG) 当名称为空、含路径/空白、重复扩展名、字符非法或为保留设备名时。
    std::string normalizeNewScriptPath(std::string_view rawName);

    /// @brief 在当前项目资产源的 assets/scripts/ 下以独占新建语义写入默认 Lua 行为模板。
    /// @return 新建脚本的规范化虚拟路径（如 "scripts/playermove.lua"）。
    /// @throws Error::Exception(Error::Code::CONFIG) 当名称非法时。
    /// @throws Error::Exception(Error::Code::IO) 当目录被占用/为链接、同名文件已存在或写入失败时。
    std::string createProjectScript(const Resource::AssetSource& source, std::string_view rawName);
}  // namespace Incubator::Editor
