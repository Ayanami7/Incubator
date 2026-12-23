#include "app/editor/assets/editor_script_navigation.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <string>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/game/script/script_runtime.h"
#include "runtime/resource/asset_source.h"
#include "runtime/resource/script_source.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace Incubator::Editor
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string toDisplayPath(const fs::path& path)
        {
            std::string text = Utils::Utf8::toUtf8String(path.lexically_normal());
            std::replace(text.begin(), text.end(), '\\', '/');
            return text;
        }

        fs::path toAbsoluteNormalized(const fs::path& path)
        {
            std::error_code ec;
            const fs::path abs = fs::absolute(path, ec);
            return (ec ? path : abs).lexically_normal();
        }

#ifdef _WIN32
        std::optional<fs::path> readEnvPath(const wchar_t* name)
        {
            const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
            if (needed == 0)
                return std::nullopt;
            std::wstring value(needed, L'\0');
            const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
            if (written == 0 || written >= needed)
                return std::nullopt;
            value.resize(written);
            if (value.empty())
                return std::nullopt;
            return fs::path(std::move(value)).lexically_normal();
        }

        std::optional<fs::path> readSystemDirectory()
        {
            wchar_t buffer[MAX_PATH]{};
            const UINT len = GetSystemDirectoryW(buffer, MAX_PATH);
            if (len == 0 || len >= MAX_PATH)
                return std::nullopt;
            return fs::path(std::wstring(buffer, len)).lexically_normal();
        }

        std::optional<fs::path> readWindowsDirectory()
        {
            wchar_t buffer[MAX_PATH]{};
            const UINT len = GetWindowsDirectoryW(buffer, MAX_PATH);
            if (len == 0 || len >= MAX_PATH)
                return std::nullopt;
            return fs::path(std::wstring(buffer, len)).lexically_normal();
        }
#endif
    }  // namespace

    ExternalToolPaths defaultExternalToolPaths()
    {
        ExternalToolPaths paths;
#ifdef _WIN32
        paths.localAppData = readEnvPath(L"LOCALAPPDATA");
        paths.programFiles = readEnvPath(L"ProgramFiles");
        paths.systemDir = readSystemDirectory();
        paths.windowsDir = readWindowsDirectory();
#endif
        return paths;
    }

    bool defaultRegularFileExists(const fs::path& path)
    {
        if (path.empty())
            return false;
        std::error_code ec;
        return fs::exists(path, ec) && !ec && fs::is_regular_file(path, ec) && !ec;
    }

    fs::path resolveExistingProjectScript(const Resource::AssetSource& source,
                                          std::string_view virtualPath,
                                          std::string* outNormalizedPath)
    {
        const std::string normalized = Resource::normalizeScriptPath(virtualPath);
        if (outNormalizedPath)
            *outNormalizedPath = normalized;
        const fs::path resolved = toAbsoluteNormalized(source.resolve(normalized));
        std::error_code ec;
        if (!fs::exists(resolved, ec) || ec)
            throw Error::Exception(Error::Code::IO, fmt::format("Script file not found: {}", normalized));
        if (!fs::is_regular_file(resolved, ec) || ec)
            throw Error::Exception(Error::Code::IO, fmt::format("Script path is not a regular file: {}", normalized));
        return resolved;
    }

    std::optional<fs::path> findVsCodeExecutable(const ExternalToolPaths& env, const FileExistsFn& existsFn)
    {
        const auto check = existsFn ? existsFn : FileExistsFn(defaultRegularFileExists);
        if (env.localAppData && !env.localAppData->empty())
        {
            const fs::path candidate =
                (*env.localAppData / "Programs" / "Microsoft VS Code" / "Code.exe").lexically_normal();
            if (check(candidate))
                return candidate;
        }
        if (env.programFiles && !env.programFiles->empty())
        {
            const fs::path candidate = (*env.programFiles / "Microsoft VS Code" / "Code.exe").lexically_normal();
            if (check(candidate))
                return candidate;
        }
        return std::nullopt;
    }

    std::wstring quoteWindowsArgument(std::wstring_view arg)
    {
        if (arg.empty())
            return L"\"\"";
        const bool needsQuotes = arg.find_first_of(L" \t\n\v\"") != std::wstring_view::npos;
        if (!needsQuotes)
            return std::wstring(arg);

        std::wstring out;
        out.push_back(L'"');
        for (size_t i = 0; i < arg.size(); ++i)
        {
            size_t backslashes = 0;
            while (i < arg.size() && arg[i] == L'\\')
            {
                ++backslashes;
                ++i;
            }
            if (i == arg.size())
            {
                out.append(backslashes * 2, L'\\');
                break;
            }
            if (arg[i] == L'"')
            {
                out.append(backslashes * 2 + 1, L'\\');
                out.push_back(L'"');
            }
            else
            {
                out.append(backslashes, L'\\');
                out.push_back(arg[i]);
            }
        }
        out.push_back(L'"');
        return out;
    }

    std::wstring formatWindowsCommandLine(const fs::path& executable, const std::vector<std::wstring>& arguments)
    {
        std::wstring cmd = quoteWindowsArgument(executable.wstring());
        for (const auto& arg : arguments)
        {
            cmd.push_back(L' ');
            cmd.append(quoteWindowsArgument(arg));
        }
        return cmd;
    }

    ExternalLaunchRequest buildOpenScriptRequest(const fs::path& absoluteScriptPath,
                                                 std::optional<uint32_t> line,
                                                 const ExternalToolPaths& env,
                                                 const FileExistsFn& existsFn)
    {
        const auto check = existsFn ? existsFn : FileExistsFn(defaultRegularFileExists);
        const fs::path scriptAbs = toAbsoluteNormalized(absoluteScriptPath);
        if (!check(scriptAbs))
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Script file not found: {}", toDisplayPath(scriptAbs)));

        ExternalLaunchRequest request;
        request.displayPath = toDisplayPath(scriptAbs);

        if (const auto vscode = findVsCodeExecutable(env, check))
        {
            request.executable = *vscode;
            if (line && *line > 0)
            {
                request.arguments.emplace_back(L"--goto");
                request.arguments.push_back(scriptAbs.wstring() + L":" + std::to_wstring(*line) + L":1");
            }
            else
            {
                request.arguments.push_back(scriptAbs.wstring());
            }
            request.commandLine = formatWindowsCommandLine(request.executable, request.arguments);
            request.lineJumpSupported = true;
            return request;
        }

        if (env.systemDir && !env.systemDir->empty())
        {
            const fs::path notepad = (*env.systemDir / "notepad.exe").lexically_normal();
            if (check(notepad))
            {
                request.executable = notepad;
                request.arguments.push_back(scriptAbs.wstring());
                request.commandLine = formatWindowsCommandLine(request.executable, request.arguments);
                request.lineJumpSupported = false;
                if (line && *line > 0)
                {
                    request.notice = fmt::format(
                        "VS Code not found; opened '{}' with Notepad (line jump to line {} is not supported).",
                        request.displayPath, *line);
                }
                else
                {
                    request.notice = fmt::format("VS Code not found; opened '{}' with Notepad.", request.displayPath);
                }
                return request;
            }
        }

        throw Error::Exception(
            Error::Code::IO,
            fmt::format("Neither VS Code nor Notepad could be found to open '{}'.", request.displayPath));
    }

    ExternalLaunchRequest buildRevealScriptRequest(const fs::path& absoluteScriptPath,
                                                   const ExternalToolPaths& env,
                                                   const FileExistsFn& existsFn)
    {
        const auto check = existsFn ? existsFn : FileExistsFn(defaultRegularFileExists);
        const fs::path scriptAbs = toAbsoluteNormalized(absoluteScriptPath);
        if (!check(scriptAbs))
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Script file not found: {}", toDisplayPath(scriptAbs)));

        if (!env.windowsDir || env.windowsDir->empty())
            throw Error::Exception(Error::Code::IO, "Windows directory is unavailable to launch Explorer.");
        const fs::path explorer = (*env.windowsDir / "explorer.exe").lexically_normal();
        if (!check(explorer))
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Explorer executable not found: {}", toDisplayPath(explorer)));

        ExternalLaunchRequest request;
        request.executable = explorer;
        request.displayPath = toDisplayPath(scriptAbs);
        // Explorer 要求 /select,"<绝对路径>" 的原生语法，避免将 /select, 与引号合并转义导致定位失效。
        const std::wstring selectArg = L"/select,\"" + scriptAbs.wstring() + L"\"";
        request.arguments.push_back(selectArg);
        request.commandLine = quoteWindowsArgument(request.executable.wstring()) + L" " + selectArg;
        request.lineJumpSupported = false;
        return request;
    }

    ExternalLaunchRequest buildOpenProjectRequest(const fs::path& projectRoot,
                                                  const ExternalToolPaths& env,
                                                  const FileExistsFn& existsFn)
    {
        const auto check = existsFn ? existsFn : FileExistsFn(defaultRegularFileExists);
        const fs::path rootAbs = toAbsoluteNormalized(projectRoot);
        if (projectRoot.empty() || !rootAbs.is_absolute())
            throw Error::Exception(Error::Code::IO, "Active project root path is invalid.");

        const auto vscode = findVsCodeExecutable(env, check);
        if (!vscode)
        {
            throw Error::Exception(
                Error::Code::IO,
                fmt::format("VS Code not found. Project root: {}", toDisplayPath(rootAbs)));
        }

        ExternalLaunchRequest request;
        request.executable = *vscode;
        request.arguments.push_back(rootAbs.wstring());
        request.commandLine = formatWindowsCommandLine(request.executable, request.arguments);
        request.displayPath = toDisplayPath(rootAbs);
        request.lineJumpSupported = false;
        return request;
    }

    bool launchExternalProcess(const ExternalLaunchRequest& request, std::string& errorOut)
    {
        errorOut.clear();
#ifdef _WIN32
        if (request.executable.empty())
        {
            errorOut = "External executable path is empty.";
            return false;
        }
        std::wstring cmdLine = request.commandLine;
        if (cmdLine.empty())
            cmdLine = formatWindowsCommandLine(request.executable, request.arguments);

        STARTUPINFOW startupInfo{};
        startupInfo.cb = sizeof(startupInfo);
        PROCESS_INFORMATION processInfo{};
        const std::wstring appName = request.executable.wstring();
        const BOOL ok = CreateProcessW(appName.c_str(), cmdLine.data(), nullptr, nullptr, FALSE,
                                       CREATE_NO_WINDOW, nullptr, nullptr, &startupInfo, &processInfo);
        if (!ok)
        {
            const DWORD err = GetLastError();
            errorOut = fmt::format("Failed to launch '{}' for '{}' (Windows error {})",
                                   toDisplayPath(request.executable), request.displayPath, err);
            return false;
        }
        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);
        return true;
#else
        (void)request;
        errorOut = "External tool launching is only implemented on Windows.";
        return false;
#endif
    }

    ScriptSyntaxCheckResult checkProjectScriptSyntax(const Resource::AssetSource& source,
                                                     std::string_view virtualPath)
    {
        ScriptSyntaxCheckResult result;
        std::string normalized;
        std::string sourceText;
        try
        {
            normalized = Resource::normalizeScriptPath(virtualPath);
            result.virtualPath = normalized;
            sourceText = Resource::readScriptSource(source, normalized);
        }
        catch (const Error::Exception& error)
        {
            result.ok = false;
            if (result.virtualPath.empty())
                result.virtualPath = std::string(virtualPath);
            result.error = error.message();
            result.line.reset();
            return result;
        }

        // 按次创建临时运行时，仅调用文本编译 checkSyntax，不进入 executeChunk/loadInstance/任何回调。
        Game::ScriptRuntime runtime;
        const auto check = runtime.checkSyntax(sourceText, normalized);
        result.ok = check.ok;
        result.error = check.error;
        if (check.location)
        {
            if (!check.location->virtualPath.empty())
                result.virtualPath = check.location->virtualPath;
            result.line = check.location->line;
        }
        return result;
    }
}  // namespace Incubator::Editor
