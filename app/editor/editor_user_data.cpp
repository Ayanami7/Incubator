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

        bool isSamePath(const fs::path& lhs, const fs::path& rhs)
        {
            const auto leftParts = splitParts(lhs);
            const auto rightParts = splitParts(rhs);
            if (leftParts.size() != rightParts.size())
                return false;
            for (size_t i = 0; i < leftParts.size(); ++i)
            {
                if (!componentEquals(leftParts[i], rightParts[i]))
                    return false;
            }
            return true;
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

    std::filesystem::path defaultProjectsDirectory(const std::filesystem::path& configuredProjectsRoot)
    {
        if (!configuredProjectsRoot.empty())
        {
            const fs::path normalized = normalizeCleanPath(configuredProjectsRoot);
            if (normalized.is_absolute())
                return normalized;
        }
#ifdef _WIN32
        PWSTR knownPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &knownPath)) && knownPath)
        {
            fs::path result = fs::path(knownPath) / "Incubator";
            CoTaskMemFree(knownPath);
            return normalizeCleanPath(result);
        }
        if (knownPath)
            CoTaskMemFree(knownPath);
        if (const wchar_t* userProfile = _wgetenv(L"USERPROFILE"))
        {
            if (*userProfile != L'\0')
                return normalizeCleanPath(fs::path(userProfile) / "Documents" / "Incubator");
        }
        return {};
#else
        if (const char* home = std::getenv("HOME"); home && *home != '\0')
            return normalizeCleanPath(Utils::Utf8::toFsPath(home) / "Documents" / "Incubator");
        return {};
#endif
    }

    std::filesystem::path defaultStudioProjectDirectory(const std::filesystem::path& configuredProjectsRoot)
    {
        const fs::path projectsRoot = defaultProjectsDirectory(configuredProjectsRoot);
        if (projectsRoot.empty())
            return {};
        return normalizeCleanPath(projectsRoot / "Studio");
    }

    bool isValidStudioTemplate(const std::filesystem::path& templateRoot)
    {
        if (templateRoot.empty())
            return false;
        std::error_code ec;
        const fs::path absRoot = normalizeCleanPath(fs::absolute(templateRoot, ec));
        if (ec || !fs::is_directory(absRoot, ec))
            return false;
        if (!fs::is_regular_file(absRoot / "scenes" / "studio.json", ec))
            return false;
        if (!fs::is_directory(absRoot / "assets", ec))
            return false;
        return true;
    }

    bool isValidProjectDirectory(const std::filesystem::path& projectRoot, std::string* errorMessage)
    {
        if (projectRoot.empty())
        {
            if (errorMessage)
                *errorMessage = "Project directory cannot be empty";
            return false;
        }
        std::error_code ec;
        const fs::path absRoot = normalizeCleanPath(fs::absolute(projectRoot, ec));
        if (ec || !fs::exists(absRoot, ec) || !fs::is_directory(absRoot, ec))
        {
            if (errorMessage)
                *errorMessage = fmt::format("Project directory '{}' does not exist", toNormalizedUtf8(projectRoot));
            return false;
        }
        const fs::path assetsDir = absRoot / "assets";
        const fs::path scenesDir = absRoot / "scenes";
        if (!fs::is_directory(assetsDir, ec))
        {
            if (errorMessage)
                *errorMessage =
                    fmt::format("Directory '{}' is not a valid project (missing 'assets/' directory)",
                                toNormalizedUtf8(absRoot));
            return false;
        }
        if (!fs::is_directory(scenesDir, ec))
        {
            if (errorMessage)
                *errorMessage =
                    fmt::format("Directory '{}' is not a valid project (missing 'scenes/' directory)",
                                toNormalizedUtf8(absRoot));
            return false;
        }
        return true;
    }

    std::vector<std::string> scanProjectScenes(const std::filesystem::path& projectRoot)
    {
        std::vector<std::string> result;
        if (projectRoot.empty())
            return result;
        std::error_code ec;
        const fs::path absRoot = normalizeCleanPath(fs::absolute(projectRoot, ec));
        if (ec)
            return result;
        const fs::path scenesDir = absRoot / "scenes";
        if (!fs::is_directory(scenesDir, ec))
            return result;

        for (fs::recursive_directory_iterator it(scenesDir, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        {
            std::error_code entryEc;
            if (!it->is_regular_file(entryEc) || entryEc)
                continue;
            std::string ext = Utils::Utf8::toUtf8String(it->path().extension());
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".json")
                result.push_back(toNormalizedUtf8(it->path()));
        }
        std::sort(result.begin(), result.end());
        result.erase(std::unique(result.begin(), result.end()), result.end());
        return result;
    }

    bool createBlankProject(const std::filesystem::path& targetRoot, std::string& errorMessage,
                            FileIO::FileIO* fileIO)
    {
        errorMessage.clear();
        if (targetRoot.empty())
        {
            errorMessage = "Destination project directory cannot be empty";
            return false;
        }

        std::error_code ec;
        const fs::path absTarget = normalizeCleanPath(fs::absolute(targetRoot, ec));
        if (ec)
        {
            errorMessage = fmt::format("Invalid destination path '{}': {}", toNormalizedUtf8(targetRoot), ec.message());
            return false;
        }

        bool createdTargetDir = false;
        if (fs::exists(absTarget, ec))
        {
            if (!fs::is_directory(absTarget, ec))
            {
                errorMessage =
                    fmt::format("Destination '{}' already exists and is not a directory", toNormalizedUtf8(absTarget));
                return false;
            }
            if (!fs::is_empty(absTarget, ec) || ec)
            {
                errorMessage = fmt::format("Destination directory '{}' is not empty; choose a new folder",
                                           toNormalizedUtf8(absTarget));
                return false;
            }
        }
        else if (!fs::create_directories(absTarget, ec))
        {
            errorMessage =
                fmt::format("Cannot create project directory '{}': {}", toNormalizedUtf8(absTarget), ec.message());
            return false;
        }
        else
        {
            createdTargetDir = true;
        }

        const auto cleanupPartial = [&]() {
            std::error_code cleanupEc;
            if (createdTargetDir)
            {
                fs::remove_all(absTarget, cleanupEc);
                return;
            }
            for (fs::directory_iterator it(absTarget, cleanupEc); !cleanupEc && it != fs::directory_iterator();
                 it.increment(cleanupEc))
            {
                std::error_code removeEc;
                fs::remove_all(it->path(), removeEc);
            }
        };

        const fs::path assetsDir = absTarget / "assets";
        const fs::path scenesDir = absTarget / "scenes";
        if (!fs::create_directories(assetsDir, ec) && !fs::is_directory(assetsDir, ec))
        {
            errorMessage =
                fmt::format("Cannot create directory '{}': {}", toNormalizedUtf8(assetsDir), ec.message());
            cleanupPartial();
            return false;
        }
        if (!fs::create_directories(scenesDir, ec) && !fs::is_directory(scenesDir, ec))
        {
            errorMessage =
                fmt::format("Cannot create directory '{}': {}", toNormalizedUtf8(scenesDir), ec.message());
            cleanupPartial();
            return false;
        }

        try
        {
            std::unique_ptr<FileIO::FileIO> ownedIo;
            FileIO::FileIO* ioPtr = fileIO;
            if (!ioPtr)
            {
                ownedIo = FileIO::createPlatformFileIO();
                ioPtr = ownedIo.get();
            }
            const fs::path mainScene = scenesDir / "main.json";
            const Scene::SceneDescription blankScene;
            Scene::writeScene(*ioPtr, toNormalizedUtf8(mainScene), blankScene);
        }
        catch (const std::exception& error)
        {
            errorMessage = fmt::format("Cannot create initial scene file: {}", error.what());
            cleanupPartial();
            return false;
        }
        return true;
    }

    bool copyStudioTemplateToDirectory(const std::filesystem::path& targetRoot,
                                       const std::filesystem::path& templateRoot,
                                       std::string& errorMessage)
    {
        errorMessage.clear();
        if (!isValidStudioTemplate(templateRoot))
        {
            errorMessage = fmt::format("Built-in Studio template '{}' is missing or incomplete",
                                       toNormalizedUtf8(templateRoot));
            return false;
        }
        if (targetRoot.empty())
        {
            errorMessage = "Destination project directory cannot be empty";
            return false;
        }

        std::error_code ec;
        const fs::path absTarget = normalizeCleanPath(fs::absolute(targetRoot, ec));
        if (ec)
        {
            errorMessage = fmt::format("Invalid destination path '{}': {}", toNormalizedUtf8(targetRoot), ec.message());
            return false;
        }
        const fs::path absTemplate = normalizeCleanPath(fs::absolute(templateRoot, ec));
        if (ec)
        {
            errorMessage = fmt::format("Invalid template path '{}': {}", toNormalizedUtf8(templateRoot), ec.message());
            return false;
        }

        if (isSamePath(absTemplate, absTarget) || isSubPath(absTemplate, absTarget))
        {
            errorMessage = fmt::format("Destination '{}' cannot be inside the built-in Studio template",
                                       toNormalizedUtf8(absTarget));
            return false;
        }

        bool createdTargetDir = false;
        if (fs::exists(absTarget, ec))
        {
            if (!fs::is_directory(absTarget, ec))
            {
                errorMessage =
                    fmt::format("Destination '{}' already exists and is not a directory", toNormalizedUtf8(absTarget));
                return false;
            }
            if (!fs::is_empty(absTarget, ec) || ec)
            {
                errorMessage = fmt::format("Destination directory '{}' is not empty; choose a new folder",
                                           toNormalizedUtf8(absTarget));
                return false;
            }
        }
        else if (!fs::create_directories(absTarget, ec))
        {
            errorMessage =
                fmt::format("Cannot create Studio directory '{}': {}", toNormalizedUtf8(absTarget), ec.message());
            return false;
        }
        else
        {
            createdTargetDir = true;
        }

        const auto cleanupPartial = [&]() {
            std::error_code cleanupEc;
            if (createdTargetDir)
            {
                fs::remove_all(absTarget, cleanupEc);
                return;
            }
            for (fs::directory_iterator it(absTarget, cleanupEc); !cleanupEc && it != fs::directory_iterator();
                 it.increment(cleanupEc))
            {
                std::error_code removeEc;
                fs::remove_all(it->path(), removeEc);
            }
        };

        for (fs::recursive_directory_iterator it(absTemplate, ec); !ec && it != fs::recursive_directory_iterator();
             it.increment(ec))
        {
            const fs::path rel = it->path().lexically_relative(absTemplate);
            if (rel.empty())
                continue;
            const fs::path dest = absTarget / rel;
            std::error_code entryEc;
            if (it->is_directory(entryEc))
            {
                if (!fs::create_directories(dest, entryEc) && !fs::is_directory(dest, entryEc))
                {
                    errorMessage =
                        fmt::format("Cannot create directory '{}': {}", toNormalizedUtf8(dest), entryEc.message());
                    cleanupPartial();
                    return false;
                }
            }
            else if (!entryEc && it->is_regular_file(entryEc))
            {
                if (!fs::create_directories(dest.parent_path(), entryEc) &&
                    !fs::is_directory(dest.parent_path(), entryEc))
                {
                    errorMessage = fmt::format("Cannot create directory '{}': {}", toNormalizedUtf8(dest.parent_path()),
                                               entryEc.message());
                    cleanupPartial();
                    return false;
                }
                if (!fs::copy_file(it->path(), dest, fs::copy_options::none, entryEc) || entryEc)
                {
                    errorMessage = fmt::format("Cannot copy template file to '{}': {}", toNormalizedUtf8(dest),
                                               entryEc.message());
                    cleanupPartial();
                    return false;
                }
            }
        }
        if (ec)
        {
            errorMessage = fmt::format("Failed while copying Studio template: {}", ec.message());
            cleanupPartial();
            return false;
        }
        return true;
    }

    StudioProjectResult ensureStudioProject(const std::filesystem::path& studioRoot,
                                            const std::filesystem::path& templateRoot, FileIO::FileIO* fileIO)
    {
        StudioProjectResult result;
        if (studioRoot.empty())
        {
            result.status = StudioProjectStatus::CopyFailed;
            result.message = "Studio project directory is unavailable";
            return result;
        }

        std::error_code ec;
        const fs::path absStudio = normalizeCleanPath(fs::absolute(studioRoot, ec));
        if (ec)
        {
            result.status = StudioProjectStatus::CopyFailed;
            result.message = fmt::format("Invalid Studio directory '{}': {}", toNormalizedUtf8(studioRoot), ec.message());
            return result;
        }

        if (!fs::exists(absStudio, ec))
        {
            if (!isValidStudioTemplate(templateRoot))
            {
                result.status = StudioProjectStatus::TemplateMissing;
                result.message = fmt::format("Built-in Studio template '{}' was not found",
                                             toNormalizedUtf8(templateRoot));
                return result;
            }
            std::string errorMessage;
            if (!copyStudioTemplateToDirectory(absStudio, templateRoot, errorMessage))
            {
                result.status = StudioProjectStatus::CopyFailed;
                result.message = std::move(errorMessage);
                return result;
            }
            result.status = StudioProjectStatus::CreatedFromTemplate;
            result.projectRoot = toNormalizedUtf8(absStudio);
            result.scenePath = toNormalizedUtf8(absStudio / "scenes" / "studio.json");
            result.message = fmt::format("Created Studio project copy at '{}'", result.projectRoot);
            return result;
        }

        if (!fs::is_directory(absStudio, ec))
        {
            result.status = StudioProjectStatus::PartialMissing;
            result.message =
                fmt::format("Studio path '{}' exists and is not a directory", toNormalizedUtf8(absStudio));
            return result;
        }

        const fs::path scenesDir = absStudio / "scenes";
        const fs::path assetsDir = absStudio / "assets";
        const fs::path studioScene = scenesDir / "studio.json";
        const bool hasScenesDir = fs::is_directory(scenesDir, ec);
        const bool hasAssetsDir = fs::is_directory(assetsDir, ec);

        std::vector<std::string> foundScenes;
        if (hasScenesDir)
        {
            for (fs::recursive_directory_iterator it(scenesDir, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            {
                std::error_code entryEc;
                if (!it->is_regular_file(entryEc) || entryEc)
                    continue;
                std::string ext = Utils::Utf8::toUtf8String(it->path().extension());
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (ext == ".json")
                    foundScenes.push_back(toNormalizedUtf8(it->path()));
            }
            std::sort(foundScenes.begin(), foundScenes.end());
        }

        if (!hasScenesDir || !hasAssetsDir || foundScenes.empty() || !fs::is_regular_file(studioScene, ec))
        {
            result.status = StudioProjectStatus::PartialMissing;
            result.projectRoot = toNormalizedUtf8(absStudio);
            result.message = fmt::format(
                "Studio directory '{}' is missing required scenes or assets (including 'scenes/studio.json'); create a fresh copy from the template without overwriting your existing files.",
                result.projectRoot);
            return result;
        }

        const std::string chosenScene = toNormalizedUtf8(studioScene);

        // 若检查默认 studio.json 引用的模型在 assets/ 中缺失或 JSON 无效，标记 PartialMissing。
        try
        {
            std::unique_ptr<FileIO::FileIO> ownedIo;
            FileIO::FileIO* ioPtr = fileIO;
            if (!ioPtr)
            {
                ownedIo = FileIO::createPlatformFileIO();
                ioPtr = ownedIo.get();
            }
            const auto desc = Scene::readScene(*ioPtr, chosenScene);
            for (const auto& entity : desc.entities)
            {
                if (entity.model && !entity.model->path().empty())
                {
                    const fs::path assetFile = assetsDir / Utils::Utf8::toFsPath(entity.model->path());
                    if (!fs::exists(assetFile, ec) || !fs::is_regular_file(assetFile, ec))
                    {
                        result.status = StudioProjectStatus::PartialMissing;
                        result.projectRoot = toNormalizedUtf8(absStudio);
                        result.scenePath = chosenScene;
                        result.message = fmt::format(
                            "Studio scene '{}' is missing referenced asset '{}'; you can create a fresh copy from the template without overwriting this folder.",
                            chosenScene, entity.model->path());
                        return result;
                    }
                }
            }
        }
        catch (const std::exception& error)
        {
            result.status = StudioProjectStatus::PartialMissing;
            result.projectRoot = toNormalizedUtf8(absStudio);
            result.message = fmt::format(
                "Studio scene '{}' could not be read ({}); you can create a fresh copy from the template.",
                chosenScene, error.what());
            return result;
        }

        result.status = StudioProjectStatus::Ready;
        result.projectRoot = toNormalizedUtf8(absStudio);
        result.scenePath = chosenScene;
        return result;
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

        const fs::path projectsRootFile = absDir / "projects_root.txt";
        bool projectsRootExists = false;
        if (probeFileWritable(projectsRootFile, projectsRootExists))
        {
            layout.projectsRootFilePath = toNormalizedUtf8(projectsRootFile);
            layout.projectsRootWritable = true;
        }
        else if (projectsRootExists && fs::is_regular_file(projectsRootFile, ec))
        {
            layout.projectsRootFilePath = toNormalizedUtf8(projectsRootFile);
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

    std::filesystem::path readProjectsRootDirectory(FileIO::FileIO& fileIO, const std::filesystem::path& configPath)
    {
        if (configPath.empty())
            return {};
        try
        {
            if (!fileIO.exists(configPath) || fileIO.directoryExists(configPath))
                return {};
            auto handle = fileIO.open(configPath, FileIO::OpenMode::Read, FileIO::ShareMode::Read);
            if (!handle)
                return {};
            const uint64_t fileSize = handle->size();
            if (fileSize == 0 || fileSize > 65536u)
                return {};
            std::string content(static_cast<size_t>(fileSize), '\0');
            const size_t bytesRead = handle->read(
                std::span<uint8_t>(reinterpret_cast<uint8_t*>(content.data()), content.size()));
            content.resize(bytesRead);
            if (!Utils::Utf8::isValid(content))
                return {};

            size_t pos = 0;
            while (pos < content.size())
            {
                const size_t newline = content.find('\n', pos);
                std::string_view line = (newline == std::string::npos)
                                            ? std::string_view(content).substr(pos)
                                            : std::string_view(content).substr(pos, newline - pos);
                pos = (newline == std::string::npos) ? content.size() : newline + 1;
                while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front())))
                    line.remove_prefix(1);
                while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
                    line.remove_suffix(1);
                if (line.empty())
                    continue;
                const fs::path candidate = normalizeCleanPath(Utils::Utf8::toFsPath(line));
                return candidate.is_absolute() ? candidate : fs::path{};
            }
        }
        catch (const std::exception& error)
        {
            Log::Registry::get("editor").warn("Cannot read projects root config '{}': {}", toNormalizedUtf8(configPath),
                                              error.what());
        }
        return {};
    }

    bool writeProjectsRootDirectory(FileIO::FileIO& fileIO, const std::filesystem::path& configPath,
                                    const std::filesystem::path& projectsRoot, std::string* errorMessage)
    {
        if (configPath.empty())
        {
            if (errorMessage)
                *errorMessage = "Projects root config path is empty";
            return false;
        }
        const fs::path normalizedRoot = normalizeCleanPath(projectsRoot);
        if (normalizedRoot.empty() || !normalizedRoot.is_absolute())
        {
            if (errorMessage)
                *errorMessage = "Projects root directory must be an absolute path";
            return false;
        }

        try
        {
            std::error_code ec;
            const fs::path parent = configPath.parent_path();
            if (!parent.empty())
                fs::create_directories(parent, ec);

            const auto mode = static_cast<FileIO::OpenMode>(static_cast<uint8_t>(FileIO::OpenMode::Write) |
                                                            static_cast<uint8_t>(FileIO::OpenMode::Create) |
                                                            static_cast<uint8_t>(FileIO::OpenMode::Truncate));
            auto handle = fileIO.open(configPath, mode, FileIO::ShareMode::Exclusive);
            if (!handle)
            {
                if (errorMessage)
                    *errorMessage = fmt::format("Cannot open '{}' for writing", toNormalizedUtf8(configPath));
                return false;
            }
            const std::string payload = toNormalizedUtf8(normalizedRoot) + "\n";
            const auto written = handle->write(
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(payload.data()), payload.size()));
            handle->flush();
            if (written != payload.size())
            {
                if (errorMessage)
                    *errorMessage = fmt::format("Incomplete write to '{}'", toNormalizedUtf8(configPath));
                return false;
            }
            return true;
        }
        catch (const std::exception& error)
        {
            if (errorMessage)
                *errorMessage = error.what();
            return false;
        }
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
                                               const std::filesystem::path& templateRoot,
                                               const std::filesystem::path& defaultStudioRoot)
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

        if (!defaultStudioRoot.empty())
        {
            const fs::path studioTemplateRoot = resolveStudioTemplateRoot(defaultStartupScene, templateRoot);
            const auto studio = ensureStudioProject(defaultStudioRoot, studioTemplateRoot, &fileIO);
            result.studioStatus = studio.status;
            result.projectRoot = studio.projectRoot;
            result.scenePath = studio.scenePath;
            result.startupNotice = studio.message;
            result.startupNoticeError = studio.status == StudioProjectStatus::PartialMissing ||
                                        studio.status == StudioProjectStatus::TemplateMissing ||
                                        studio.status == StudioProjectStatus::CopyFailed;
            if (!result.scenePath.empty())
                result.projectScenes = {result.scenePath};
            return result;
        }

        result.scenePath = defaultStartupScene;
        return result;
    }

    std::filesystem::path resolveStudioTemplateRoot(const std::string& defaultStartupScene,
                                                    const std::filesystem::path& templateRoot)
    {
        fs::path studioTemplateRoot;
        if (!defaultStartupScene.empty())
        {
            std::error_code ec;
            const fs::path absDefault = fs::absolute(Utils::Utf8::toFsPath(defaultStartupScene), ec);
            if (!ec)
            {
                try
                {
                    const fs::path candidate = App::deriveProjectRootFromSceneFile(absDefault);
                    if (isValidStudioTemplate(candidate))
                        studioTemplateRoot = candidate;
                }
                catch (const Error::Exception&)
                {
                }
            }
        }
        if (studioTemplateRoot.empty() && !templateRoot.empty())
            studioTemplateRoot = isValidStudioTemplate(templateRoot) ? templateRoot : (templateRoot / "studio");
        return normalizeCleanPath(studioTemplateRoot);
    }

    std::filesystem::path suggestNewStudioDirectory(const std::filesystem::path& baseStudioRoot)
    {
        if (baseStudioRoot.empty())
            return {};
        std::error_code ec;
        const fs::path absBase = normalizeCleanPath(fs::absolute(baseStudioRoot, ec));
        if (ec)
            return {};
        const auto isAvailable = [](const fs::path& candidate) {
            std::error_code checkEc;
            if (!fs::exists(candidate, checkEc))
                return !checkEc;
            return fs::is_directory(candidate, checkEc) && fs::is_empty(candidate, checkEc) && !checkEc;
        };
        if (isAvailable(absBase))
            return absBase;

        const fs::path parent = absBase.parent_path();
        std::string stem = Utils::Utf8::toUtf8String(absBase.filename());
        if (stem.empty())
            stem = "Studio";
        for (int index = 2; index <= 1000; ++index)
        {
            const fs::path candidate = parent / Utils::Utf8::toFsPath(fmt::format("{} ({})", stem, index));
            if (isAvailable(candidate))
                return candidate;
        }
        return {};
    }
}  // namespace Incubator::Editor
