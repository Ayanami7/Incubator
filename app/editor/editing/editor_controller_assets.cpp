#include "app/editor/editing/editor_controller.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <utility>

#include "app/editor/assets/editor_primitives.h"
#include "app/editor/assets/editor_script_creation.h"
#include "app/editor/editor_app.h"
#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/path/path.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_importer.h"
#include "runtime/resource/resource_manager.h"

namespace Incubator::Editor
{
    bool EditorController::browseDirectory(std::string_view path)
    {
        return browseDirectory(path, nullptr);
    }

    bool EditorController::browseDirectory(std::string_view path, const Resource::AssetSource* source)
    {
        try
        {
            auto entries = source ? source->listDirectory(path) : Resource::ResourceManager::instance().listDirectory(path);
            if (assetDirectory_ != path)
            {
                assetDirectory_ = path;
                focusedAssetPath_.clear();
            }
            assetEntries_ = std::move(entries);
            assetError_.clear();
            return true;
        }
        catch (const Error::Exception& error)
        {
            assetEntries_.clear();
            assetError_ = "Cannot browse '" + std::string(path) + "': " + error.message();
            Log::Registry::get("editor").error("{}", assetError_);
            return false;
        }
    }

    bool EditorController::parentDirectory()
    {
        const auto slash = assetDirectory_.find_last_of('/');
        return browseDirectory(slash == std::string::npos ? std::string{} : assetDirectory_.substr(0, slash));
    }

    bool EditorController::canLocateAsset(const Resource::AssetSource& source, std::string_view path) const
    {
        if (path.empty())
            return false;
        try
        {
            return source.exists(path);
        }
        catch (const Error::Exception&)
        {
            return false;
        }
    }

    bool EditorController::locateAsset(const Resource::AssetSource& source, std::string_view path)
    {
        if (!canLocateAsset(source, path))
            return false;
        auto key = Resource::canonicalizeResourceKey(path);
        const auto slash = key.find_last_of('/');
        const std::string_view directory = slash == std::string::npos ? std::string_view{}
                                                                    : std::string_view(key).substr(0, slash);
        if (!browseDirectory(directory, &source))
            return false;
        focusedAssetPath_ = std::move(key);
        return true;
    }

    const std::vector<std::string>& EditorController::hdriAssets(const Resource::AssetSource& source)
    {
        if (!hdriAssets_)
            refreshHdriAssets(source);
        return *hdriAssets_;
    }

    void EditorController::refreshHdriAssets(const Resource::AssetSource& source)
    {
        std::vector<std::string> paths;
        std::vector<std::string> directories(1);
        while (!directories.empty())
        {
            auto directory = std::move(directories.back());
            directories.pop_back();
            try
            {
                for (auto& entry : source.listDirectory(directory))
                {
                    if (entry.kind == Resource::AssetKind::Directory)
                        directories.push_back(std::move(entry.path));
                    else if (Path::hasExtension(entry.path, "hdr"))
                        paths.push_back(std::move(entry.path));
                }
            }
            catch (const Error::Exception& error)
            {
                Log::Registry::get("editor").warn("Cannot scan HDRI directory '{}': {}", directory, error.message());
            }
        }
        std::ranges::sort(paths);
        hdriAssets_ = std::move(paths);
    }

    std::optional<std::string> EditorController::importExternalModel(Resource::AssetSource& assetSource,
                                                                    const std::filesystem::path& externalPath)
    {
        Resource::ImportedModelResult imported;
        try
        {
            imported = Resource::importExternalModel(assetSource, externalPath,
                                                      {assetDirectory_.empty() ? "models" : assetDirectory_});
        }
        catch (const Error::Exception& error)
        {
            operations_.setStatus(fmt::format("Cannot import '{}': {}", Utils::Utf8::toUtf8String(externalPath),
                                               error.message()), true);
            return std::nullopt;
        }
        if (browseDirectory(imported.targetDirectory, &assetSource))
            focusedAssetPath_ = imported.virtualPath;
        operations_.setStatus("Imported: " + imported.virtualPath, NoticeLevel::Success);
        return std::move(imported.virtualPath);
    }

    std::optional<std::string> EditorController::importExternalModel(EditorApp& app,
                                                                    const std::filesystem::path& externalPath)
    {
        return importExternalModel(app.assetSource(), externalPath);
    }

    std::optional<std::string> EditorController::createScript(Resource::AssetSource& assetSource,
                                                              std::string_view rawName, std::string* outError)
    {
        if (outError)
            outError->clear();
        if (!projectRoot_)
        {
            const std::string msg = "Open or create a project before creating a script.";
            if (outError)
                *outError = msg;
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return std::nullopt;
        }

        std::string virtualPath;
        try
        {
            virtualPath = createProjectScript(assetSource, rawName);
        }
        catch (const Error::Exception& error)
        {
            if (outError)
                *outError = error.message();
            operations_.setStatus(error.message(), true);
            Log::Registry::get("editor").error("{}", error.message());
            return std::nullopt;
        }

        if (browseDirectory(DEFAULT_SCRIPT_DIRECTORY, &assetSource))
        {
            focusedAssetPath_ = virtualPath;
            operations_.setStatus("Created script: " + virtualPath, NoticeLevel::Success);
        }
        else
        {
            const std::string warning = fmt::format(
                "Created script '{}', but failed to refresh assets: {}", virtualPath, assetError_);
            if (outError)
                *outError = warning;
            operations_.setStatus(warning, NoticeLevel::Warning);
            Log::Registry::get("editor").warn("{}", warning);
        }
        return virtualPath;
    }

    std::optional<std::string> EditorController::createScript(EditorApp& app, std::string_view rawName,
                                                              std::string* outError)
    {
        return createScript(app.assetSource(), rawName, outError);
    }

    void EditorController::setExternalLauncher(LaunchProcessFn launcher, ExternalToolPaths toolPaths,
                                               FileExistsFn fileExists)
    {
        externalLauncher_ = std::move(launcher);
        externalToolPaths_ = std::move(toolPaths);
        externalFileExists_ = std::move(fileExists);
    }

    bool EditorController::openScript(const Resource::AssetSource& assetSource, std::string_view virtualPath,
                                      std::optional<uint32_t> line, std::string* outError)
    {
        if (outError)
            outError->clear();
        if (!projectRoot_)
        {
            const std::string msg = "Open or create a project before opening a script.";
            if (outError)
                *outError = msg;
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return false;
        }
        try
        {
            std::string normalized;
            const auto scriptAbs = resolveExistingProjectScript(assetSource, virtualPath, &normalized);
            const auto env = externalToolPaths_.value_or(defaultExternalToolPaths());
            const auto existsFn = externalFileExists_ ? externalFileExists_ : FileExistsFn(defaultRegularFileExists);
            const auto request = buildOpenScriptRequest(scriptAbs, line, env, existsFn);
            const auto launch = externalLauncher_ ? externalLauncher_ : LaunchProcessFn(launchExternalProcess);
            std::string launchError;
            if (!launch(request, launchError))
            {
                const std::string msg =
                    launchError.empty() ? fmt::format("Failed to open script '{}'.", request.displayPath) : launchError;
                if (outError)
                    *outError = msg;
                operations_.setStatus(msg, true);
                Log::Registry::get("editor").error("{}", msg);
                return false;
            }
            if (!request.notice.empty())
                operations_.setStatus(request.notice, NoticeLevel::Warning);
            else if (line && *line > 0)
                operations_.setStatus(fmt::format("Opened {}:{}", normalized, *line), NoticeLevel::Info);
            else
                operations_.setStatus(fmt::format("Opened {}", normalized), NoticeLevel::Info);
            return true;
        }
        catch (const Error::Exception& error)
        {
            if (outError)
                *outError = error.message();
            operations_.setStatus(error.message(), true);
            Log::Registry::get("editor").error("{}", error.message());
            return false;
        }
    }

    bool EditorController::openScript(EditorApp& app, std::string_view virtualPath,
                                      std::optional<uint32_t> line, std::string* outError)
    {
        return openScript(app.assetSource(), virtualPath, line, outError);
    }

    bool EditorController::revealScript(const Resource::AssetSource& assetSource, std::string_view virtualPath,
                                        std::string* outError)
    {
        if (outError)
            outError->clear();
        if (!projectRoot_)
        {
            const std::string msg = "Open or create a project before revealing a script.";
            if (outError)
                *outError = msg;
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return false;
        }
        try
        {
            std::string normalized;
            const auto scriptAbs = resolveExistingProjectScript(assetSource, virtualPath, &normalized);
            const auto env = externalToolPaths_.value_or(defaultExternalToolPaths());
            const auto existsFn = externalFileExists_ ? externalFileExists_ : FileExistsFn(defaultRegularFileExists);
            const auto request = buildRevealScriptRequest(scriptAbs, env, existsFn);
            const auto launch = externalLauncher_ ? externalLauncher_ : LaunchProcessFn(launchExternalProcess);
            std::string launchError;
            if (!launch(request, launchError))
            {
                const std::string msg = launchError.empty()
                                            ? fmt::format("Failed to reveal script '{}'.", request.displayPath)
                                            : launchError;
                if (outError)
                    *outError = msg;
                operations_.setStatus(msg, true);
                Log::Registry::get("editor").error("{}", msg);
                return false;
            }
            operations_.setStatus(fmt::format("Revealed {}", normalized), NoticeLevel::Info);
            return true;
        }
        catch (const Error::Exception& error)
        {
            if (outError)
                *outError = error.message();
            operations_.setStatus(error.message(), true);
            Log::Registry::get("editor").error("{}", error.message());
            return false;
        }
    }

    bool EditorController::revealScript(EditorApp& app, std::string_view virtualPath, std::string* outError)
    {
        return revealScript(app.assetSource(), virtualPath, outError);
    }

    bool EditorController::openProjectInVsCode(std::string* outError)
    {
        if (outError)
            outError->clear();
        if (!projectRoot_)
        {
            const std::string msg = "No active project to open in VS Code.";
            if (outError)
                *outError = msg;
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return false;
        }
        try
        {
            const auto env = externalToolPaths_.value_or(defaultExternalToolPaths());
            const auto existsFn = externalFileExists_ ? externalFileExists_ : FileExistsFn(defaultRegularFileExists);
            const auto request = buildOpenProjectRequest(*projectRoot_, env, existsFn);
            const auto launch = externalLauncher_ ? externalLauncher_ : LaunchProcessFn(launchExternalProcess);
            std::string launchError;
            if (!launch(request, launchError))
            {
                const std::string msg = launchError.empty()
                                            ? fmt::format("Failed to open project '{}' in VS Code.", request.displayPath)
                                            : launchError;
                if (outError)
                    *outError = msg;
                operations_.setStatus(msg, true);
                Log::Registry::get("editor").error("{}", msg);
                return false;
            }
            operations_.setStatus(fmt::format("Opened project in VS Code: {}", request.displayPath), NoticeLevel::Info);
            return true;
        }
        catch (const Error::Exception& error)
        {
            if (outError)
                *outError = error.message();
            operations_.setStatus(error.message(), true);
            Log::Registry::get("editor").error("{}", error.message());
            return false;
        }
    }

    ScriptSyntaxCheckResult EditorController::checkScriptSyntax(const Resource::AssetSource& assetSource,
                                                                std::string_view virtualPath)
    {
        if (!projectRoot_)
        {
            const std::string msg = "Open or create a project before checking script syntax.";
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return {false, std::string(virtualPath), std::nullopt, msg};
        }
        auto result = checkProjectScriptSyntax(assetSource, virtualPath);
        if (result.ok)
        {
            operations_.setStatus(fmt::format("Syntax OK: {}", result.virtualPath), NoticeLevel::Success);
        }
        else
        {
            operations_.setStatus(fmt::format("Syntax error in {}: {}", result.virtualPath, result.error), true);
            Log::Registry::get("Script").error("Syntax check failed for '{}': {}", result.virtualPath, result.error);
        }
        return result;
    }

    ScriptSyntaxCheckResult EditorController::checkScriptSyntax(EditorApp& app, std::string_view virtualPath)
    {
        return checkScriptSyntax(app.assetSource(), virtualPath);
    }

    std::optional<LuaDefinitionsResult> EditorController::generateLuaApiDefinitions(FileIO::FileIO& fileIO,
                                                                                    bool confirmOverwrite)
    {
        if (!projectRoot_)
        {
            const std::string msg = "Open or create a project before generating Lua API definitions.";
            operations_.setStatus(msg, true);
            Log::Registry::get("editor").error("{}", msg);
            return std::nullopt;
        }
        try
        {
            const auto sourcePath = luaDefinitionsSourcePath_.value_or(deployedLuaDefinitionsPath());
            auto result = exportLuaApiDefinitions(fileIO, *projectRoot_, sourcePath, confirmOverwrite);
            if (result.status == LuaDefinitionsStatus::Created || result.status == LuaDefinitionsStatus::Updated)
                operations_.setStatus(result.message, NoticeLevel::Success);
            else if (result.status == LuaDefinitionsStatus::UpToDate)
                operations_.setStatus(result.message, NoticeLevel::Info);
            return result;
        }
        catch (const Error::Exception& error)
        {
            operations_.setStatus(error.message(), true);
            Log::Registry::get("editor").error("{}", error.message());
            return std::nullopt;
        }
    }

    std::optional<LuaDefinitionsResult> EditorController::generateLuaApiDefinitions(EditorApp& app,
                                                                                    bool confirmOverwrite)
    {
        return generateLuaApiDefinitions(app.fileIO(), confirmOverwrite);
    }

    bool EditorController::reloadAsset(Scene::Scene& scene, std::string_view virtualPath)
    {
        return operations_.reloadModel(scene, virtualPath).has_value();
    }

    bool EditorController::reloadAsset(EditorApp& app, std::string_view virtualPath)
    {
        const auto result = operations_.reloadModel(app.scene(), virtualPath);
        if (!result)
            return false;
        app.thumbnails().invalidate(virtualPath, result->affectedTexturePaths);
        return true;
    }

    AssetThumbnailPreview EditorController::assetThumbnail(EditorApp& app, const Resource::AssetEntry& entry)
    {
        if (entry.kind != Resource::AssetKind::Texture && entry.kind != Resource::AssetKind::Model)
            return {};
        return app.thumbnails().request(entry.path, [&]() -> std::optional<AssetThumbnailImage> {
            try
            {
                if (entry.kind == Resource::AssetKind::Texture)
                    return makeTextureThumbnail(app.renderer(), entry.path);
                return makeModelThumbnail(app.renderer(), *operations_.thumbnailModel(entry.path));
            }
            catch (const Model::LoadError&)
            {
                // 模型加载边界已记录诊断。
                return std::nullopt;
            }
            catch (const Error::Exception& error)
            {
                Log::Registry::get("editor").warn("Cannot generate thumbnail for '{}': {}", entry.path,
                                                  error.message());
                return std::nullopt;
            }
        });
    }

    void EditorController::refreshSceneFiles(FileIO::FileIO& fileIO)
    {
        sceneFiles_.clear();
        if (projectRoot_)
        {
            const std::filesystem::path scenesRoot = (*projectRoot_ / "scenes").lexically_normal();
            try
            {
                if (!fileIO.directoryExists(scenesRoot))
                    return;
                std::vector<std::filesystem::path> pendingDirs{scenesRoot};
                while (!pendingDirs.empty())
                {
                    const auto currentDir = std::move(pendingDirs.back());
                    pendingDirs.pop_back();
                    for (const auto& entry : fileIO.listDirectory(currentDir))
                    {
                        if (!Utils::Utf8::isValid(entry.name))
                            continue;
                        const auto entryPath = currentDir / Utils::Utf8::toFsPath(entry.name);
                        if (entry.directory)
                        {
                            if (!entry.reparsePoint)
                                pendingDirs.push_back(entryPath);
                            continue;
                        }
                        std::string ext = Utils::Utf8::toUtf8String(entryPath.extension());
                        std::transform(ext.begin(), ext.end(), ext.begin(),
                                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        if (ext != ".json")
                            continue;
                        const auto rel = entryPath.lexically_relative(*projectRoot_);
                        if (rel.empty() || *rel.begin() == "..")
                            continue;
                        std::string normalized = Utils::Utf8::toUtf8String(rel);
                        std::replace(normalized.begin(), normalized.end(), '\\', '/');
                        sceneFiles_.push_back(std::move(normalized));
                    }
                }
            }
            catch (...)
            {
                // 静默容错：目录不存在或枚举失败时不改写 operations_.message() / messageError()。
            }
            std::sort(sceneFiles_.begin(), sceneFiles_.end());
            sceneFiles_.erase(std::unique(sceneFiles_.begin(), sceneFiles_.end()), sceneFiles_.end());
            return;
        }
        std::vector<std::string> scanDirs;
        scanDirs.emplace_back("assets/scenes");
        if (!operations_.currentFile().empty() && Utils::Utf8::isValid(operations_.currentFile()))
        {
            const std::filesystem::path currentParent =
                Utils::Utf8::toFsPath(operations_.currentFile()).parent_path();
            if (!currentParent.empty() && !currentParent.is_absolute())
            {
                std::string parentStr = Utils::Utf8::toUtf8String(currentParent);
                std::replace(parentStr.begin(), parentStr.end(), '\\', '/');
                if (parentStr != "assets/scenes")
                    scanDirs.push_back(std::move(parentStr));
            }
        }

        for (const auto& dir : scanDirs)
        {
            try
            {
                const std::filesystem::path dirPath = Utils::Utf8::toFsPath(dir);
                if (!fileIO.directoryExists(dirPath))
                    continue;
                for (const auto& entry : fileIO.listDirectory(dirPath))
                {
                    if (entry.directory || !Utils::Utf8::isValid(entry.name))
                        continue;
                    const std::filesystem::path entryPath = Utils::Utf8::toFsPath(entry.name);
                    std::string ext = Utils::Utf8::toUtf8String(entryPath.extension());
                    std::transform(ext.begin(), ext.end(), ext.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (ext != ".json")
                        continue;
                    std::string normalized = Utils::Utf8::toUtf8String(dirPath / entryPath);
                    std::replace(normalized.begin(), normalized.end(), '\\', '/');
                    sceneFiles_.push_back(std::move(normalized));
                }
            }
            catch (...)
            {
                // 静默容错：目录不存在或枚举失败时不改写 operations_.message() / messageError()。
            }
        }
        std::sort(sceneFiles_.begin(), sceneFiles_.end());
        sceneFiles_.erase(std::unique(sceneFiles_.begin(), sceneFiles_.end()), sceneFiles_.end());
    }

    Scene::EntityId EditorController::createPrimitive(EditorApp& app, PrimitiveKind kind)
    {
        cancelGizmoDrag(app.scene(), app.clearColor());
        commitPanelTransactions(app);
        std::string virtualPath;
        try
        {
            virtualPath =
                ensureProjectPrimitiveAsset(app.engineAssetSource().root(), app.assetSource().root(), kind);
        }
        catch (const Error::Exception& error)
        {
            operations_.setStatus(error.message(), true);
            Log::Registry::get("editor").error("{}", error.message());
            return {};
        }
        const auto& spec = primitiveSpec(kind);
        if (!operations_.addPrimitiveModel(app.scene(), app.clearColor(), virtualPath, spec.displayName))
            return {};
        if (assetDirectory_.empty() || assetDirectory_ == "primitives")
            browseDirectory(assetDirectory_, &app.assetSource());
        return operations_.selected();
    }

    void EditorController::refreshSceneFiles(EditorApp& app)
    {
        refreshSceneFiles(app.fileIO());
    }

}  // namespace Incubator::Editor
