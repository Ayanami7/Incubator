#include "app/editor/editing/editor_controller.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

#include "app/common/startup_config.h"
#include "app/editor/editor_app.h"
#include "app/editor/editor_user_data.h"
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

        std::string_view trimAscii(std::string_view text)
        {
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
                text.remove_prefix(1);
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
                text.remove_suffix(1);
            return text;
        }

        bool isSameNormalizedPath(const fs::path& lhs, const fs::path& rhs)
        {
            std::error_code ec;
            const fs::path leftAbs = normalizeCleanPath(fs::absolute(lhs, ec));
            const fs::path rightAbs = normalizeCleanPath(fs::absolute(rhs, ec));
#ifdef _WIN32
            const auto& left = leftAbs.native();
            const auto& right = rightAbs.native();
            return CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()), right.c_str(),
                                        static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
#else
            return leftAbs == rightAbs;
#endif
        }

        bool isValidProjectName(std::string_view name, std::string& errorMessage)
        {
            if (name.empty())
            {
                errorMessage = "Project name cannot be empty.";
                return false;
            }
            if (name == "." || name == "..")
            {
                errorMessage = "Project name cannot be '.' or '..'.";
                return false;
            }
            if (name.find('\0') != std::string_view::npos || !Utils::Utf8::isValid(name))
            {
                errorMessage = "Project name is not valid UTF-8.";
                return false;
            }
            constexpr std::string_view kForbidden = "<>:\"/\\|?*";
            if (name.find_first_of(kForbidden) != std::string_view::npos)
            {
                errorMessage = "Project name cannot contain path separators or reserved characters (<>:\"/\\|?*).";
                return false;
            }
            if (name.back() == '.' || name.back() == ' ')
            {
                errorMessage = "Project name cannot end with a dot or space.";
                return false;
            }
            return true;
        }
    }  // namespace

    void EditorController::setProjectsRootConfig(std::filesystem::path configPath, bool writable,
                                                 std::filesystem::path configuredRoot)
    {
        projectsRootConfigPath_ = std::move(configPath);
        projectsRootConfigWritable_ = writable;
        if (configuredRoot.empty())
        {
            configuredProjectsRoot_.clear();
            return;
        }
        const fs::path normalized = normalizeCleanPath(std::move(configuredRoot));
        configuredProjectsRoot_ = normalized.is_absolute() ? normalized : fs::path{};
    }

    std::filesystem::path EditorController::effectiveProjectsDirectory() const
    {
        return defaultProjectsDirectory(configuredProjectsRoot_);
    }

    void EditorController::setBeforeProjectSwitchCallback(std::function<void(EditorApp&)> callback)
    {
        beforeProjectSwitch_ = std::move(callback);
    }

    bool EditorController::requestNewProject(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        cancelFileAction();
        if (!settleForDirtyCheck(scene, clearColor))
        {
            beginNewProject();
            return false;
        }
        pendingAction_ = PendingAction::NewProject;
        pendingSaveAs_ = false;
        pendingOpenPath_.reset();
        pendingProjectRoot_.reset();
        pendingProjectScene_.reset();
        return true;
    }

    void EditorController::requestNewProject(EditorApp& app)
    {
        requestNewProject(app.scene(), app.clearColor());
    }

    void EditorController::beginNewProject()
    {
        newProjectTemplate_ = ProjectTemplate::Studio;
        const fs::path parentDir = effectiveProjectsDirectory();
        newProjectParentDir_ = pathBuffer(parentDir.empty() ? std::string() : toNormalizedUtf8(parentDir));

        std::string defaultName = "MyProject";
        if (!parentDir.empty())
        {
            std::error_code ec;
            if (fs::exists(parentDir / defaultName, ec))
            {
                for (int index = 2; index <= 1000; ++index)
                {
                    const std::string candidate = fmt::format("MyProject {}", index);
                    if (!fs::exists(parentDir / candidate, ec))
                    {
                        defaultName = candidate;
                        break;
                    }
                }
            }
        }
        newProjectName_ = pathBuffer(defaultName);
        newProjectSetAsDefaultRoot_ = false;
        newProjectOpen_ = true;
        if (operations_.messageError())
            operations_.setStatus("Choose a template, project name, and parent folder.", false);
    }

    void EditorController::cancelNewProject() noexcept
    {
        newProjectOpen_ = false;
    }

    void EditorController::setNewProjectName(std::string_view name)
    {
        newProjectName_ = pathBuffer(name);
    }

    void EditorController::setNewProjectParentDir(std::string_view path)
    {
        newProjectParentDir_ = pathBuffer(path);
    }

    std::filesystem::path EditorController::resolvedNewProjectPath() const
    {
        const std::string_view parentRaw = trimAscii(newProjectParentDir_.data());
        const std::string_view nameRaw = trimAscii(newProjectName_.data());
        if (parentRaw.empty() || nameRaw.empty() || !Utils::Utf8::isValid(parentRaw) || !Utils::Utf8::isValid(nameRaw))
            return {};
        std::string unused;
        if (!isValidProjectName(nameRaw, unused))
            return {};
        const fs::path parent = normalizeCleanPath(Utils::Utf8::toFsPath(parentRaw));
        if (!parent.is_absolute())
            return {};
        return normalizeCleanPath(parent / Utils::Utf8::toFsPath(nameRaw));
    }

    bool EditorController::confirmCreateNewProject(FileIO::FileIO* fileIO, std::filesystem::path* outProjectRoot,
                                                   std::string* outInitialScene)
    {
        const std::string_view nameRaw = trimAscii(newProjectName_.data());
        const std::string_view parentRaw = trimAscii(newProjectParentDir_.data());
        std::string nameError;
        if (!isValidProjectName(nameRaw, nameError))
        {
            operations_.setStatus(nameError, true);
            return false;
        }
        if (parentRaw.empty() || parentRaw.find('\0') != std::string_view::npos || !Utils::Utf8::isValid(parentRaw))
        {
            operations_.setStatus("Parent projects folder must be a valid UTF-8 absolute path.", true);
            return false;
        }
        const fs::path parentDir = normalizeCleanPath(Utils::Utf8::toFsPath(parentRaw));
        if (!parentDir.is_absolute())
        {
            operations_.setStatus("Parent projects folder must be an absolute path.", true);
            return false;
        }

        const fs::path targetDir = normalizeCleanPath(parentDir / Utils::Utf8::toFsPath(nameRaw));
        std::string createError;
        std::string initialScene;
        if (newProjectTemplate_ == ProjectTemplate::Studio)
        {
            if (studioTemplateRoot_.empty() || !isValidStudioTemplate(studioTemplateRoot_))
            {
                const std::string msg = fmt::format("Built-in Studio template '{}' is missing or incomplete.",
                                                    toNormalizedUtf8(studioTemplateRoot_));
                operations_.setStatus(msg, true);
                Log::Registry::get("editor").error("{}", msg);
                return false;
            }
            if (!copyStudioTemplateToDirectory(targetDir, studioTemplateRoot_, createError))
            {
                operations_.setStatus(createError, true);
                Log::Registry::get("editor").error("{}", createError);
                return false;
            }
            initialScene = toNormalizedUtf8(targetDir / "scenes" / "studio.json");
        }
        else
        {
            if (!createBlankProject(targetDir, createError, fileIO))
            {
                operations_.setStatus(createError, true);
                Log::Registry::get("editor").error("{}", createError);
                return false;
            }
            initialScene = toNormalizedUtf8(targetDir / "scenes" / "main.json");
        }

        bool configWarning = false;
        if (newProjectSetAsDefaultRoot_)
        {
            configuredProjectsRoot_ = parentDir;
            defaultStudioRoot_ = defaultStudioProjectDirectory(configuredProjectsRoot_);
            if (fileIO && !projectsRootConfigPath_.empty() && projectsRootConfigWritable_)
            {
                std::string configError;
                if (!writeProjectsRootDirectory(*fileIO, projectsRootConfigPath_, parentDir, &configError))
                {
                    configWarning = true;
                    Log::Registry::get("editor").warn("Cannot update projects_root.txt: {}", configError);
                }
            }
        }

        newProjectOpen_ = false;
        if (outProjectRoot)
            *outProjectRoot = targetDir;
        if (outInitialScene)
            *outInitialScene = initialScene;

        const std::string createdUtf8 = toNormalizedUtf8(targetDir);
        if (configWarning)
        {
            operations_.setStatus(
                fmt::format("Created project '{}' (default projects folder could not be saved).", createdUtf8),
                NoticeLevel::Warning);
        }
        else
        {
            operations_.setStatus(fmt::format("Created project '{}'.", createdUtf8), NoticeLevel::Success);
        }
        return true;
    }

    bool EditorController::confirmCreateNewProject(EditorApp& app)
    {
        fs::path createdRoot;
        std::string initialScene;
        if (!confirmCreateNewProject(&app.fileIO(), &createdRoot, &initialScene))
            return false;
        return switchProject(app, createdRoot, initialScene);
    }

    bool EditorController::requestSwitchProject(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                                const std::filesystem::path& projectRoot, std::string_view scenePath)
    {
        std::string validationError;
        if (!isValidProjectDirectory(projectRoot, &validationError))
        {
            operations_.setStatus(validationError, true);
            Log::Registry::get("editor").error("{}", validationError);
            return false;
        }
        std::error_code ec;
        const fs::path absProject = normalizeCleanPath(fs::absolute(projectRoot, ec));
        if (ec)
        {
            const std::string msg = fmt::format("Invalid project path '{}': {}", toNormalizedUtf8(projectRoot),
                                                ec.message());
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return false;
        }
        cancelFileAction();
        if (!settleForDirtyCheck(scene, clearColor))
            return false;
        pendingAction_ = PendingAction::SwitchProject;
        pendingSaveAs_ = false;
        pendingOpenPath_.reset();
        pendingProjectRoot_ = absProject;
        if (!scenePath.empty())
            pendingProjectScene_ = std::string(scenePath);
        else
            pendingProjectScene_.reset();
        return true;
    }

    bool EditorController::requestSwitchProject(EditorApp& app, const std::filesystem::path& projectRoot,
                                                std::string_view scenePath)
    {
        std::string validationError;
        if (!isValidProjectDirectory(projectRoot, &validationError))
        {
            operations_.setStatus(validationError, true);
            Log::Registry::get("editor").error("{}", validationError);
            return false;
        }
        if (projectRoot_ && isSameNormalizedPath(*projectRoot_, projectRoot))
        {
            if (!scenePath.empty())
            {
                requestOpenPath(app, scenePath);
                return true;
            }
            refreshSceneFiles(app.fileIO());
            beginOpen();
            operations_.setStatus("Already in this project; choose a scene to open.", NoticeLevel::Info);
            return true;
        }
        if (requestSwitchProject(app.scene(), app.clearColor(), projectRoot, scenePath))
            return true;
        return switchProject(app, projectRoot, scenePath);
    }

    bool EditorController::switchProject(EditorApp& app, const std::filesystem::path& projectRoot,
                                         std::string_view scenePath)
    {
        std::string validationError;
        if (!isValidProjectDirectory(projectRoot, &validationError))
        {
            operations_.setStatus(validationError, true);
            Log::Registry::get("editor").error("{}", validationError);
            return false;
        }
        std::error_code ec;
        const fs::path absProject = normalizeCleanPath(fs::absolute(projectRoot, ec));
        if (ec)
        {
            const std::string msg = fmt::format("Invalid project path '{}': {}", toNormalizedUtf8(projectRoot),
                                                ec.message());
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return false;
        }
        const fs::path assetsDir = normalizeCleanPath(absProject / "assets");

        cancelGizmoDrag(app.scene(), app.clearColor());
        commitPanelTransactions(app);
        cancelFileAction();
        cancelPendingAction();

        // 先释放视图层的旧材质预览 UI 纹理引用，再销毁旧模型缓存并换绑资产源。
        if (beforeProjectSwitch_)
            beforeProjectSwitch_(app);

        operations_.resetForProjectSwitch(app.scene(), app.clearColor());
        app.thumbnails().clear();
        hdriAssets_.reset();
        assetDirectory_.clear();
        focusedAssetPath_.clear();
        assetEntries_.clear();
        assetError_.clear();
        sceneFiles_.clear();
        outlinerAnchor_ = {};
        selectedLocalLight_.reset();
        marqueeDrag_.reset();
        discardedOpenRevision_.reset();
        resetCamera(app.scene());
        operationPath("");

        try
        {
            app.rebindProjectAssetRoot(assetsDir);
        }
        catch (const Error::Exception& error)
        {
            operations_.setStatus(fmt::format("Cannot switch project to '{}': {}", toNormalizedUtf8(absProject),
                                              error.message()),
                                  true);
            Log::Registry::get("editor").error("{}", operations_.message());
            return false;
        }

        setProjectRoot(absProject);
        syncCameraBookmarkScene(&app.fileIO(), true);
        browseDirectory();
        refreshSceneFiles(app.fileIO());

        if (!scenePath.empty())
        {
            if (load(app, scenePath, false))
            {
                operations_.setStatus(
                    fmt::format("Opened project '{}' ({})", Utils::Utf8::toUtf8String(absProject.filename()),
                                displayScenePath(operations_.currentFile())),
                    NoticeLevel::Success);
                return true;
            }
            return false;
        }

        const auto scenes = scanProjectScenes(absProject);
        if (scenes.size() == 1u)
        {
            if (load(app, scenes.front(), false))
            {
                operations_.setStatus(
                    fmt::format("Opened project '{}' ({})", Utils::Utf8::toUtf8String(absProject.filename()),
                                displayScenePath(operations_.currentFile())),
                    NoticeLevel::Success);
                return true;
            }
            return false;
        }
        if (scenes.size() >= 2u)
        {
            beginOpen();
            operations_.setStatus(
                fmt::format("Switched to project '{}'; choose a scene to open.",
                            Utils::Utf8::toUtf8String(absProject.filename())),
                NoticeLevel::Info);
            return true;
        }

        operations_.setStatus(
            fmt::format("Opened empty project '{}'.", Utils::Utf8::toUtf8String(absProject.filename())),
            NoticeLevel::Info);
        return true;
    }

    void EditorController::requestOpenRecent(EditorApp& app, std::string_view path)
    {
        if (path.empty() || !Utils::Utf8::isValid(path))
            return;
        std::error_code ec;
        const fs::path candidate = normalizeCleanPath(fs::absolute(Utils::Utf8::toFsPath(path), ec));
        if (ec || !fs::exists(candidate, ec) || !fs::is_regular_file(candidate, ec))
        {
            operations_.setStatus(fmt::format("Recent scene '{}' no longer exists.", path), true);
            return;
        }
        fs::path targetProject;
        try
        {
            targetProject = App::deriveProjectRootFromSceneFile(candidate);
        }
        catch (const Error::Exception& error)
        {
            operations_.setStatus(error.message(), true);
            return;
        }
        const std::string candidateUtf8 = toNormalizedUtf8(candidate);
        if (projectRoot_ && isSameNormalizedPath(*projectRoot_, targetProject))
        {
            requestOpenPath(app, candidateUtf8);
            return;
        }
        requestSwitchProject(app, targetProject, candidateUtf8);
    }

    std::vector<RecentProjectEntry> EditorController::recentProjectEntries() const
    {
        std::vector<RecentProjectEntry> entries;
        entries.reserve(recentScenes_.size());
        for (const auto& rawPath : recentScenes_)
        {
            RecentProjectEntry entry;
            entry.scenePath = rawPath;
            if (rawPath.empty() || !Utils::Utf8::isValid(rawPath))
            {
                entry.projectName = "Invalid Entry";
                entry.sceneName = rawPath;
                entry.exists = false;
                entries.push_back(std::move(entry));
                continue;
            }
            const fs::path sceneFs = normalizeCleanPath(Utils::Utf8::toFsPath(rawPath));
            entry.sceneName = Utils::Utf8::toUtf8String(sceneFs.filename());
            std::error_code ec;
            entry.exists = fs::is_regular_file(sceneFs, ec) && !ec;
            fs::path rootFs;
            try
            {
                rootFs = normalizeCleanPath(App::deriveProjectRootFromSceneFile(sceneFs));
            }
            catch (const Error::Exception&)
            {
                rootFs = normalizeCleanPath(sceneFs.parent_path());
            }
            entry.projectRoot = toNormalizedUtf8(rootFs);
            entry.projectName = Utils::Utf8::toUtf8String(rootFs.filename());
            if (entry.projectName.empty())
                entry.projectName = entry.projectRoot;
            entries.push_back(std::move(entry));
        }
        return entries;
    }

    bool EditorController::removeRecentScene(FileIO::FileIO* fileIO, std::string_view path)
    {
        if (path.empty() || !Utils::Utf8::isValid(path))
            return false;
        const fs::path targetFs = normalizeCleanPath(Utils::Utf8::toFsPath(path));
        const auto oldSize = recentScenes_.size();
        std::erase_if(recentScenes_, [&](const std::string& item) {
            if (!Utils::Utf8::isValid(item))
                return item == path;
            const fs::path itemFs = normalizeCleanPath(Utils::Utf8::toFsPath(item));
            return isSameNormalizedPath(itemFs, targetFs) || item == path;
        });
        if (recentScenes_.size() == oldSize)
            return false;
        if (!fileIO || recentStoragePath_.empty() || !recentStorageWritable_)
            return true;
        if (!Utils::Utf8::isValid(recentStoragePath_))
            return false;
        std::string errorMessage;
        if (!writeRecentSceneList(*fileIO, Utils::Utf8::toFsPath(recentStoragePath_), recentScenes_, &errorMessage))
        {
            const std::string warning =
                fmt::format("Cannot update recent scenes ({}); editing remains active", errorMessage);
            operations_.setStatus(warning, NoticeLevel::Warning);
            Log::Registry::get("editor").warn("{}", warning);
            return false;
        }
        return true;
    }

    bool EditorController::updateDefaultProjectsDirectory(FileIO::FileIO* fileIO,
                                                          const std::filesystem::path& directory)
    {
        if (directory.empty())
            return false;
        const fs::path normalized = normalizeCleanPath(directory);
        if (!normalized.is_absolute())
        {
            operations_.setStatus("Default projects folder must be an absolute path.", true);
            return false;
        }
        configuredProjectsRoot_ = normalized;
        defaultStudioRoot_ = defaultStudioProjectDirectory(configuredProjectsRoot_);
        if (fileIO && !projectsRootConfigPath_.empty() && projectsRootConfigWritable_)
        {
            std::string configError;
            if (!writeProjectsRootDirectory(*fileIO, projectsRootConfigPath_, normalized, &configError))
            {
                const std::string warning =
                    fmt::format("Updated default projects folder in session only ({}).", configError);
                operations_.setStatus(warning, NoticeLevel::Warning);
                Log::Registry::get("editor").warn("{}", warning);
                return false;
            }
        }
        operations_.setStatus(fmt::format("Default projects folder set to '{}'.", toNormalizedUtf8(normalized)),
                              NoticeLevel::Success);
        return true;
    }
}  // namespace Incubator::Editor
