#include "app/editor/editing/editor_controller.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <utility>

#include "app/editor/editor_app.h"
#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/model/prepared_model.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_importer.h"
#include "runtime/resource/resource_manager.h"

namespace Incubator::Editor
{
    void EditorController::initialize(EditorApp& app, std::string_view path)
    {
        operations_.initialize(app.renderer());
        loadRecentScenes(&app.fileIO());
        if (!path.empty())
            load(app, path, true);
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
        return createEntity(app.scene(), app.clearColor());
    }

    bool EditorController::addModel(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string_view path,
                                    const Scene::Transform& transform)
    {
        auto mutableColor = clearColor;
        cancelGizmoDrag(scene, mutableColor);
        return operations_.addModel(scene, clearColor, path, transform);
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
        if (!operations_.save(*fileIO, scene, clearColor, path))
            return false;
        recordRecentScene(operations_.currentFile().empty() ? path : operations_.currentFile());
        saveRecentScenes(fileIO);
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
        auto rebuilt = operations_.load(*fileIO, path, rethrow);
        if (!rebuilt)
            return false;
        scene = std::move(rebuilt->scene);
        clearColor = rebuilt->clearColor;
        cancelInteraction(*scene, clearColor, false, true);
        cancelPendingAction();
        orbit_.synchronize(scene->camera());
        scenePath_ = pathBuffer(path);
        recordRecentScene(operations_.currentFile().empty() ? path : operations_.currentFile());
        saveRecentScenes(fileIO);
        return true;
    }

    bool EditorController::load(EditorApp& app, std::string_view path, bool rethrow)
    {
        auto rebuilt = operations_.load(app.fileIO(), path, rethrow);
        if (!rebuilt)
            return false;
        app.setScene(std::move(rebuilt->scene));
        app.clearColor() = rebuilt->clearColor;
        cancelInteraction(app);
        cancelPendingAction();
        orbit_.synchronize(app.scene().camera());
        scenePath_ = pathBuffer(path);
        recordRecentScene(operations_.currentFile().empty() ? path : operations_.currentFile());
        saveRecentScenes(&app.fileIO());
        return true;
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

    void EditorController::loadRecentScenes(FileIO::FileIO* fileIO, std::string_view storagePath)
    {
        if (!fileIO || storagePath.empty())
            return;
        try
        {
            const auto fsPath = Utils::Utf8::toFsPath(storagePath);
            if (!fileIO->exists(fsPath))
                return;
            auto handle = fileIO->open(fsPath, FileIO::OpenMode::Read, FileIO::ShareMode::Read);
            if (!handle)
                return;
            const uint64_t fileSize = handle->size();
            if (fileSize == 0 || fileSize > 65536u)
                return;
            std::string content(static_cast<size_t>(fileSize), '\0');
            const size_t bytesRead = handle->read(
                std::span<uint8_t>(reinterpret_cast<uint8_t*>(content.data()), content.size()));
            content.resize(bytesRead);
            std::vector<std::string> lines;
            size_t start = 0;
            while (start <= content.size())
            {
                const size_t end = content.find('\n', start);
                std::string_view line = end == std::string::npos
                                            ? std::string_view(content).substr(start)
                                            : std::string_view(content).substr(start, end - start);
                if (!line.empty() && line.back() == '\r')
                    line.remove_suffix(1);
                if (!line.empty())
                    lines.emplace_back(line);
                if (end == std::string::npos)
                    break;
                start = end + 1;
            }
            recentScenes_.clear();
            for (auto it = lines.rbegin(); it != lines.rend(); ++it)
                recordRecentScene(*it);
        }
        catch (...)
        {
            // 偏好文件读取失败不影响主会话启动。
        }
    }

    void EditorController::saveRecentScenes(FileIO::FileIO* fileIO, std::string_view storagePath) const
    {
        if (!fileIO || storagePath.empty() || recentScenes_.empty())
            return;
        try
        {
            std::string content;
            for (const auto& entry : recentScenes_)
            {
                content += entry;
                content.push_back('\n');
            }
            const auto mode = static_cast<FileIO::OpenMode>(static_cast<uint8_t>(FileIO::OpenMode::Write) |
                                                            static_cast<uint8_t>(FileIO::OpenMode::Create) |
                                                            static_cast<uint8_t>(FileIO::OpenMode::Truncate));
            auto handle = fileIO->open(Utils::Utf8::toFsPath(storagePath), mode, FileIO::ShareMode::Exclusive);
            if (handle)
                handle->write(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()),
                                                       content.size()));
        }
        catch (...)
        {
            // 偏好文件写入失败不影响场景保存或加载结果。
        }
    }

    void EditorController::requestOpenPath(EditorApp& app, std::string_view path)
    {
        if (path.empty())
            return;
        cancelFileAction();
        if (!deferOpen(app.scene(), app.clearColor(), std::string(path)))
            load(app, path);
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
        if (resolveUnsavedSave(app.scene(), app.clearColor(), &app.fileIO()))
        {
            clearExitRequested();
            app.requestExit();
            return true;
        }
        if (resumeOpen && fileAction_ == FileAction::Open)
            confirmFileAction(app);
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
        if (discardPendingAction(app.scene(), app.clearColor()))
        {
            clearExitRequested();
            app.requestExit();
            return true;
        }
        if (resumeOpen && fileAction_ == FileAction::Open)
            confirmFileAction(app);
        return false;
    }

    void EditorController::cancelPendingAction() noexcept
    {
        pendingAction_ = PendingAction::None;
        pendingSaveAs_ = false;
        pendingOpenPath_.reset();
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
            if (deferOpen(*scene, clearColor, path) || !load(scene, clearColor, fileIO, path))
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
            if (deferOpen(app.scene(), app.clearColor(), path) || !load(app, path))
                return false;
            cancelFileAction();
            return true;
        }
        const bool resumeOpen = pendingSaveAs_ && pendingAction_ == PendingAction::Open && pendingOpenPath_.has_value();
        if (!confirmFileAction(app.scene(), app.clearColor(), &app.fileIO()))
            return false;
        if (exitRequested_)
        {
            clearExitRequested();
            app.requestExit();
        }
        return !resumeOpen || confirmFileAction(app);
    }

    bool EditorController::undo(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        cancelGizmoDrag(scene, clearColor);
        if (!operations_.undo(scene, clearColor))
            return false;
        activePanelTransaction_ = PanelTransactionKind::None;
        marqueeDrag_.reset();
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
        orbit_.synchronize(scene.camera());
        return true;
    }

    bool EditorController::redo(EditorApp& app)
    {
        return redo(app.scene(), app.clearColor());
    }

    std::string EditorController::statusText() const
    {
        std::string text = operations_.currentFile().empty() ? "(unsaved)" : operations_.currentFile();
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

    bool EditorController::setSelectedVisible(EditorApp& app, bool visible)
    {
        cancelGizmoDrag(app.scene(), app.clearColor());
        commitPanelTransactions(app);
        return operations_.setSelectedVisible(app.scene(), app.clearColor(), visible);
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
        return operations_.setLighting(scene, clearColor, std::move(lighting));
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
        return operations_.setLighting(scene, clearColor, std::move(lighting));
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
        return operations_.duplicateSelected(scene, clearColor);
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
        marqueeDrag_.reset();
    }

    void EditorController::clear(EditorApp& app)
    {
        clear(app.scene(), app.clearColor());
    }

    bool EditorController::beginPanelTransaction(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                 PanelTransactionKind kind)
    {
        if (kind == PanelTransactionKind::None)
            return false;
        if (activePanelTransaction_ != PanelTransactionKind::None && activePanelTransaction_ != kind)
            commitPanelTransactions(scene, clearColor);
        if (!operations_.inTransaction())
        {
            operations_.beginTransaction(scene, clearColor);
            activePanelTransaction_ = operations_.inTransaction() ? kind : PanelTransactionKind::None;
        }
        return activePanelTransaction_ == kind;
    }

    bool EditorController::beginPanelTransaction(EditorApp& app, PanelTransactionKind kind)
    {
        return beginPanelTransaction(app.scene(), app.clearColor(), kind);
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
                marqueeDrag_.reset();
                resetCamera(scene);
                break;
            case PendingAction::Exit:
                exitRequested_ = true;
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
