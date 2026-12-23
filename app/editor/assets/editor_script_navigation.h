#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Incubator::Resource
{
    class AssetSource;
}

namespace Incubator::Editor
{
    /// @brief 外部工具启动请求（纯数据描述，便于测试捕获而不实际启动外部进程）。
    struct ExternalLaunchRequest
    {
        std::filesystem::path executable;
        std::vector<std::wstring> arguments;
        /// @brief Windows CreateProcessW 使用的完整命令行（显式可执行文件 + 正确引号转义）。
        std::wstring commandLine;
        std::string displayPath;
        bool lineJumpSupported = true;
        std::string notice;
    };

    /// @brief 外部工具查找候选目录（支持在测试中注入虚拟环境）。
    struct ExternalToolPaths
    {
        std::optional<std::filesystem::path> localAppData;
        std::optional<std::filesystem::path> programFiles;
        std::optional<std::filesystem::path> systemDir;
        std::optional<std::filesystem::path> windowsDir;
    };

    /// @brief 手动 Lua 语法检查结果。
    struct ScriptSyntaxCheckResult
    {
        bool ok = false;
        std::string virtualPath;
        std::optional<uint32_t> line;
        std::string error;
    };

    using FileExistsFn = std::function<bool(const std::filesystem::path&)>;
    using LaunchProcessFn = std::function<bool(const ExternalLaunchRequest&, std::string& errorOut)>;

    /// @brief 采集当前系统的 VS Code 与 Windows 工具候选目录。
    ExternalToolPaths defaultExternalToolPaths();

    /// @brief 默认普通文件存在检查。
    bool defaultRegularFileExists(const std::filesystem::path& path);

    /// @brief 校验虚拟路径位于项目资产源内且映射为实际存在的普通 Lua 文件。
    /// @throws Error::Exception(Error::Code::CONFIG) 路径格式非法时。
    /// @throws Error::Exception(Error::Code::IO) 文件缺失或非普通文件时。
    std::filesystem::path resolveExistingProjectScript(const Resource::AssetSource& source,
                                                       std::string_view virtualPath,
                                                       std::string* outNormalizedPath = nullptr);

    /// @brief 按顺序查找 VS Code：先 LOCALAPPDATA，再 ProgramFiles。
    std::optional<std::filesystem::path> findVsCodeExecutable(const ExternalToolPaths& env,
                                                              const FileExistsFn& existsFn = defaultRegularFileExists);

    /// @brief 按 Windows CreateProcessW 规则转义单个命令行参数。
    std::wstring quoteWindowsArgument(std::wstring_view arg);

    /// @brief 将显式可执行文件与参数序列组装为 Windows 宽字符命令行。
    std::wstring formatWindowsCommandLine(const std::filesystem::path& executable,
                                          const std::vector<std::wstring>& arguments);

    /// @brief 构造打开单个脚本的请求；无 VS Code 时回退系统 notepad.exe 并提示不支持跳行。
    /// @throws Error::Exception(Error::Code::IO) 未找到任何可用编辑器时。
    ExternalLaunchRequest buildOpenScriptRequest(const std::filesystem::path& absoluteScriptPath,
                                                 std::optional<uint32_t> line,
                                                 const ExternalToolPaths& env,
                                                 const FileExistsFn& existsFn = defaultRegularFileExists);

    /// @brief 构造在资源管理器中选中文件的请求（explorer.exe /select,"<path>"）。
    /// @throws Error::Exception(Error::Code::IO) 未找到 explorer.exe 时。
    ExternalLaunchRequest buildRevealScriptRequest(const std::filesystem::path& absoluteScriptPath,
                                                   const ExternalToolPaths& env,
                                                   const FileExistsFn& existsFn = defaultRegularFileExists);

    /// @brief 构造在 VS Code 打开活动项目根目录的请求；无 VS Code 时抛 IO（绝不回退记事本）。
    /// @throws Error::Exception(Error::Code::IO) 找不到 VS Code 或项目根路径无效时。
    ExternalLaunchRequest buildOpenProjectRequest(const std::filesystem::path& projectRoot,
                                                  const ExternalToolPaths& env,
                                                  const FileExistsFn& existsFn = defaultRegularFileExists);

    /// @brief 使用宽字符 CreateProcessW 直接启动目标程序（禁止 cmd/shell 或文件关联执行）。
    bool launchExternalProcess(const ExternalLaunchRequest& request, std::string& errorOut);

    /// @brief 读取并仅做 Lua 文本语法编译检查，不执行任何 Lua 代码或回调。
    ScriptSyntaxCheckResult checkProjectScriptSyntax(const Resource::AssetSource& source,
                                                     std::string_view virtualPath);
}  // namespace Incubator::Editor
