#include "app/editor/editor_user_data.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <span>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/scene/scene_file.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace Incubator::Editor
{
    namespace
    {
        namespace fs = std::filesystem;

        fs::path normalizeCleanPath(fs::path path)
        {
            path = path.lexically_normal();
            while (path.has_relative_path() && (path.filename().empty() || path.filename() == "."))
                path = path.parent_path();
            return path;
        }

        std::string toNormalizedUtf8(const fs::path& path)
        {
            std::string text = Utils::Utf8::toUtf8String(normalizeCleanPath(path));
            std::replace(text.begin(), text.end(), '\\', '/');
            return text;
        }

        bool componentEquals(const fs::path& lhs, const fs::path& rhs)
        {
#ifdef _WIN32
            const auto& left = lhs.native();
            const auto& right = rhs.native();
            return CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()), right.c_str(),
                                        static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
#else
            return lhs == rhs;
#endif
        }

        std::vector<fs::path> splitParts(const fs::path& path)
        {
            std::vector<fs::path> parts;
            for (const auto& part : normalizeCleanPath(path))
            {
                if (!part.empty() && part != ".")
                    parts.push_back(part);
            }
            return parts;
        }

        bool isSubPath(const fs::path& base, const fs::path& target)
        {
            const auto baseParts = splitParts(base);
            const auto targetParts = splitParts(target);
            if (targetParts.size() <= baseParts.size())
                return false;
            for (size_t i = 0; i < baseParts.size(); ++i)
            {
                if (!componentEquals(baseParts[i], targetParts[i]))
                    return false;
            }
            return true;
        }

        bool containsConsecutiveComponents(const fs::path& path, std::string_view first, std::string_view second)
        {
            const auto parts = splitParts(path);
            const fs::path firstPath = Utils::Utf8::toFsPath(first);
            const fs::path secondPath = Utils::Utf8::toFsPath(second);
            for (size_t i = 0; i + 1 < parts.size(); ++i)
            {
                if (componentEquals(parts[i], firstPath) && componentEquals(parts[i + 1], secondPath))
                    return true;
            }
            return false;
        }

        bool containsSingleComponent(const fs::path& path, std::string_view name)
        {
            const fs::path target = Utils::Utf8::toFsPath(name);
            for (const auto& part : splitParts(path))
            {
                if (componentEquals(part, target))
                    return true;
            }
            return false;
        }

        bool probeDirectoryWritable(const fs::path& directory)
        {
            std::error_code ec;
            const fs::path probe = directory / ".incubator_write_probe.tmp";
#ifdef _WIN32
            FILE* handle = _wfopen(probe.c_str(), L"wb");
#else
            FILE* handle = std::fopen(probe.c_str(), "wb");
#endif
            if (!handle)
                return false;
            std::fclose(handle);
            fs::remove(probe, ec);
            return true;
        }

        bool probeFileWritable(const fs::path& filePath, bool& existsOut)
        {
            std::error_code ec;
            existsOut = fs::exists(filePath, ec);
            if (ec)
                return false;
            if (existsOut)
            {
                if (!fs::is_regular_file(filePath, ec))
                    return false;
#ifdef _WIN32
                FILE* handle = _wfopen(filePath.c_str(), L"ab");
#else
                FILE* handle = std::fopen(filePath.c_str(), "ab");
#endif
                if (!handle)
                    return false;
                std::fclose(handle);
                return true;
            }
            return probeDirectoryWritable(filePath.parent_path());
        }

        void appendWarning(std::string& target, std::string_view message)
        {
            if (!target.empty())
                target += "; ";
            target += message;
        }
    }  // namespace

    std::filesystem::path defaultUserConfigDirectory()
    {
#ifdef _WIN32
        PWSTR knownPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &knownPath)) && knownPath)
        {
            fs::path result = fs::path(knownPath) / "Incubator";
            CoTaskMemFree(knownPath);
            return normalizeCleanPath(result);
        }
        if (knownPath)
            CoTaskMemFree(knownPath);
        if (const wchar_t* env = _wgetenv(L"LOCALAPPDATA"))
        {
            if (*env != L'\0')
                return normalizeCleanPath(fs::path(env) / "Incubator");
        }
        return {};
#else
        if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg != '\0')
            return normalizeCleanPath(Utils::Utf8::toFsPath(xdg) / "Incubator");
        if (const char* home = std::getenv("HOME"); home && *home != '\0')
            return normalizeCleanPath(Utils::Utf8::toFsPath(home) / ".config" / "Incubator");
        return {};
#endif
    }

    UserConfigLayout prepareUserConfigLayout(const std::filesystem::path& directory)
    {
        UserConfigLayout layout;
        if (directory.empty())
        {
            layout.warning = "User configuration directory is unavailable; layout and recent scenes will not be saved";
            return layout;
        }

        std::error_code ec;
        const fs::path absDir = normalizeCleanPath(fs::absolute(directory, ec));
        if (ec)
        {
            layout.warning = fmt::format("Invalid user configuration directory '{}': {}",
                                         toNormalizedUtf8(directory), ec.message());
            return layout;
        }
        layout.directory = absDir;

        if (fs::exists(absDir, ec))
        {
            if (!fs::is_directory(absDir, ec))
            {
                layout.warning = fmt::format("User configuration path '{}' is not a directory; settings will not persist",
                                             toNormalizedUtf8(absDir));
                return layout;
            }
        }
        else if (!fs::create_directories(absDir, ec))
        {
            layout.warning = fmt::format("Cannot create user configuration directory '{}': {}",
                                         toNormalizedUtf8(absDir), ec.message());
            return layout;
        }

        const fs::path layoutIni = absDir / "layout.ini";
        bool layoutExists = false;
        if (probeFileWritable(layoutIni, layoutExists))
        {
            layout.layoutIniPath = toNormalizedUtf8(layoutIni);
            layout.layoutWritable = true;
        }
        else
        {
            if (layoutExists && fs::is_regular_file(layoutIni, ec))
                layout.layoutIniPath = toNormalizedUtf8(layoutIni);
            appendWarning(layout.warning,
                          fmt::format("Layout config '{}' is not writable; layout changes will not persist",
                                      toNormalizedUtf8(layoutIni)));
        }

        const fs::path recentFile = absDir / "recent.txt";
        bool recentExists = false;
        if (probeFileWritable(recentFile, recentExists))
        {
            layout.recentFilePath = toNormalizedUtf8(recentFile);
            layout.recentWritable = true;
        }
        else
        {
            if (recentExists && fs::is_regular_file(recentFile, ec))
                layout.recentFilePath = toNormalizedUtf8(recentFile);
            appendWarning(layout.warning,
                          fmt::format("Recent scenes config '{}' is not writable; recent list will not persist",
                                      toNormalizedUtf8(recentFile)));
        }

        return layout;
    }

    bool isRecentSceneRecordable(const std::filesystem::path& scenePath, const std::filesystem::path& templateRoot)
    {
        if (scenePath.empty())
            return false;
        const fs::path normalized = normalizeCleanPath(scenePath);
        if (!normalized.is_absolute())
            return false;

        try
        {
            (void)App::deriveProjectRootFromSceneFile(normalized);
        }
        catch (const Error::Exception&)
        {
            return false;
        }

        if (!templateRoot.empty())
        {
            std::error_code ec;
            const fs::path absTemplate = normalizeCleanPath(fs::absolute(templateRoot, ec));
            if (!ec && isSubPath(absTemplate, normalized))
                return false;
        }
        if (containsConsecutiveComponents(normalized, "assets", "templates"))
            return false;
        if (containsConsecutiveComponents(normalized, "test", "fixtures") ||
            containsSingleComponent(normalized, "test-fixtures"))
        {
            return false;
        }
        return true;
    }

    std::vector<std::string> readRecentSceneList(FileIO::FileIO& fileIO, const std::filesystem::path& recentPath)
    {
        std::vector<std::string> entries;
        if (recentPath.empty())
            return entries;
        try
        {
            if (!fileIO.exists(recentPath) || fileIO.directoryExists(recentPath))
                return entries;
            auto handle = fileIO.open(recentPath, FileIO::OpenMode::Read, FileIO::ShareMode::Read);
            if (!handle)
                return entries;
            const uint64_t fileSize = handle->size();
            if (fileSize == 0 || fileSize > 65536u)
                return entries;
            std::string content(static_cast<size_t>(fileSize), '\0');
            const size_t bytesRead = handle->read(
                std::span<uint8_t>(reinterpret_cast<uint8_t*>(content.data()), content.size()));
            content.resize(bytesRead);

            size_t start = 0;
            while (start <= content.size())
            {
                const size_t end = content.find('\n', start);
                std::string_view line = end == std::string::npos
                                            ? std::string_view(content).substr(start)
                                            : std::string_view(content).substr(start, end - start);
                while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front())))
                    line.remove_prefix(1);
                while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
                    line.remove_suffix(1);
                if (!line.empty() && Utils::Utf8::isValid(line))
                {
                    std::string normalized(line);
                    std::replace(normalized.begin(), normalized.end(), '\\', '/');
                    if (std::find(entries.begin(), entries.end(), normalized) == entries.end())
                        entries.push_back(std::move(normalized));
                }
                if (end == std::string::npos)
                    break;
                start = end + 1;
            }
        }
        catch (...)
        {
            entries.clear();
        }
        return entries;
    }

    bool writeRecentSceneList(FileIO::FileIO& fileIO, const std::filesystem::path& recentPath,
                              const std::vector<std::string>& entries, std::string* errorMessage)
    {
        if (recentPath.empty())
        {
            if (errorMessage)
                *errorMessage = "Recent scenes file path is empty";
            return false;
        }
        try
        {
            std::string content;
            for (const auto& entry : entries)
            {
                content += entry;
                content.push_back('\n');
            }
            const auto mode = static_cast<FileIO::OpenMode>(static_cast<uint8_t>(FileIO::OpenMode::Write) |
                                                            static_cast<uint8_t>(FileIO::OpenMode::Create) |
                                                            static_cast<uint8_t>(FileIO::OpenMode::Truncate));
            auto handle = fileIO.open(recentPath, mode, FileIO::ShareMode::Exclusive);
            if (!handle)
            {
                if (errorMessage)
                    *errorMessage = fmt::format("Cannot write recent scenes file '{}'", toNormalizedUtf8(recentPath));
                return false;
            }
            handle->write(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size()));
            handle->flush();
            return true;
        }
        catch (const Error::Exception& error)
        {
            if (errorMessage)
                *errorMessage = error.message();
            return false;
        }
        catch (const std::exception& error)
        {
            if (errorMessage)
                *errorMessage = error.what();
            return false;
        }
    }

    ResolvedStartupTarget resolveStartupTarget(const App::EditorLaunchTarget& explicitLaunch, FileIO::FileIO& fileIO,
                                               const std::filesystem::path& recentPath,
                                               const std::string& defaultStartupScene,
                                               const std::filesystem::path& templateRoot)
    {
        ResolvedStartupTarget result;
        if (explicitLaunch.mode != App::EditorLaunchMode::Default)
        {
            result.projectRoot = explicitLaunch.projectRoot;
            result.scenePath = explicitLaunch.scenePath;
            result.projectScenes = explicitLaunch.projectScenes;
            result.fromExplicitArgs = true;
            result.openScenePrompt = explicitLaunch.scenePath.empty() && explicitLaunch.projectScenes.size() >= 2u;
            return result;
        }

        const auto recentEntries = readRecentSceneList(fileIO, recentPath);
        for (const auto& entry : recentEntries)
        {
            try
            {
                const fs::path candidate = normalizeCleanPath(Utils::Utf8::toFsPath(entry));
                if (!isRecentSceneRecordable(candidate, templateRoot))
                    continue;
                std::error_code ec;
                if (!fs::exists(candidate, ec) || !fs::is_regular_file(candidate, ec))
                    continue;
                const fs::path projectRoot = App::deriveProjectRootFromSceneFile(candidate);
                const std::string candidateUtf8 = toNormalizedUtf8(candidate);
                (void)Scene::readScene(fileIO, candidateUtf8);
                result.projectRoot = toNormalizedUtf8(projectRoot);
                result.scenePath = candidateUtf8;
                result.projectScenes = {candidateUtf8};
                result.fromRecent = true;
                return result;
            }
            catch (const std::exception& error)
            {
                Log::Registry::get("editor").warn("Skipping invalid recent scene '{}': {}", entry, error.what());
            }
        }

        result.scenePath = defaultStartupScene;
        return result;
    }
}  // namespace Incubator::Editor
