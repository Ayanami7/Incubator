#pragma once

#include <string>
#include <string_view>

namespace Incubator::Resource
{
    class AssetSource;

    /// @brief 校验并规范化项目内 Lua 脚本的相对虚拟路径（正斜杠、词法归一、ASCII 小写）。
    /// @throws Error::Exception(Error::Code::CONFIG) 当路径为空、非法 UTF-8、越根、绝对或非 .lua 后缀时。
    std::string normalizeScriptPath(std::string_view path);

    /// @brief 经由 AssetSource 读取 UTF-8 Lua 源码（兼容可选 UTF-8 BOM），读完即释放文件句柄。
    /// @throws Error::Exception(Error::Code::CONFIG) 当路径格式非法时。
    /// @throws Error::Exception(Error::Code::IO) 当文件缺失、读取失败或编码非法时。
    std::string readScriptSource(const AssetSource& source, std::string_view path);
}  // namespace Incubator::Resource
