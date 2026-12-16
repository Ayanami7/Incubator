#include "startup_config.h"

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <optional>
#include <span>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace Incubator::App
{
    namespace
    {
        [[noreturn]] void invalid(std::string_view field, std::string_view reason)
        {
            throw Error::Exception(Error::Code::CONFIG, fmt::format("{}: {}", field, reason));
        }

        std::string text(const rapidjson::Value& value, std::string_view field)
        {
            if (!value.IsString())
                invalid(field, "expected string");
            std::string result(value.GetString(), value.GetStringLength());
            if (result.empty() || result.find('\0') != std::string::npos)
                invalid(field, "expected non-empty string without NUL");
            return result;
        }

        int dimension(const rapidjson::Value& value, std::string_view field)
        {
            if (!value.IsInt() || value.GetInt() <= 0)
                invalid(field, "expected positive 32-bit integer");
            return value.GetInt();
        }
    }  // namespace

    StartupConfig::StartupConfig()
    {
        options.window.title = "Incubator Engine";
    }

    StartupConfig decodeStartupConfig(std::string_view json)
    {
        if (json.find('\0') != std::string_view::npos)
            invalid("JSON", "unexpected NUL byte");
        rapidjson::Document document;
        document.Parse<rapidjson::kParseValidateEncodingFlag>(json.data(), json.size());
        if (document.HasParseError())
            invalid("JSON", fmt::format("{} at byte {}", rapidjson::GetParseError_En(document.GetParseError()),
                                        document.GetErrorOffset()));
        if (!document.IsObject())
            invalid("JSON", "expected object");
        StartupConfig config;
        if (const auto window = document.FindMember("window"); window != document.MemberEnd())
        {
            if (!window->value.IsObject())
                invalid("window", "expected object");
            const auto& object = window->value;
            if (const auto title = object.FindMember("title"); title != object.MemberEnd())
                config.options.window.title = text(title->value, "window.title");
            if (const auto width = object.FindMember("width"); width != object.MemberEnd())
                config.options.window.width = dimension(width->value, "window.width");
            if (const auto height = object.FindMember("height"); height != object.MemberEnd())
                config.options.window.height = dimension(height->value, "window.height");
        }
        if (const auto scene = document.FindMember("startupScene"); scene != document.MemberEnd())
            config.startupScene = text(scene->value, "startupScene");
        return config;
    }

    StartupConfig readStartupConfig(FileIO::FileIO& fileIO, std::string_view path)
    {
        if (path.empty() || path.find('\0') != std::string_view::npos || !Utils::Utf8::isValid(path))
            throw Error::Exception(Error::Code::IO, "Invalid UTF-8 startup config path");
        try
        {
            auto file = fileIO.open(Utils::Utf8::toFsPath(path), FileIO::OpenMode::Read);
            if (!file)
            {
                Log::Registry::get("app").debug("Startup config '{}' not found; using defaults", path);
                return {};
            }
            const auto size = file->size();
            if (size > std::string{}.max_size())
                throw Error::Exception(Error::Code::IO, "Startup config is too large");
            std::string json(static_cast<size_t>(size), '\0');
            size_t position = 0;
            while (position < json.size())
            {
                const auto count = file->read(std::span(reinterpret_cast<uint8_t*>(json.data() + position),
                                                       json.size() - position));
                if (!count)
                    throw Error::Exception(Error::Code::IO, "Incomplete startup config read");
                position += count;
            }
            auto config = decodeStartupConfig(json);
            Log::Registry::get("app").info("Loaded startup config: {}", path);
            return config;
        }
        catch (const Error::Exception& error)
        {
            throw Error::Exception(error.code(), fmt::format("Startup config '{}': {}", path, error.message()));
        }
    }

    namespace
    {
        namespace fs = std::filesystem;

        std::string toLowerAscii(std::string_view text)
        {
            std::string result(text);
            std::transform(result.begin(), result.end(), result.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return result;
        }

        fs::path normalizeCleanPath(fs::path path)
        {
            path = path.lexically_normal();
            while (path.has_relative_path() && (path.filename().empty() || path.filename() == "."))
                path = path.parent_path();
            return path;
        }

        std::string toNormalizedUtf8(const fs::path& path)
        {
            std::string result = Utils::Utf8::toUtf8String(normalizeCleanPath(path));
            std::replace(result.begin(), result.end(), '\\', '/');
            return result;
        }

        bool isJsonPath(const fs::path& path)
        {
            return toLowerAscii(Utils::Utf8::toUtf8String(path.extension())) == ".json";
        }

        bool isScenesDirName(const fs::path& dirName)
        {
            return toLowerAscii(Utils::Utf8::toUtf8String(dirName)) == "scenes";
        }

        bool isAssetsDirName(const fs::path& dirName)
        {
            return toLowerAscii(Utils::Utf8::toUtf8String(dirName)) == "assets";
        }
    }  // namespace

    std::vector<std::string> collectCommandLineArgs(int argc, const char* const* argv)
    {
        std::vector<std::string> result;
#ifdef _WIN32
        (void)argc;
        (void)argv;
        int wideArgc = 0;
        if (LPWSTR* wideArgv = CommandLineToArgvW(GetCommandLineW(), &wideArgc))
        {
            struct LocalFreeGuard
            {
                LPWSTR* ptr;
                ~LocalFreeGuard()
                {
                    LocalFree(ptr);
                }
            } guard{wideArgv};
            for (int i = 1; i < wideArgc; ++i)
                result.push_back(Utils::Utf8::toUtf8String(std::filesystem::path(wideArgv[i])));
            return result;
        }
#endif
        for (int i = 1; i < argc; ++i)
            result.emplace_back(argv[i] ? argv[i] : "");
        return result;
    }

    std::filesystem::path deriveProjectRootFromSceneFile(const std::filesystem::path& scenePath)
    {
        if (scenePath.empty())
            throw Error::Exception(Error::Code::CONFIG, "Scene path cannot be empty");
        const fs::path normalized = normalizeCleanPath(scenePath);
        if (!normalized.is_absolute())
            throw Error::Exception(Error::Code::CONFIG, "Scene path must be resolved before finding project root");
        if (!isJsonPath(normalized))
            throw Error::Exception(Error::Code::CONFIG,
                                   fmt::format("Scene '{}' must use the .json extension", toNormalizedUtf8(normalized)));

        fs::path cursor = normalized.parent_path();
        while (!cursor.empty())
        {
            if (isScenesDirName(cursor.filename()))
            {
                const fs::path candidateRoot = normalizeCleanPath(cursor.parent_path());
                if (candidateRoot.empty() || candidateRoot == cursor)
                    break;
                // 拒绝把旧版 .../assets/scenes/foo.json 扁平结构误判成以 assets 为项目根。
                std::error_code assetsEc;
                if (isAssetsDirName(candidateRoot.filename()) && !fs::is_directory(candidateRoot / "assets", assetsEc))
                {
                    throw Error::Exception(
                        Error::Code::CONFIG,
                        fmt::format("Scene '{}' must live under <project>/scenes/ rather than assets/scenes/",
                                    toNormalizedUtf8(normalized)));
                }
                return candidateRoot;
            }
            const fs::path parent = cursor.parent_path();
            if (parent == cursor)
                break;
            cursor = parent;
        }
        throw Error::Exception(Error::Code::CONFIG,
                               fmt::format("Scene '{}' must be located inside a project 'scenes/' directory",
                                           toNormalizedUtf8(normalized)));
    }

    EditorLaunchTarget parseEditorLaunchArgs(std::span<const std::string_view> args,
                                             const std::filesystem::path& launchWorkingDirectory)
    {
        std::optional<std::string_view> projectArg;
        std::optional<std::string_view> sceneArg;

        const auto requireValue = [](std::string_view flag, std::string_view value) {
            if (value.empty() || value.find('\0') != std::string_view::npos || !Utils::Utf8::isValid(value))
                throw Error::Exception(Error::Code::CONFIG, fmt::format("Invalid value for '{}'", flag));
        };

        for (size_t i = 0; i < args.size(); ++i)
        {
            const std::string_view arg = args[i];
            if (arg == "--project")
            {
                if (projectArg)
                    throw Error::Exception(Error::Code::CONFIG, "Duplicate '--project' argument");
                if (i + 1 >= args.size())
                    throw Error::Exception(Error::Code::CONFIG, "Missing directory path after '--project'");
                requireValue("--project", args[i + 1]);
                projectArg = args[++i];
            }
            else if (arg.starts_with("--project="))
            {
                if (projectArg)
                    throw Error::Exception(Error::Code::CONFIG, "Duplicate '--project' argument");
                const auto value = arg.substr(std::string_view("--project=").size());
                requireValue("--project", value);
                projectArg = value;
            }
            else if (arg == "--scene")
            {
                if (sceneArg)
                    throw Error::Exception(Error::Code::CONFIG, "Duplicate '--scene' argument");
                if (i + 1 >= args.size())
                    throw Error::Exception(Error::Code::CONFIG, "Missing scene file path after '--scene'");
                requireValue("--scene", args[i + 1]);
                sceneArg = args[++i];
            }
            else if (arg.starts_with("--scene="))
            {
                if (sceneArg)
                    throw Error::Exception(Error::Code::CONFIG, "Duplicate '--scene' argument");
                const auto value = arg.substr(std::string_view("--scene=").size());
                requireValue("--scene", value);
                sceneArg = value;
            }
            else
            {
                throw Error::Exception(Error::Code::CONFIG, fmt::format("Unsupported command-line argument '{}'", arg));
            }
        }

        if (projectArg && sceneArg)
            throw Error::Exception(Error::Code::CONFIG, "Specify at most one of '--project' or '--scene'");

        EditorLaunchTarget target;
        if (!projectArg && !sceneArg)
            return target;

        std::error_code ec;
        const fs::path baseDir = fs::absolute(launchWorkingDirectory, ec);
        if (ec)
            throw Error::Exception(Error::Code::CONFIG, "Cannot resolve launch working directory");

        if (projectArg)
        {
            const fs::path rawProject = baseDir / Utils::Utf8::toFsPath(*projectArg);
            const fs::path projectRoot = normalizeCleanPath(fs::absolute(rawProject, ec));
            if (ec || !fs::exists(projectRoot, ec) || !fs::is_directory(projectRoot, ec))
            {
                throw Error::Exception(
                    Error::Code::CONFIG,
                    fmt::format("Project directory '{}' does not exist", toNormalizedUtf8(projectRoot)));
            }
            const fs::path scenesDir = projectRoot / "scenes";
            const fs::path assetsDir = projectRoot / "assets";
            if (!fs::is_directory(scenesDir, ec) && !fs::is_directory(assetsDir, ec))
            {
                throw Error::Exception(
                    Error::Code::CONFIG,
                    fmt::format("Directory '{}' is not a valid project (missing 'scenes/' or 'assets/')",
                                toNormalizedUtf8(projectRoot)));
            }

            target.mode = EditorLaunchMode::Project;
            target.projectRoot = toNormalizedUtf8(projectRoot);
            if (fs::is_directory(scenesDir, ec))
            {
                for (fs::recursive_directory_iterator it(
                         scenesDir, fs::directory_options::skip_permission_denied, ec);
                     !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                {
                    std::error_code entryEc;
                    if (!it->is_regular_file(entryEc) || entryEc)
                        continue;
                    if (!isJsonPath(it->path()))
                        continue;
                    target.projectScenes.push_back(toNormalizedUtf8(it->path()));
                }
                std::sort(target.projectScenes.begin(), target.projectScenes.end());
                target.projectScenes.erase(std::unique(target.projectScenes.begin(), target.projectScenes.end()),
                                           target.projectScenes.end());
            }
            if (target.projectScenes.size() == 1u)
                target.scenePath = target.projectScenes.front();
            return target;
        }

        const fs::path rawScene = baseDir / Utils::Utf8::toFsPath(*sceneArg);
        const fs::path sceneFile = normalizeCleanPath(fs::absolute(rawScene, ec));
        if (ec || !fs::exists(sceneFile, ec) || !fs::is_regular_file(sceneFile, ec))
        {
            throw Error::Exception(
                Error::Code::CONFIG, fmt::format("Scene file '{}' does not exist", toNormalizedUtf8(sceneFile)));
        }
        const fs::path projectRoot = deriveProjectRootFromSceneFile(sceneFile);
        target.mode = EditorLaunchMode::Scene;
        target.projectRoot = toNormalizedUtf8(projectRoot);
        target.scenePath = toNormalizedUtf8(sceneFile);
        target.projectScenes.push_back(target.scenePath);
        return target;
    }
}  // namespace Incubator::App
