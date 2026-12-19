#include "app/editor/editing/editor_controller.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <utility>

#include "app/editor/editor_app.h"
#include "app/editor/editor_user_data.h"
#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/model/prepared_model.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_importer.h"
#include "runtime/resource/resource_manager.h"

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

        bool pathComponentEquals(const fs::path& lhs, const fs::path& rhs)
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

        std::vector<fs::path> pathComponents(const fs::path& path)
        {
            std::vector<fs::path> parts;
            for (const auto& part : path)
            {
                if (!part.empty() && part != ".")
                    parts.push_back(part);
            }
            return parts;
        }

        bool isSubPath(const fs::path& base, const fs::path& candidate, bool allowEqual)
        {
            const auto baseParts = pathComponents(normalizeCleanPath(base));
            const auto candParts = pathComponents(normalizeCleanPath(candidate));
            if (candParts.size() < baseParts.size() || (!allowEqual && candParts.size() == baseParts.size()))
                return false;
            for (size_t i = 0; i < baseParts.size(); ++i)
            {
                if (!pathComponentEquals(baseParts[i], candParts[i]))
                    return false;
            }
            return true;
        }
    }  // namespace

    void EditorController::setProjectRoot(const std::filesystem::path& projectRoot)
    {
        if (projectRoot.empty())
        {
            projectRoot_.reset();
            return;
        }
        std::error_code ec;
        const fs::path absRoot = fs::absolute(projectRoot, ec);
        projectRoot_ = normalizeCleanPath(ec ? projectRoot : absRoot);
    }

    void EditorController::clearProjectRoot() noexcept
    {
        projectRoot_.reset();
    }

    std::string EditorController::displayScenePath(std::string_view path) const
    {
        if (!projectRoot_ || path.empty() || !Utils::Utf8::isValid(path))
            return std::string(path);
        const fs::path target = normalizeCleanPath(Utils::Utf8::toFsPath(path));
        if (!target.is_absolute())
        {
            std::string normalized(path);
            std::replace(normalized.begin(), normalized.end(), '\\', '/');
            return normalized;
        }
        if (isSubPath(*projectRoot_, target, false))
        {
            const auto baseParts = pathComponents(*projectRoot_);
            const auto targetParts = pathComponents(target);
            fs::path rel;
            for (size_t i = baseParts.size(); i < targetParts.size(); ++i)
                rel /= targetParts[i];
            std::string result = Utils::Utf8::toUtf8String(rel);
            std::replace(result.begin(), result.end(), '\\', '/');
            return result;
        }
        return toNormalizedUtf8(target);
    }

    std::optional<std::string> EditorController::resolveScenePath(std::string_view rawPath, bool forSave,
                                                                  std::string& errorMessage) const
    {
        if (rawPath.find('\0') != std::string_view::npos || !Utils::Utf8::isValid(rawPath))
        {
            errorMessage = "Invalid UTF-8 scene path";
            return std::nullopt;
        }
        if (!projectRoot_)
            return std::string(rawPath);
        if (rawPath.empty())
        {
            errorMessage = "Scene path cannot be empty";
            return std::nullopt;
        }

        const fs::path root = *projectRoot_;
        const fs::path scenesRoot = normalizeCleanPath(root / "scenes");
        const fs::path rawFsPath = Utils::Utf8::toFsPath(rawPath);
        const fs::path input = normalizeCleanPath(rawFsPath);
        if (input.empty() || input == "." || input == "..")
        {
            errorMessage = "Scene path cannot be empty";
            return std::nullopt;
        }

        fs::path candidate;
        if (input.is_absolute())
        {
            candidate = input;
        }
        else
        {
            if (input.has_root_name() || input.has_root_directory())
            {
                errorMessage =
                    "Cannot access scene outside the active project directory; restart with --project or --scene to switch projects.";
                return std::nullopt;
            }
            fs::path rawFirst;
            for (const auto& part : rawFsPath)
            {
                if (!part.empty() && part != ".")
                {
                    rawFirst = part;
                    break;
                }
            }
            const auto first = *input.begin();
            if (first == ".." || rawFirst == "..")
            {
                errorMessage =
                    "Cannot access scene outside the active project directory; restart with --project or --scene to switch projects.";
                return std::nullopt;
            }
            if (pathComponentEquals(rawFirst, "scenes"))
            {
                candidate = normalizeCleanPath(root / rawFsPath);
            }
            else if (pathComponentEquals(rawFirst, "assets"))
            {
                if (forSave)
                {
                    errorMessage = "Scenes must be saved inside '<project>/scenes/' rather than 'assets/'.";
                    return std::nullopt;
                }
                candidate = normalizeCleanPath(root / rawFsPath);
            }
            else
            {
                candidate = normalizeCleanPath(scenesRoot / input);
            }
        }

        if (forSave)
        {
            if (!isSubPath(scenesRoot, candidate, false))
            {
                if (isSubPath(root, candidate, true))
                    errorMessage = "Scenes must be saved inside the active project's 'scenes/' directory.";
                else
                    errorMessage =
                        "Cannot save scene outside the active project directory; restart with --project or --scene to switch projects.";
                return std::nullopt;
            }
        }
        else if (!isSubPath(root, candidate, false))
        {
            errorMessage =
                "Cannot open scene from another project; restart with --project or --scene to switch projects.";
            return std::nullopt;
        }

        return toNormalizedUtf8(candidate);
    }

    void EditorController::initialize(EditorApp& app, std::string_view path)
    {
        operations_.initialize(app.renderer());
        loadRecentScenes(&app.fileIO());
        if (!path.empty())
            load(app, path, true);
        syncCameraBookmarkScene(&app.fileIO(), true);
        browseDirectory();
    }

    void EditorController::initialize(Render::Renderer& renderer)
    {
        operations_.initialize(renderer);
        browseDirectory();
    }

    Scene::EntityId EditorController::createEntity(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        return addModel(scene, clearColor, creationPath(useObj_), initialTransform(useObj_))
                   ? operations_.selected()
                   : Scene::EntityId{};
    }

    Scene::EntityId EditorController::createEntity(EditorApp& app)
    {
        const std::string_view preset = creationPath(useObj_);
        if (app.assetSource().exists(preset))
            return addModel(app, preset, initialTransform(useObj_)) ? operations_.selected() : Scene::EntityId{};

        const std::string_view studioCandidate =
            useObj_ ? "models/studio/pedestal.obj" : "models/studio/scifi_helmet/SciFiHelmet.gltf";
        if (app.assetSource().exists(studioCandidate))
            return addModel(app, studioCandidate) ? operations_.selected() : Scene::EntityId{};

        return addModel(app, preset, initialTransform(useObj_)) ? operations_.selected() : Scene::EntityId{};
    }

    bool EditorController::addModel(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string_view path,
                                    const Scene::Transform& transform)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        const bool added = operations_.addModel(scene, clearColor, path, transform);
        if (added)
            selectedLocalLight_.reset();
        return added;
    }

    bool EditorController::addModel(EditorApp& app, std::string_view path, const Scene::Transform& transform)
    {
        return addModel(app.scene(), app.clearColor(), path, transform);
    }

    bool EditorController::save(const Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                FileIO::FileIO* fileIO, std::string_view path)
    {
        if (!fileIO)
            return false;
        std::string errorMessage;
        const auto resolved = resolveScenePath(path, true, errorMessage);
        if (!resolved)
        {
            operations_.setStatus(errorMessage, true);
            Log::Registry::get("editor").error("{}", errorMessage);
            return false;
        }
        if (!operations_.save(*fileIO, scene, clearColor, *resolved))
            return false;
        const std::string& savedPath = operations_.currentFile().empty() ? *resolved : operations_.currentFile();
        if (projectRoot_)
            scenePath_ = pathBuffer(displayScenePath(savedPath));
        syncCameraBookmarkScene(fileIO, false);
        recordAndPersistRecent(savedPath, fileIO);
        return true;
    }

    bool EditorController::save(EditorApp& app, std::string_view path)
    {
        return save(app.scene(), app.clearColor(), &app.fileIO(), path);
    }

    bool EditorController::save(const Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                FileIO::FileIO* fileIO)
    {
        if (operations_.currentFile().empty())
        {
            beginSaveAs();
            return false;
        }
        return save(scene, clearColor, fileIO, operations_.currentFile());
    }

    bool EditorController::save(EditorApp& app)
    {
        return save(app.scene(), app.clearColor(), &app.fileIO());
    }

    bool EditorController::load(std::unique_ptr<Scene::Scene>& scene, std::array<float, 4>& clearColor,
                                FileIO::FileIO* fileIO, std::string_view path, bool rethrow)
    {
        if (!fileIO)
            return false;
        std::string errorMessage;
        const auto resolved = resolveScenePath(path, false, errorMessage);
        if (!resolved)
        {
            operations_.setStatus(errorMessage, true);
            Log::Registry::get("editor").error("{}", errorMessage);
            if (rethrow)
                throw Error::Exception(Error::Code::CONFIG, errorMessage);
            return false;
        }
        auto rebuilt = operations_.load(*fileIO, *resolved, rethrow);
        if (!rebuilt)
            return false;
        scene = std::move(rebuilt->scene);
        clearColor = rebuilt->clearColor;
        selectedLocalLight_.reset();
        cancelInteraction(*scene, clearColor, false, true);
        cancelPendingAction();
        orbit_.synchronize(scene->camera());
        const std::string& loadedPath = operations_.currentFile().empty() ? *resolved : operations_.currentFile();
        scenePath_ = pathBuffer(displayScenePath(loadedPath));
        syncCameraBookmarkScene(fileIO, false);
        recordAndPersistRecent(loadedPath, fileIO);
        return true;
    }

    bool EditorController::load(EditorApp& app, std::string_view path, bool rethrow)
    {
        std::string errorMessage;
        const auto resolved = resolveScenePath(path, false, errorMessage);
        if (!resolved)
        {
            operations_.setStatus(errorMessage, true);
            Log::Registry::get("editor").error("{}", errorMessage);
            if (rethrow)
                throw Error::Exception(Error::Code::CONFIG, errorMessage);
            return false;
        }
        auto rebuilt = operations_.load(app.fileIO(), *resolved, rethrow);
        if (!rebuilt)
            return false;
        app.setScene(std::move(rebuilt->scene));
        app.clearColor() = rebuilt->clearColor;
        selectedLocalLight_.reset();
        cancelInteraction(app);
        cancelPendingAction();
        orbit_.synchronize(app.scene().camera());
        const std::string& loadedPath = operations_.currentFile().empty() ? *resolved : operations_.currentFile();
        scenePath_ = pathBuffer(displayScenePath(loadedPath));
        syncCameraBookmarkScene(&app.fileIO(), false);
        recordAndPersistRecent(loadedPath, &app.fileIO());
        return true;
    }

    void EditorController::setRecentStoragePath(std::string storagePath, bool writable)
    {
        recentStoragePath_ = std::move(storagePath);
        recentStorageWritable_ = writable;
    }

    void EditorController::setTemplateRoot(std::filesystem::path templateRoot)
    {
        if (templateRoot.empty())
        {
            templateRoot_.clear();
            return;
        }
        std::error_code ec;
        const fs::path absRoot = fs::absolute(templateRoot, ec);
        templateRoot_ = normalizeCleanPath(ec ? templateRoot : absRoot);
    }

    void EditorController::setStudioPaths(std::filesystem::path defaultStudioRoot,
                                          std::filesystem::path studioTemplateRoot)
    {
        std::error_code ec;
        if (defaultStudioRoot.empty())
        {
            defaultStudioRoot_.clear();
        }
        else
        {
            const fs::path absStudio = fs::absolute(defaultStudioRoot, ec);
            defaultStudioRoot_ = normalizeCleanPath(ec ? defaultStudioRoot : absStudio);
        }

        if (studioTemplateRoot.empty())
        {
            studioTemplateRoot_.clear();
        }
        else
        {
            const fs::path absTemplate = fs::absolute(studioTemplateRoot, ec);
            studioTemplateRoot_ = normalizeCleanPath(ec ? studioTemplateRoot : absTemplate);
        }
    }

    void EditorController::beginCreateStudioCopy(std::string_view initialMessage, bool isError)
    {
        lastCreatedStudioScene_.reset();
        const fs::path suggested = suggestNewStudioDirectory(defaultStudioRoot_);
        studioCopyPath_ = pathBuffer(suggested.empty() ? std::string() : toNormalizedUtf8(suggested));
        createStudioCopyOpen_ = true;
        if (!initialMessage.empty())
            operations_.setStatus(std::string(initialMessage), isError ? NoticeLevel::Error : NoticeLevel::Info);
        else if (operations_.messageError())
            operations_.setStatus("Choose a new or empty destination folder for the Studio copy.", false);
    }

    void EditorController::cancelCreateStudioCopy()
    {
        createStudioCopyOpen_ = false;
        operations_.setStatus("Cancelled creating Studio copy; existing files remain untouched.", false);
    }

    void EditorController::setStudioCopyPath(std::string_view path)
    {
        studioCopyPath_ = pathBuffer(path);
    }

    bool EditorController::confirmCreateStudioCopy(FileIO::FileIO* fileIO)
    {
        std::string_view raw(studioCopyPath_.data());
        while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())))
            raw.remove_prefix(1);
        while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())))
            raw.remove_suffix(1);

        if (raw.empty())
        {
            operations_.setStatus("Destination directory cannot be empty.", true);
            return false;
        }
        if (raw.find('\0') != std::string_view::npos || !Utils::Utf8::isValid(raw))
        {
            operations_.setStatus("Invalid UTF-8 destination directory path.", true);
            return false;
        }
        if (studioTemplateRoot_.empty() || !isValidStudioTemplate(studioTemplateRoot_))
        {
            const std::string msg = fmt::format("Built-in Studio template '{}' is missing or incomplete.",
                                                toNormalizedUtf8(studioTemplateRoot_));
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return false;
        }

        fs::path targetDir = Utils::Utf8::toFsPath(raw);
        if (!targetDir.is_absolute() && !targetDir.has_root_name() && !targetDir.has_root_directory() &&
            !defaultStudioRoot_.empty())
        {
            const fs::path baseParent = defaultStudioRoot_.parent_path();
            if (!baseParent.empty())
                targetDir = baseParent / targetDir;
        }
        std::string copyError;
        if (!copyStudioTemplateToDirectory(targetDir, studioTemplateRoot_, copyError))
        {
            operations_.setStatus(copyError, true);
            Log::Registry::get("editor").error("{}", copyError);
            return false;
        }

        std::error_code ec;
        const fs::path absTarget = normalizeCleanPath(fs::absolute(targetDir, ec));
        const fs::path newScenePath = (ec ? normalizeCleanPath(targetDir) : absTarget) / "scenes" / "studio.json";
        const std::string sceneUtf8 = toNormalizedUtf8(newScenePath);
        lastCreatedStudioScene_ = sceneUtf8;
        createStudioCopyOpen_ = false;

        bool recentSaved = true;
        if (isRecentSceneRecordable(newScenePath, templateRoot_))
        {
            recordRecentScene(sceneUtf8);
            if (!recentStoragePath_.empty() && recentStorageWritable_)
                recentSaved = saveRecentScenes(fileIO);
        }

        const std::string createdDir = toNormalizedUtf8(ec ? targetDir : absTarget);
        if (recentSaved)
        {
            operations_.setStatus(
                fmt::format("Created Studio copy at '{}'. Restart the Editor to open the new copy.", createdDir),
                NoticeLevel::Success);
        }
        else
        {
            operations_.setStatus(
                fmt::format(
                    "Created Studio copy at '{}' (recent list could not be updated). Restart the Editor to open it.",
                    createdDir),
                NoticeLevel::Warning);
        }
        return true;
    }

    bool EditorController::confirmCreateStudioCopy(EditorApp& app)
    {
        return confirmCreateStudioCopy(&app.fileIO());
    }

    void EditorController::recordAndPersistRecent(std::string_view path, FileIO::FileIO* fileIO)
    {
        if (recentStoragePath_.empty())
        {
            recordRecentScene(path);
            return;
        }
        if (path.empty() || !Utils::Utf8::isValid(path))
            return;
        std::error_code ec;
        const fs::path candidate = normalizeCleanPath(fs::absolute(Utils::Utf8::toFsPath(path), ec));
        if (ec || !isRecentSceneRecordable(candidate, templateRoot_))
            return;
        recordRecentScene(toNormalizedUtf8(candidate));
        saveRecentScenes(fileIO);
    }

    void EditorController::recordRecentScene(std::string_view path)
    {
        std::string normalized(path);
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        while (!normalized.empty() && std::isspace(static_cast<unsigned char>(normalized.front())))
            normalized.erase(normalized.begin());
        while (!normalized.empty() && std::isspace(static_cast<unsigned char>(normalized.back())))
            normalized.pop_back();
        if (normalized.empty())
            return;

        recentScenes_.erase(std::remove(recentScenes_.begin(), recentScenes_.end(), normalized), recentScenes_.end());
        recentScenes_.insert(recentScenes_.begin(), std::move(normalized));
        constexpr size_t MAX_RECENT_SCENES = 8;
        if (recentScenes_.size() > MAX_RECENT_SCENES)
            recentScenes_.resize(MAX_RECENT_SCENES);
    }

    void EditorController::loadRecentScenes(FileIO::FileIO* fileIO)
    {
        loadRecentScenes(fileIO, recentStoragePath_);
    }

    void EditorController::loadRecentScenes(FileIO::FileIO* fileIO, std::string_view storagePath)
    {
        if (!fileIO || storagePath.empty() || !Utils::Utf8::isValid(storagePath))
            return;
        auto entries = readRecentSceneList(*fileIO, Utils::Utf8::toFsPath(storagePath));
        constexpr size_t MAX_RECENT_SCENES = 8;
        if (entries.size() > MAX_RECENT_SCENES)
            entries.resize(MAX_RECENT_SCENES);
        recentScenes_ = std::move(entries);
    }

    bool EditorController::saveRecentScenes(FileIO::FileIO* fileIO)
    {
        if (!fileIO || recentStoragePath_.empty() || !recentStorageWritable_ || recentScenes_.empty())
            return true;
        if (!Utils::Utf8::isValid(recentStoragePath_))
            return false;
        std::string errorMessage;
        if (!writeRecentSceneList(*fileIO, Utils::Utf8::toFsPath(recentStoragePath_), recentScenes_, &errorMessage))
        {
            const std::string warning =
                fmt::format("Cannot save recent scenes ({}); editing remains active", errorMessage);
            operations_.setStatus(warning, NoticeLevel::Warning);
            Log::Registry::get("editor").warn("{}", warning);
            return false;
        }
        return true;
    }

    bool EditorController::saveRecentScenes(FileIO::FileIO* fileIO, std::string_view storagePath) const
    {
        if (!fileIO || storagePath.empty() || recentScenes_.empty())
            return true;
        if (!Utils::Utf8::isValid(storagePath))
            return false;
        return writeRecentSceneList(*fileIO, Utils::Utf8::toFsPath(storagePath), recentScenes_);
    }

    bool EditorController::clearRecentScenes(FileIO::FileIO* fileIO)
    {
        recentScenes_.clear();
        if (!fileIO || recentStoragePath_.empty() || !recentStorageWritable_)
            return true;
        if (!Utils::Utf8::isValid(recentStoragePath_))
            return false;
        std::string errorMessage;
        if (!writeRecentSceneList(*fileIO, Utils::Utf8::toFsPath(recentStoragePath_), {}, &errorMessage))
        {
            const std::string warning =
                fmt::format("Cannot clear recent scenes ({}); editing remains active", errorMessage);
            operations_.setStatus(warning, NoticeLevel::Warning);
            Log::Registry::get("editor").warn("{}", warning);
            return false;
        }
        operations_.setStatus("Cleared recent scenes.", NoticeLevel::Info);
        return true;
    }

    void EditorController::requestOpenPath(EditorApp& app, std::string_view path)
    {
        if (path.empty())
            return;
        std::string errorMessage;
        const auto resolved = resolveScenePath(path, false, errorMessage);
        if (!resolved)
        {
            operations_.setStatus(errorMessage, true);
            Log::Registry::get("editor").error("{}", errorMessage);
            return;
        }
        cancelFileAction();
        if (!deferOpen(app.scene(), app.clearColor(), *resolved))
            load(app, *resolved);
    }

    void EditorController::beginSaveAs() noexcept
    {
        fileAction_ = FileAction::SaveAs;
    }

    void EditorController::beginOpen() noexcept
    {
        fileAction_ = FileAction::Open;
        discardedOpenRevision_.reset();
    }

    void EditorController::cancelFileAction() noexcept
    {
        fileAction_ = FileAction::None;
        discardedOpenRevision_.reset();
    }

    bool EditorController::consumeSaveRequested() noexcept
    {
        if (!saveRequested_)
            return false;
        saveRequested_ = false;
        return true;
    }

    bool EditorController::requestOpen(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        if (!settleForDirtyCheck(scene, clearColor))
        {
            beginOpen();
            return false;
        }
        cancelFileAction();
        pendingAction_ = PendingAction::Open;
        pendingSaveAs_ = false;
        pendingOpenPath_.reset();
        return true;
    }

    void EditorController::requestOpen(EditorApp& app)
    {
        requestOpen(app.scene(), app.clearColor());
    }

    bool EditorController::requestClear(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        if (!settleForDirtyCheck(scene, clearColor))
        {
            clear(scene, clearColor);
            return false;
        }
        pendingAction_ = PendingAction::Clear;
        pendingSaveAs_ = false;
        return true;
    }

    void EditorController::requestClear(EditorApp& app)
    {
        requestClear(app.scene(), app.clearColor());
    }

    void EditorController::requestNew(EditorApp& app)
    {
        cancelFileAction();
        pendingAction_ = PendingAction::New;
        pendingSaveAs_ = false;
        if (!settleForDirtyCheck(app.scene(), app.clearColor()))
        {
            executePendingAction(app.scene(), app.clearColor());
            cancelPendingAction();
        }
    }

    bool EditorController::requestExit(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        if (!settleForDirtyCheck(scene, clearColor))
        {
            exitRequested_ = true;
            return true;
        }
        pendingAction_ = PendingAction::Exit;
        pendingSaveAs_ = false;
        return false;
    }

    void EditorController::requestExit(EditorApp& app)
    {
        if (requestExit(app.scene(), app.clearColor()))
        {
            clearExitRequested();
            app.requestExit();
        }
    }

    bool EditorController::requestClose(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        if (!settleForDirtyCheck(scene, clearColor))
            return false;
        pendingAction_ = PendingAction::Exit;
        pendingSaveAs_ = false;
        return true;
    }

    void EditorController::requestClose(EditorApp& app)
    {
        if (requestClose(app.scene(), app.clearColor()))
            app.window().setShouldClose(false);
    }

    bool EditorController::resolveUnsavedSave(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                              FileIO::FileIO* fileIO)
    {
        if (!operations_.currentFile().empty())
        {
            if (!save(scene, clearColor, fileIO))
                return false;
            executePendingAction(scene, clearColor);
            cancelPendingAction();
            return exitRequested_;
        }
        pendingSaveAs_ = true;
        if (pendingOpenPath_)
            operationPath("");
        beginSaveAs();
        return false;
    }

    bool EditorController::resolveUnsavedSave(EditorApp& app)
    {
        const bool resumeOpen = pendingAction_ == PendingAction::Open && pendingOpenPath_.has_value();
        const bool resumeSwitch = pendingAction_ == PendingAction::SwitchProject && pendingProjectRoot_.has_value();
        const auto switchRoot = pendingProjectRoot_;
        const auto switchScene = pendingProjectScene_;
        if (resolveUnsavedSave(app.scene(), app.clearColor(), &app.fileIO()))
        {
            clearExitRequested();
            app.requestExit();
            return true;
        }
        if (resumeOpen && fileAction_ == FileAction::Open)
            confirmFileAction(app);
        else if (resumeSwitch && pendingAction_ == PendingAction::None && switchRoot)
            switchProject(app, *switchRoot, switchScene ? std::string_view(*switchScene) : std::string_view{});
        return false;
    }

    bool EditorController::discardPendingAction(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        const bool discardingForOpen = pendingAction_ == PendingAction::Open;
        if (discardingForOpen)
            settleForDirtyCheck(scene, clearColor);
        executePendingAction(scene, clearColor);
        if (discardingForOpen)
            discardedOpenRevision_ = operations_.currentRevision();
        cancelPendingAction();
        return exitRequested_;
    }

    bool EditorController::discardPendingAction(EditorApp& app)
    {
        const bool resumeOpen = pendingAction_ == PendingAction::Open && pendingOpenPath_.has_value();
        const bool resumeSwitch = pendingAction_ == PendingAction::SwitchProject && pendingProjectRoot_.has_value();
        const auto switchRoot = pendingProjectRoot_;
        const auto switchScene = pendingProjectScene_;
        if (discardPendingAction(app.scene(), app.clearColor()))
        {
            clearExitRequested();
            app.requestExit();
            return true;
        }
        if (resumeOpen && fileAction_ == FileAction::Open)
            confirmFileAction(app);
        else if (resumeSwitch && switchRoot)
            switchProject(app, *switchRoot, switchScene ? std::string_view(*switchScene) : std::string_view{});
        return false;
    }

    void EditorController::cancelPendingAction() noexcept
    {
        pendingAction_ = PendingAction::None;
        pendingSaveAs_ = false;
        pendingOpenPath_.reset();
        pendingProjectRoot_.reset();
        pendingProjectScene_.reset();
    }

    void EditorController::operationPath(std::string_view path)
    {
        scenePath_ = pathBuffer(path);
    }

    bool EditorController::confirmFileAction(std::unique_ptr<Scene::Scene>& scene, std::array<float, 4>& clearColor,
                                             FileIO::FileIO* fileIO)
    {
        if (!scene)
            return false;
        if (fileAction_ == FileAction::Open)
        {
            const std::string path(scenePath_.data());
            std::string errorMessage;
            const auto resolved = resolveScenePath(path, false, errorMessage);
            if (!resolved)
            {
                operations_.setStatus(errorMessage, true);
                Log::Registry::get("editor").error("{}", errorMessage);
                return false;
            }
            if (deferOpen(*scene, clearColor, *resolved) || !load(scene, clearColor, fileIO, *resolved))
                return false;
            cancelFileAction();
            return true;
        }
        const bool resumeOpen = pendingSaveAs_ && pendingAction_ == PendingAction::Open && pendingOpenPath_.has_value();
        if (!confirmFileAction(*scene, clearColor, fileIO))
            return false;
        return !resumeOpen || confirmFileAction(scene, clearColor, fileIO);
    }

    bool EditorController::confirmFileAction(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                             FileIO::FileIO* fileIO)
    {
        if (fileAction_ != FileAction::SaveAs)
            return false;
        const std::string path(scenePath_.data());
        if (!save(scene, clearColor, fileIO, path))
            return false;
        cancelFileAction();
        if (pendingSaveAs_)
        {
            executePendingAction(scene, clearColor);
            cancelPendingAction();
        }
        return true;
    }

    bool EditorController::confirmFileAction(EditorApp& app)
    {
        if (fileAction_ == FileAction::Open)
        {
            const std::string path(scenePath_.data());
            std::string errorMessage;
            const auto resolved = resolveScenePath(path, false, errorMessage);
            if (!resolved)
            {
                operations_.setStatus(errorMessage, true);
                Log::Registry::get("editor").error("{}", errorMessage);
                return false;
            }
            if (deferOpen(app.scene(), app.clearColor(), *resolved) || !load(app, *resolved))
                return false;
            cancelFileAction();
            return true;
        }
        const bool resumeOpen = pendingSaveAs_ && pendingAction_ == PendingAction::Open && pendingOpenPath_.has_value();
        const bool resumeSwitch =
            pendingSaveAs_ && pendingAction_ == PendingAction::SwitchProject && pendingProjectRoot_.has_value();
        const auto switchRoot = pendingProjectRoot_;
        const auto switchScene = pendingProjectScene_;
        if (!confirmFileAction(app.scene(), app.clearColor(), &app.fileIO()))
            return false;
        if (exitRequested_)
        {
            clearExitRequested();
            app.requestExit();
        }
        if (resumeSwitch && switchRoot)
            return switchProject(app, *switchRoot, switchScene ? std::string_view(*switchScene) : std::string_view{});
        return !resumeOpen || confirmFileAction(app);
    }

    bool EditorController::undo(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        cancelGizmoDrag(scene, clearColor);
        if (!operations_.undo(scene, clearColor))
            return false;
        activePanelTransaction_ = PanelTransactionKind::None;
        marqueeDrag_.reset();
        pruneSelectedLocalLight(scene);
        orbit_.synchronize(scene.camera());
        return true;
    }

    bool EditorController::undo(EditorApp& app)
    {
        return undo(app.scene(), app.clearColor());
    }

    bool EditorController::redo(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        cancelGizmoDrag(scene, clearColor);
        if (!operations_.redo(scene, clearColor))
            return false;
        activePanelTransaction_ = PanelTransactionKind::None;
        marqueeDrag_.reset();
        pruneSelectedLocalLight(scene);
        orbit_.synchronize(scene.camera());
        return true;
    }

    bool EditorController::redo(EditorApp& app)
    {
        return redo(app.scene(), app.clearColor());
    }

    bool EditorController::jumpToHistory(Scene::Scene& scene, std::array<float, 4>& clearColor, size_t targetStepIndex)
    {
        cancelGizmoDrag(scene, clearColor);
        if (!operations_.jumpToHistory(scene, clearColor, targetStepIndex))
            return false;
        activePanelTransaction_ = PanelTransactionKind::None;
        marqueeDrag_.reset();
        pruneSelectedLocalLight(scene);
        orbit_.synchronize(scene.camera());
        return true;
    }

    bool EditorController::jumpToHistory(EditorApp& app, size_t targetStepIndex)
    {
        return jumpToHistory(app.scene(), app.clearColor(), targetStepIndex);
    }

    std::string EditorController::statusText() const
    {
        std::string text =
            operations_.currentFile().empty() ? "(unsaved)" : displayScenePath(operations_.currentFile());
        if (operations_.isDirty())
            text += " *";
        text += " | ";
        text += operations_.message();
        return text;
    }

    void EditorController::deleteSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        operations_.removeSelected(scene, clearColor);
        marqueeDrag_.reset();
    }

    void EditorController::deleteSelected(EditorApp& app)
    {
        deleteSelected(app.scene(), app.clearColor());
    }

    bool EditorController::snapSelectedToGround(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                float groundY)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        commitPanelTransactions(scene, clearColor);
        const auto updates = computeSnapToGround(scene, selectedEntities(), groundY);
        if (updates.empty())
            return false;
        const std::string msg = updates.size() == 1u
                                    ? "Snapped 1 object to ground"
                                    : fmt::format("Snapped {} objects to ground", updates.size());
        return operations_.applyTransforms(scene, clearColor, updates, msg);
    }

    bool EditorController::snapSelectedToGround(EditorApp& app, float groundY)
    {
        return snapSelectedToGround(app.scene(), app.clearColor(), groundY);
    }

    bool EditorController::alignSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                         AlignAxis axis, AlignMode mode, AlignReference reference)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        commitPanelTransactions(scene, clearColor);
        const auto updates = computeAlignEntities(scene, selectedEntities(), selected(), axis, mode, reference);
        if (updates.empty())
            return false;
        const char* axisLabel = axis == AlignAxis::X ? "X" : axis == AlignAxis::Y ? "Y" : "Z";
        const char* modeLabel = mode == AlignMode::Min ? "Min" : mode == AlignMode::Max ? "Max" : "Center";
        const std::string msg = fmt::format("Aligned {} objects along {} ({})", updates.size(), axisLabel, modeLabel);
        return operations_.applyTransforms(scene, clearColor, updates, msg);
    }

    bool EditorController::alignSelected(EditorApp& app, AlignAxis axis, AlignMode mode, AlignReference reference)
    {
        return alignSelected(app.scene(), app.clearColor(), axis, mode, reference);
    }

    bool EditorController::distributeSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                              AlignAxis axis)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        commitPanelTransactions(scene, clearColor);
        const auto updates = computeDistributeEntities(scene, selectedEntities(), axis);
        if (updates.empty())
            return false;
        const char* axisLabel = axis == AlignAxis::X ? "X" : axis == AlignAxis::Y ? "Y" : "Z";
        const std::string msg = fmt::format("Distributed {} objects along {}", updates.size(), axisLabel);
        return operations_.applyTransforms(scene, clearColor, updates, msg);
    }

    bool EditorController::distributeSelected(EditorApp& app, AlignAxis axis)
    {
        return distributeSelected(app.scene(), app.clearColor(), axis);
    }

    bool EditorController::setVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                                      bool visible)
    {
        commitPanelTransactions(scene, clearColor);
        return operations_.setVisible(scene, clearColor, id, visible);
    }

    bool EditorController::setVisible(EditorApp& app, Scene::EntityId id, bool visible)
    {
        return setVisible(app.scene(), app.clearColor(), id, visible);
    }

    bool EditorController::setSelectedVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool visible)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setSelectedVisible(scene, clearColor, visible);
    }

    bool EditorController::setSelectedVisible(EditorApp& app, bool visible)
    {
        return setSelectedVisible(app.scene(), app.clearColor(), visible);
    }

    bool EditorController::showAll(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.showAll(scene, clearColor);
    }

    bool EditorController::showAll(EditorApp& app)
    {
        return showAll(app.scene(), app.clearColor());
    }

    bool EditorController::renameEntity(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                                        std::string name)
    {
        const auto* entity = scene.find(id);
        if (!entity || entity->name == name)
            return false;
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        commitPanelTransactions(scene, clearColor);
        const auto previousSelection = operations_.selected();
        operations_.select(id);
        const bool renamed = operations_.rename(scene, clearColor, std::move(name));
        if (!renamed && previousSelection.valid() && scene.find(previousSelection))
            operations_.select(previousSelection);
        return renamed;
    }

    bool EditorController::renameEntity(EditorApp& app, Scene::EntityId id, std::string name)
    {
        return renameEntity(app.scene(), app.clearColor(), id, std::move(name));
    }

    bool EditorController::consumeRenameRequested() noexcept
    {
        if (!renameRequested_)
            return false;
        renameRequested_ = false;
        return true;
    }

    Scene::EntityId EditorController::createEmptyObject(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                        std::string name)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        commitPanelTransactions(scene, clearColor);
        const auto id = operations_.createEmpty(scene, clearColor, std::move(name));
        if (id.valid())
            selectedLocalLight_.reset();
        return id;
    }

    Scene::EntityId EditorController::createEmptyObject(EditorApp& app, std::string name)
    {
        return createEmptyObject(app.scene(), app.clearColor(), std::move(name));
    }

    bool EditorController::canReparentEntity(const Scene::Scene& scene, Scene::EntityId childId,
                                             Scene::EntityId newParentId) noexcept
    {
        if (!childId.valid())
            return false;
        const auto* child = scene.find(childId);
        if (!child)
            return false;
        if (!newParentId.valid())
            return child->parent.valid();
        if (childId == newParentId || child->parent == newParentId)
            return false;
        if (!scene.find(newParentId))
            return false;

        Scene::EntityId cursor = newParentId;
        const size_t maxDepth = scene.entities().size() + 1;
        for (size_t step = 0; cursor.valid() && step < maxDepth; ++step)
        {
            if (cursor == childId)
                return false;
            const auto* node = scene.find(cursor);
            cursor = node ? node->parent : Scene::EntityId{};
        }
        return true;
    }

    bool EditorController::setParent(Scene::Scene& scene, std::array<float, 4>& clearColor, Scene::EntityId id,
                                     Scene::EntityId parent)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setParent(scene, clearColor, id, parent);
    }

    bool EditorController::setParent(EditorApp& app, Scene::EntityId id, Scene::EntityId parent)
    {
        return setParent(app.scene(), app.clearColor(), id, parent);
    }

    bool EditorController::setEntityShading(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                            Render::ShadingMode shading)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setEntityShading(scene, clearColor, shading);
    }

    bool EditorController::setEntityShading(EditorApp& app, Render::ShadingMode shading)
    {
        return setEntityShading(app.scene(), app.clearColor(), shading);
    }

    bool EditorController::setSelectedShading(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                              Render::ShadingMode shading)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setSelectedShading(scene, clearColor, shading);
    }

    bool EditorController::setSelectedShading(EditorApp& app, Render::ShadingMode shading)
    {
        return setSelectedShading(app.scene(), app.clearColor(), shading);
    }

    bool EditorController::resetSelectedTransform(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                  bool resetPosition, bool resetRotation, bool resetScale)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.resetSelectedTransform(scene, clearColor, resetPosition, resetRotation, resetScale);
    }

    bool EditorController::resetSelectedTransform(EditorApp& app, bool resetPosition, bool resetRotation,
                                                  bool resetScale)
    {
        return resetSelectedTransform(app.scene(), app.clearColor(), resetPosition, resetRotation, resetScale);
    }

    bool EditorController::setMaterialOverride(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                               const Scene::MaterialOverride& overrideValue)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setMaterialOverride(scene, clearColor, overrideValue);
    }

    bool EditorController::setMaterialOverride(EditorApp& app, const Scene::MaterialOverride& overrideValue)
    {
        return setMaterialOverride(app.scene(), app.clearColor(), overrideValue);
    }

    bool EditorController::resetMaterialOverride(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                                 uint32_t materialSlot)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.resetMaterialOverride(scene, clearColor, materialSlot);
    }

    bool EditorController::resetMaterialOverride(EditorApp& app, uint32_t materialSlot)
    {
        return resetMaterialOverride(app.scene(), app.clearColor(), materialSlot);
    }

    bool EditorController::resetAllMaterialOverrides(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.resetAllMaterialOverrides(scene, clearColor);
    }

    bool EditorController::resetAllMaterialOverrides(EditorApp& app)
    {
        return resetAllMaterialOverrides(app.scene(), app.clearColor());
    }

    bool EditorController::setDisplay(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                      Render::DisplaySettings display)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setDisplay(scene, clearColor, display);
    }

    bool EditorController::setDisplay(EditorApp& app, Render::DisplaySettings display)
    {
        return setDisplay(app.scene(), app.clearColor(), display);
    }

    bool EditorController::setShadows(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                      Render::ShadowSettings shadows)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setShadows(scene, clearColor, shadows);
    }

    bool EditorController::setShadows(EditorApp& app, Render::ShadowSettings shadows)
    {
        return setShadows(app.scene(), app.clearColor(), shadows);
    }

    bool EditorController::setIblEnabled(Scene::Scene& scene, std::array<float, 4>& clearColor, bool enabled)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setIblEnabled(scene, clearColor, enabled);
    }

    bool EditorController::setIblEnabled(EditorApp& app, bool enabled)
    {
        return setIblEnabled(app.scene(), app.clearColor(), enabled);
    }

    bool EditorController::setFxaaEnabled(Scene::Scene& scene, std::array<float, 4>& clearColor, bool enabled)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setFxaaEnabled(scene, clearColor, enabled);
    }

    bool EditorController::setFxaaEnabled(EditorApp& app, bool enabled)
    {
        return setFxaaEnabled(app.scene(), app.clearColor(), enabled);
    }

    bool EditorController::setEnvironmentPath(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                              std::string_view path)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        return operations_.setEnvironmentPath(scene, clearColor, path);
    }

    bool EditorController::setEnvironmentPath(EditorApp& app, std::string_view path)
    {
        return setEnvironmentPath(app.scene(), app.clearColor(), path);
    }

    bool EditorController::setLighting(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                       Render::Lighting lighting)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        const bool ok = operations_.setLighting(scene, clearColor, std::move(lighting));
        pruneSelectedLocalLight(scene);
        return ok;
    }

    bool EditorController::setLighting(EditorApp& app, Render::Lighting lighting)
    {
        return setLighting(app.scene(), app.clearColor(), std::move(lighting));
    }

    bool EditorController::addLocalLight(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                         Render::LocalLightType type)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        auto lighting = scene.lighting();
        if (lighting.localLights.size() >= Render::MAX_LOCAL_LIGHTS)
            return false;
        Render::LocalLight light;
        light.type = type;
        lighting.localLights.push_back(light);
        return operations_.setLighting(scene, clearColor, std::move(lighting));
    }

    bool EditorController::addLocalLight(EditorApp& app, Render::LocalLightType type)
    {
        return addLocalLight(app.scene(), app.clearColor(), type);
    }

    bool EditorController::removeLocalLight(Scene::Scene& scene, std::array<float, 4>& clearColor, size_t index)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        auto lighting = scene.lighting();
        if (index >= lighting.localLights.size())
            return false;
        lighting.localLights.erase(lighting.localLights.begin() + static_cast<ptrdiff_t>(index));
        const bool ok = operations_.setLighting(scene, clearColor, std::move(lighting));
        if (ok && selectedLocalLight_)
        {
            if (*selectedLocalLight_ == index)
                selectedLocalLight_.reset();
            else if (*selectedLocalLight_ > index)
                --(*selectedLocalLight_);
        }
        return ok;
    }

    bool EditorController::removeLocalLight(EditorApp& app, size_t index)
    {
        return removeLocalLight(app.scene(), app.clearColor(), index);
    }

    Scene::EntityId EditorController::duplicateSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        marqueeDrag_.reset();
        const auto id = operations_.duplicateSelected(scene, clearColor);
        if (id.valid())
            selectedLocalLight_.reset();
        return id;
    }

    Scene::EntityId EditorController::duplicateSelected(EditorApp& app)
    {
        return duplicateSelected(app.scene(), app.clearColor());
    }

    void EditorController::clear(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        operations_.clear(scene, clearColor);
        selectedLocalLight_.reset();
        marqueeDrag_.reset();
    }

    void EditorController::clear(EditorApp& app)
    {
        clear(app.scene(), app.clearColor());
    }

    bool EditorController::beginPanelTransaction(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                 PanelTransactionKind kind, std::string label)
    {
        if (kind == PanelTransactionKind::None)
            return false;
        if (activePanelTransaction_ != PanelTransactionKind::None && activePanelTransaction_ != kind)
            commitPanelTransactions(scene, clearColor);
        if (!operations_.inTransaction())
        {
            if (label.empty())
            {
                switch (kind)
                {
                    case PanelTransactionKind::Entity: label = "Edit object"; break;
                    case PanelTransactionKind::Material: label = "Edit material"; break;
                    case PanelTransactionKind::Lighting: label = "Edit lighting"; break;
                    case PanelTransactionKind::Shadows: label = "Edit shadows"; break;
                    case PanelTransactionKind::Display: label = "Edit display"; break;
                    case PanelTransactionKind::Background: label = "Edit background"; break;
                    case PanelTransactionKind::None: break;
                }
            }
            operations_.beginTransaction(scene, clearColor, std::move(label));
            activePanelTransaction_ = operations_.inTransaction() ? kind : PanelTransactionKind::None;
        }
        return activePanelTransaction_ == kind;
    }

    bool EditorController::beginPanelTransaction(EditorApp& app, PanelTransactionKind kind, std::string label)
    {
        return beginPanelTransaction(app.scene(), app.clearColor(), kind, std::move(label));
    }

    void EditorController::commitPanelTransactions(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        if (activePanelTransaction_ == PanelTransactionKind::None)
            return;
        activePanelTransaction_ = PanelTransactionKind::None;
        operations_.commitTransaction(scene, clearColor);
    }

    void EditorController::commitPanelTransactions(EditorApp& app)
    {
        commitPanelTransactions(app.scene(), app.clearColor());
    }

    void EditorController::cancelPanelTransactions(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        if (activePanelTransaction_ == PanelTransactionKind::None)
            return;
        activePanelTransaction_ = PanelTransactionKind::None;
        operations_.cancelTransaction(scene, clearColor);
    }

    void EditorController::cancelPanelTransactions(EditorApp& app)
    {
        cancelPanelTransactions(app.scene(), app.clearColor());
    }

    void EditorController::syncPanelTransactionState() noexcept
    {
        if (!operations_.inTransaction())
            activePanelTransaction_ = PanelTransactionKind::None;
    }

    void EditorController::executePendingAction(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        switch (pendingAction_)
        {
            case PendingAction::Open:
                beginOpen();
                if (pendingOpenPath_)
                    operationPath(*pendingOpenPath_);
                break;
            case PendingAction::Clear:
                clear(scene, clearColor);
                break;
            case PendingAction::New:
                operations_.newDocument(scene, clearColor);
                operationPath("");
                selectedLocalLight_.reset();
                marqueeDrag_.reset();
                resetCamera(scene);
                cameraBookmarks_.setActiveSceneKey(CameraBookmarkManager::UNSAVED_SCENE_KEY);
                break;
            case PendingAction::Exit:
                exitRequested_ = true;
                break;
            case PendingAction::SwitchProject:
                // 实际的 AssetSource 换绑由 EditorApp 重载的调用方完成；纯 CPU 路径仅记录挂起完成。
                break;
            case PendingAction::NewProject:
                beginNewProject();
                break;
            case PendingAction::None:
                break;
        }
    }

    bool EditorController::settleForDirtyCheck(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        if (operations_.inTransaction())
        {
            gizmoDrag_ = {};
            lightGizmoDragging_ = false;
            lightGizmoIndex_ = 0;
            hoveredGizmoAxis_ = GizmoAxis::None;
            activePanelTransaction_ = PanelTransactionKind::None;
            operations_.commitTransaction(scene, clearColor);
        }
        return operations_.isDirty();
    }

    bool EditorController::deferOpen(Scene::Scene& scene, std::array<float, 4>& clearColor, const std::string& path)
    {
        if (!settleForDirtyCheck(scene, clearColor) || discardedOpenRevision_ == operations_.currentRevision())
            return false;
        cancelFileAction();
        pendingAction_ = PendingAction::Open;
        pendingSaveAs_ = false;
        pendingOpenPath_ = path;
        return true;
    }

    std::vector<char> EditorController::pathBuffer(std::string_view path)
    {
        std::vector<char> buffer(std::max(size_t{1024}, path.size() + 1), '\0');
        std::copy(path.begin(), path.end(), buffer.begin());
        return buffer;
    }

    std::string_view EditorController::creationPath(bool useObj)
    {
        return useObj ? "models/utah_teapot/utah_teapot.obj" : "models/avocado/glTF/Avocado.gltf";
    }

    Scene::Transform EditorController::initialTransform(bool useObj)
    {
        return Scene::Transform({0, useObj ? 0.0f : -0.78f, 0}, {1, 0, 0, 0}, glm::vec3(useObj ? 0.075f : 24.0f));
    }
}  // namespace Incubator::Editor
