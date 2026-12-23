#include "app/editor/editing/editor_operations.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <unordered_map>
#include <utility>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/model/prepared_model.h"
#include "runtime/scene/scene_file.h"
#include "runtime/scene/scene_rebuild.h"

namespace Incubator::Editor
{
    namespace
    {
        bool sameTransform(const Scene::Transform& a, const Scene::Transform& b) noexcept
        {
            return a.position() == b.position() && a.rotation() == b.rotation() && a.scale() == b.scale();
        }

        bool sameMaterialOverrides(std::span<const Scene::EntityMaterialOverride> a,
                                   std::span<const Scene::EntityMaterialOverride> b) noexcept
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (a[i].value != b[i].value)
                    return false;
            }
            return true;
        }

        bool sameEntity(const Scene::EntitySnapshot& a, const Scene::EntityView& b) noexcept
        {
            return a.id == b.id && a.parent == b.parent && a.name == b.name && a.visible == b.visible &&
                   a.model == b.model && a.light == b.light && a.camera == b.camera && a.script == b.script &&
                   sameTransform(a.transform, b.transform) &&
                   sameMaterialOverrides(a.materialOverrides, b.materialOverrides);
        }

        bool sameSnapshotState(std::span<const Scene::EntitySnapshot> beforeEntities,
                               const Render::Lighting& beforeLighting,
                               const Render::DisplaySettings& beforeDisplay,
                               const Render::ShadowSettings& beforeShadows, bool beforeIblEnabled,
                               bool beforeFxaaEnabled, std::string_view beforeEnvironmentPath,
                               const std::array<float, 4>& beforeClearColor, const Scene::Scene& scene,
                               const std::array<float, 4>& clearColor)
        {
            if (!(beforeLighting == scene.lighting()) || !(beforeDisplay == scene.display()) ||
                !(beforeShadows == scene.shadows()) || beforeIblEnabled != scene.iblEnabled() ||
                beforeFxaaEnabled != scene.fxaaEnabled() || beforeEnvironmentPath != scene.environmentPath() ||
                beforeClearColor != clearColor)
                return false;
            if (beforeEntities.size() != scene.entityCount())
                return false;
            for (size_t i = 0; i < beforeEntities.size(); ++i)
            {
                if (!sameEntity(beforeEntities[i], scene.entityAt(i)))
                    return false;
            }
            return true;
        }
    }  // namespace

    EditorOperations::HistorySnapshot EditorOperations::captureSnapshot(const Scene::Scene& scene,
                                                                        const std::array<float, 4>& clearColor,
                                                                        uint64_t revision, std::string label) const
    {
        return {scene.snapshotOwner(),
                scene.captureEntities(),
                scene.lighting(),
                scene.display(),
                scene.shadows(),
                scene.iblEnabled(),
                scene.fxaaEnabled(),
                scene.environmentPath(),
                clearColor,
                selection_,
                revision,
                std::move(label)};
    }

    void EditorOperations::pushUndoSnapshot(HistorySnapshot before, std::string label)
    {
        before.label = label.empty() ? std::string("Edit") : std::move(label);
        undoStack_.push_back(std::move(before));
        if (undoStack_.size() > MAX_HISTORY)
        {
            const uint64_t evictedRevision = undoStack_.front().revision;
            undoStack_.erase(undoStack_.begin());
            if (savedRevision_ && *savedRevision_ == evictedRevision)
                savedRevision_.reset();
        }
        redoStack_.clear();
        currentRevision_ = nextRevision_++;
    }

    void EditorOperations::applySnapshot(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                         const HistorySnapshot& snapshot)
    {
        auto selection = snapshot.selection;
        scene.restoreEntities(snapshot.entities);
        scene.setLighting(snapshot.lighting);
        scene.setDisplay(snapshot.display);
        scene.setShadows(snapshot.shadows);
        scene.setIblEnabled(snapshot.iblEnabled);
        scene.setFxaaEnabled(snapshot.fxaaEnabled);
        scene.setEnvironmentPath(snapshot.environmentPath);
        clearColor = snapshot.clearColor;
        selection.pruneMissing(scene);
        selection_ = std::move(selection);
        currentRevision_ = snapshot.revision;
    }

    void EditorOperations::beginTransaction(const Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                            std::string label)
    {
        if (transaction_)
            return;
        transaction_ = captureSnapshot(scene, clearColor, currentRevision_,
                                       label.empty() ? std::string("Edit") : std::move(label));
    }

    bool EditorOperations::commitTransaction(const Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                             std::string label)
    {
        if (!transaction_ || transaction_->owner != scene.snapshotOwner())
            return false;
        auto before = std::move(*transaction_);
        transaction_.reset();
        if (sameSnapshotState(before.entities, before.lighting, before.display, before.shadows, before.iblEnabled,
                              before.fxaaEnabled, before.environmentPath, before.clearColor, scene, clearColor))
            return false;
        std::string resolvedLabel = !label.empty() ? std::move(label) : std::move(before.label);
        pushUndoSnapshot(std::move(before), std::move(resolvedLabel));
        return true;
    }

    bool EditorOperations::cancelTransaction(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        if (!transaction_ || transaction_->owner != scene.snapshotOwner())
            return false;
        applySnapshot(scene, clearColor, *transaction_);
        transaction_.reset();
        return true;
    }

    bool EditorOperations::addModel(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string_view path,
                                    const Scene::Transform& transform)
    {
        try
        {
            commitTransaction(scene, clearColor);
            auto model = cache_->resolve(Model::ModelReference(path, PREVIEW_OPTIONS));
            auto name = Utils::Utf8::toUtf8String(Utils::Utf8::toFsPath(path).stem());
            auto before = captureSnapshot(scene, clearColor, currentRevision_);
            selection_.select(scene.createEntity(std::move(model), transform, true, std::move(name)));
            pushUndoSnapshot(std::move(before), "Add model");
            messageError_ = false;
            message_ = "Added model: " + std::string(path);
            Log::Registry::get("editor").info("{}", message_);
            return true;
        }
        catch (const Error::Exception& error)
        {
            setStatus("Cannot add '" + std::string(path) + "': " + error.message(), true);
            if (!dynamic_cast<const Model::LoadError*>(&error))
                Log::Registry::get("editor").error("{}", message_);
            return false;
        }
    }

    bool EditorOperations::addPrimitiveModel(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                             std::string_view path, std::string_view entityName)
    {
        try
        {
            commitTransaction(scene, clearColor);
            Model::PrepareOptions pbrOptions = PREVIEW_OPTIONS;
            pbrOptions.shading = Render::ShadingMode::Pbr;
            auto model = cache_->resolve(Model::ModelReference(path, pbrOptions));
            Scene::Transform transform{};
            if (const auto bounds = model->bounds())
            {
                const float bottomY = bounds->min.y;
                if (std::isfinite(bottomY) && std::abs(bottomY) > 1e-6f)
                    transform.setPosition({0.0f, -bottomY, 0.0f});
            }
            std::string name = entityName.empty()
                                   ? Utils::Utf8::toUtf8String(Utils::Utf8::toFsPath(path).stem())
                                   : std::string(entityName);
            auto before = captureSnapshot(scene, clearColor, currentRevision_);
            selection_.select(scene.createEntity(std::move(model), transform, true, std::move(name)));
            pushUndoSnapshot(std::move(before),
                             entityName.empty() ? std::string("Create primitive")
                                                : fmt::format("Create {}", entityName));
            messageError_ = false;
            message_ = "Created primitive: " + std::string(entityName);
            Log::Registry::get("editor").info("{}", message_);
            return true;
        }
        catch (const Error::Exception& error)
        {
            setStatus("Cannot create primitive '" + std::string(path) + "': " + error.message(), true);
            if (!dynamic_cast<const Model::LoadError*>(&error))
                Log::Registry::get("editor").error("{}", message_);
            return false;
        }
    }

    Scene::EntityId EditorOperations::createEmpty(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                  std::string name)
    {
        commitTransaction(scene, clearColor);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, std::move(name));
        selection_.select(id);
        pushUndoSnapshot(std::move(before), "Create empty object");
        messageError_ = false;
        message_ = fmt::format("Created empty object #{}", id.value());
        Log::Registry::get("editor").info("{}", message_);
        return id;
    }

    Scene::EntityId EditorOperations::createLight(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                  Render::LocalLightType type, std::string name)
    {
        if (type != Render::LocalLightType::Point && type != Render::LocalLightType::Spot)
        {
            setStatus("Cannot create light: invalid light type", true);
            return {};
        }
        if (!scene.canAddLights(1))
        {
            setStatus(fmt::format("Cannot create light: local light limit ({}) reached", Render::MAX_LOCAL_LIGHTS),
                      true);
            return {};
        }
        commitTransaction(scene, clearColor);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (name.empty())
            name = type == Render::LocalLightType::Spot ? "Spot Light" : "Point Light";
        Scene::LightComponent light;
        light.type = type;
        std::array<float, 4> restoredClear = clearColor;
        try
        {
            const auto id = scene.createEntity(nullptr, Scene::Transform{}, true, std::move(name));
            scene.setLight(id, light);
            selection_.select(id);
            pushUndoSnapshot(std::move(before),
                             type == Render::LocalLightType::Spot ? "Create spot light" : "Create point light");
            messageError_ = false;
            message_ = fmt::format("Created {} #{}",
                                   type == Render::LocalLightType::Spot ? "spot light" : "point light", id.value());
            return id;
        }
        catch (const Error::Exception& error)
        {
            applySnapshot(scene, restoredClear, before);
            setStatus("Cannot create light: " + error.message(), true);
            return {};
        }
    }

    bool EditorOperations::setEntityModel(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                          Scene::EntityId id, std::shared_ptr<const Model::PreparedModel> model)
    {
        const auto entity = scene.lookup(id);
        if (!entity)
            return false;
        if (entity->model == model)
            return true;
        const bool hadModel = entity->model != nullptr;
        if (transaction_)
            return scene.setModel(id, std::move(model));
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (!scene.setModel(id, std::move(model)))
            return false;
        const char* label = !hadModel ? "Add model component"
                            : !scene.lookup(id)->model ? "Remove model component"
                                                       : "Replace model component";
        pushUndoSnapshot(std::move(before), label);
        return true;
    }

    bool EditorOperations::setEntityModelFromPath(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                  Scene::EntityId id, std::string_view path,
                                                  Model::PrepareOptions options)
    {
        if (!scene.lookup(id))
            return false;
        if (!cache_)
        {
            setStatus("Cannot load model: editor operations are not initialized", true);
            return false;
        }
        try
        {
            auto model = cache_->resolve(Model::ModelReference(path, options));
            return setEntityModel(scene, clearColor, id, std::move(model));
        }
        catch (const Error::Exception& error)
        {
            setStatus("Cannot set model '" + std::string(path) + "': " + error.message(), true);
            return false;
        }
    }

    bool EditorOperations::setEntityLight(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                          Scene::EntityId id, const Scene::LightComponent& light)
    {
        const auto entity = scene.lookup(id);
        if (!entity)
            return false;
        if (!light.valid())
        {
            setStatus("Cannot set light: invalid light parameters", true);
            return false;
        }
        if (entity->light == light)
            return true;
        const bool adding = !entity->light.has_value();
        if (adding && !scene.canAddLights(1))
        {
            setStatus(fmt::format("Cannot add light: local light limit ({}) reached", Render::MAX_LOCAL_LIGHTS), true);
            return false;
        }
        if (transaction_)
            return scene.setLight(id, light);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        std::array<float, 4> restoredClear = clearColor;
        try
        {
            if (!scene.setLight(id, light))
                return false;
        }
        catch (const Error::Exception& error)
        {
            applySnapshot(scene, restoredClear, before);
            setStatus("Cannot set light: " + error.message(), true);
            return false;
        }
        pushUndoSnapshot(std::move(before), adding ? "Add light component" : "Edit light");
        return true;
    }

    bool EditorOperations::removeEntityLight(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                             Scene::EntityId id)
    {
        const auto entity = scene.lookup(id);
        if (!entity || !entity->light)
            return false;
        if (transaction_)
            return scene.removeLight(id);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (!scene.removeLight(id))
            return false;
        pushUndoSnapshot(std::move(before), "Remove light component");
        return true;
    }

    bool EditorOperations::rename(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string name)
    {
        const auto entity = scene.lookup(selection_.selected());
        if (!entity)
            return false;
        if (entity->name == name)
            return true;
        if (transaction_)
            return selection_.rename(scene, std::move(name));
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (!selection_.rename(scene, std::move(name)))
            return false;
        pushUndoSnapshot(std::move(before), "Rename object");
        return true;
    }

    bool EditorOperations::setVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool visible)
    {
        return setSelectedVisible(scene, clearColor, visible);
    }

    bool EditorOperations::setSelectedVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool visible)
    {
        const auto selected = selection_.selectedEntities();
        bool found = false;
        bool changes = false;
        for (const auto id : selected)
        {
            if (const auto entity = scene.lookup(id))
            {
                found = true;
                changes |= entity->visible != visible;
            }
        }
        if (!changes)
            return found;
        const bool ownsTransaction = !transaction_;
        if (ownsTransaction)
            beginTransaction(scene, clearColor, visible ? "Show objects" : "Hide objects");
        for (const auto id : selected)
            scene.setVisible(id, visible);
        if (ownsTransaction)
            commitTransaction(scene, clearColor);
        return true;
    }

    bool EditorOperations::showAll(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        size_t hiddenCount = 0;
        for (size_t index = 0; index < scene.entityCount(); ++index)
        {
            const auto entity = scene.entityAt(index);
            if (!entity.visible)
                ++hiddenCount;
        }
        if (hiddenCount == 0)
            return false;

        commitTransaction(scene, clearColor);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        for (size_t index = 0; index < scene.entityCount(); ++index)
        {
            const auto entity = scene.entityAt(index);
            if (!entity.visible)
                scene.setVisible(entity.id, true);
        }
        pushUndoSnapshot(std::move(before), "Show all hidden");
        setStatus(hiddenCount == 1u ? "Showed 1 hidden object"
                                    : fmt::format("Showed {} hidden objects", hiddenCount),
                  NoticeLevel::Info);
        return true;
    }

    bool EditorOperations::setVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                                      bool visible)
    {
        const auto entity = scene.lookup(id);
        if (!entity)
            return false;
        if (entity->visible == visible)
            return true;
        if (transaction_)
            return scene.setVisible(id, visible);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (!scene.setVisible(id, visible))
            return false;
        pushUndoSnapshot(std::move(before), visible ? "Show object" : "Hide object");
        return true;
    }

    bool EditorOperations::setEntityShading(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                            Render::ShadingMode shading)
    {
        commitTransaction(scene, clearColor);
        const auto entity = scene.lookup(selection_.selected());
        if (!entity || !entity->model)
            return false;
        const auto& source = entity->model->source();
        if (source.options().shading == shading)
            return false;
        Model::PrepareOptions options = source.options();
        options.shading = shading;
        const std::string path = source.path();
        try
        {
            auto model = cache_->resolve(Model::ModelReference(path, options));
            auto before = captureSnapshot(scene, clearColor, currentRevision_);
            const auto id = entity->id;
            if (!scene.setModel(id, std::move(model)))
                return false;
            const char* shadingName = shading == Render::ShadingMode::Unlit ? "Unlit"
                                      : shading == Render::ShadingMode::Pbr ? "PBR"
                                                                            : "Lambert";
            pushUndoSnapshot(std::move(before), fmt::format("Set shading ({})", shadingName));
            messageError_ = false;
            message_ = fmt::format("Updated shading for '{}' to {}", scene.lookup(id)->name, shadingName);
            Log::Registry::get("editor").info("{}", message_);
            return true;
        }
        catch (const Error::Exception& error)
        {
            setStatus("Cannot update shading for '" + path + "': " + error.message(), true);
            if (!dynamic_cast<const Model::LoadError*>(&error))
                Log::Registry::get("editor").error("{}", message_);
            return false;
        }
    }

    bool EditorOperations::setSelectedShading(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                              Render::ShadingMode shading)
    {
        commitTransaction(scene, clearColor);
        struct PendingModel
        {
            Scene::EntityId id;
            std::shared_ptr<const Model::PreparedModel> model;
        };
        std::vector<PendingModel> updates;
        try
        {
            for (const auto id : selection_.selectedEntities())
            {
                const auto entity = scene.lookup(id);
                if (!entity || !entity->model)
                    continue;
                const auto& source = entity->model->source();
                if (source.options().shading == shading)
                    continue;
                Model::PrepareOptions options = source.options();
                options.shading = shading;
                updates.push_back({id, cache_->resolve(Model::ModelReference(source.path(), options))});
            }
        }
        catch (const Error::Exception& error)
        {
            setStatus("Cannot update shading: " + error.message(), true);
            if (!dynamic_cast<const Model::LoadError*>(&error))
                Log::Registry::get("editor").error("{}", message_);
            return false;
        }
        if (updates.empty())
            return false;
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        for (auto& item : updates)
            scene.setModel(item.id, std::move(item.model));
        const char* shadingName = shading == Render::ShadingMode::Unlit ? "Unlit"
                                  : shading == Render::ShadingMode::Pbr ? "PBR"
                                                                        : "Lambert";
        pushUndoSnapshot(std::move(before), fmt::format("Set shading ({})", shadingName));
        setStatus(fmt::format("Updated shading for {} objects to {}", updates.size(), shadingName),
                  NoticeLevel::Success);
        return true;
    }

    bool EditorOperations::resetSelectedTransform(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                  bool resetPosition, bool resetRotation, bool resetScale)
    {
        if (!resetPosition && !resetRotation && !resetScale)
            return false;
        std::vector<TransformUpdate> updates;
        for (const auto id : selection_.selectedEntities())
        {
            const auto entity = scene.lookup(id);
            if (!entity)
                continue;
            Scene::Transform next = entity->transform;
            if (resetPosition)
                next.setPosition({0.0f, 0.0f, 0.0f});
            if (resetRotation)
                next.setRotation({1.0f, 0.0f, 0.0f, 0.0f});
            if (resetScale)
                next.setScale({1.0f, 1.0f, 1.0f});
            if (!sameTransform(entity->transform, next))
                updates.push_back({id, next});
        }
        if (updates.empty())
            return false;
        const std::string label =
            (resetPosition && !resetRotation && !resetScale)   ? "Reset position"
            : (!resetPosition && resetRotation && !resetScale) ? "Reset rotation"
            : (!resetPosition && !resetRotation && resetScale) ? "Reset scale"
                                                               : "Reset transform";
        return applyTransforms(scene, clearColor, updates, label);
    }

    bool EditorOperations::setMaterialOverride(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                               const Scene::MaterialOverride& overrideValue)
    {
        const auto entity = scene.lookup(selection_.selected());
        if (!entity || !entity->model)
            return false;
        const auto* slot = entity->model->findMaterialSlot(overrideValue.materialSlot);
        if (!slot || slot->sourceDesc.shading != Render::ShadingMode::Pbr)
            return false;
        for (const auto& existing : entity->materialOverrides)
        {
            if (existing.value == overrideValue)
                return true;
        }
        try
        {
            std::shared_ptr<const Model::PreparedMaterialOverride> compiled;
            if (renderer_)
            {
                compiled = Model::prepareMaterialOverride(
                    *renderer_, *entity->model, overrideValue.materialSlot, overrideValue.color,
                    overrideValue.roughnessMode, overrideValue.roughness, overrideValue.metallicMode,
                    overrideValue.metallic, overrideValue.doubleSided);
            }
            if (transaction_)
                return scene.setMaterialOverride(entity->id, overrideValue, std::move(compiled));
            auto before = captureSnapshot(scene, clearColor, currentRevision_);
            if (!scene.setMaterialOverride(entity->id, overrideValue, std::move(compiled)))
                return false;
            pushUndoSnapshot(std::move(before), "Edit material");
            messageError_ = false;
            return true;
        }
        catch (const Error::Exception& error)
        {
            setStatus(error.message(), true);
            Log::Registry::get("editor").error("Failed to override material slot {}: {}", overrideValue.materialSlot,
                                               error.message());
            return false;
        }
    }

    bool EditorOperations::resetMaterialOverride(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                                 uint32_t materialSlot)
    {
        const auto entity = scene.lookup(selection_.selected());
        if (!entity)
            return false;
        const bool hasSlot = std::ranges::any_of(entity->materialOverrides, [materialSlot](const auto& entry) {
            return entry.value.materialSlot == materialSlot;
        });
        if (!hasSlot)
            return false;
        if (transaction_)
            return scene.clearMaterialOverride(entity->id, materialSlot);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (!scene.clearMaterialOverride(entity->id, materialSlot))
            return false;
        pushUndoSnapshot(std::move(before), "Reset material slot");
        messageError_ = false;
        return true;
    }

    bool EditorOperations::resetAllMaterialOverrides(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        const auto entity = scene.lookup(selection_.selected());
        if (!entity || entity->materialOverrides.empty())
            return false;
        if (transaction_)
            return scene.clearMaterialOverrides(entity->id);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (!scene.clearMaterialOverrides(entity->id))
            return false;
        pushUndoSnapshot(std::move(before), "Reset all materials");
        messageError_ = false;
        return true;
    }

    bool EditorOperations::setParent(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                                     Scene::EntityId parent)
    {
        commitTransaction(scene, clearColor);
        const auto entity = scene.lookup(id);
        if (!entity)
            return false;
        if (entity->parent == parent)
            return false;
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (!scene.setParent(id, parent))
        {
            setStatus("Cannot reparent entity: invalid target or cycle", true);
            return false;
        }
        pushUndoSnapshot(std::move(before), parent.valid() ? "Set parent" : "Unparent object");
        messageError_ = false;
        message_ = parent.valid() ? fmt::format("Parented #{} under #{} (kept local transform)", id.value(), parent.value())
                                  : fmt::format("Unparented #{} (kept local transform)", id.value());
        Log::Registry::get("editor").info("{}", message_);
        return true;
    }

    bool EditorOperations::setTransform(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                        Scene::Transform transform)
    {
        const auto entity = scene.lookup(selection_.selected());
        if (!entity)
            return false;
        if (sameTransform(entity->transform, transform))
            return true;
        if (transaction_)
            return selection_.setTransform(scene, std::move(transform));
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (!selection_.setTransform(scene, std::move(transform)))
            return false;
        pushUndoSnapshot(std::move(before), "Transform object");
        return true;
    }

    bool EditorOperations::applyTransforms(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                           std::span<const TransformUpdate> updates, std::string statusMessage)
    {
        commitTransaction(scene, clearColor);
        if (updates.empty())
            return false;

        bool anyChange = false;
        for (const auto& update : updates)
        {
            if (const auto entity = scene.lookup(update.id);
                entity && !sameTransform(entity->transform, update.transform))
            {
                anyChange = true;
                break;
            }
        }
        if (!anyChange)
            return false;

        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        for (const auto& update : updates)
        {
            if (scene.lookup(update.id))
                scene.setTransform(update.id, update.transform);
        }
        pushUndoSnapshot(std::move(before), statusMessage.empty() ? std::string("Transform objects") : statusMessage);
        if (!statusMessage.empty())
            setStatus(std::move(statusMessage), NoticeLevel::Success);
        return true;
    }

    Scene::EntityId EditorOperations::duplicate(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        return duplicateSelected(scene, clearColor);
    }

    Scene::EntityId EditorOperations::duplicateSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        const auto targets = selection_.selectedEntities();
        if (targets.empty())
            return {};
        size_t lightsToAdd = 0;
        for (const auto id : targets)
        {
            const auto entity = scene.lookup(id);
            if (!entity)
            {
                setStatus("Cannot duplicate: a selected entity no longer exists", true);
                return {};
            }
            if (entity->light)
                ++lightsToAdd;
        }
        // 预检放在提交当前事务、创建副本或改变选择之前，超限时整批拒绝。
        if (lightsToAdd > 0 && !scene.canAddLights(lightsToAdd))
        {
            const size_t currentLights = scene.lightCount();
            const size_t available =
                currentLights <= Render::MAX_LOCAL_LIGHTS ? Render::MAX_LOCAL_LIGHTS - currentLights : 0u;
            setStatus(fmt::format("Cannot duplicate: requires {} local light slot(s), only {} available", lightsToAdd,
                                  available),
                      true);
            return {};
        }

        commitTransaction(scene, clearColor);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        std::array<float, 4> restoredClear = clearColor;
        try
        {
            std::unordered_map<uint64_t, Scene::EntityId> copies;
            std::vector<Scene::EntityId> copyIds;
            copyIds.reserve(targets.size());
            Scene::EntityId primaryCopy;
            for (const auto id : targets)
            {
                const auto copy = EditorSelection::duplicateEntity(scene, id);
                if (!copy.valid())
                    throw Error::Exception(Error::Code::CONFIG, "Failed to duplicate selected entity");
                copies.emplace(id.value(), copy);
                copyIds.push_back(copy);
                if (id == selection_.selected())
                    primaryCopy = copy;
            }
            for (size_t i = 0; i < targets.size(); ++i)
            {
                const auto parentCopy = copies.find(scene.lookup(targets[i])->parent.value());
                if (parentCopy != copies.end() && !scene.setParent(copyIds[i], parentCopy->second))
                    throw Error::Exception(Error::Code::CONFIG, "Failed to restore duplicate hierarchy");
            }
            selection_.selectMany(copyIds, primaryCopy);
            pushUndoSnapshot(std::move(before), "Duplicate");
            return selection_.selected();
        }
        catch (const Error::Exception& error)
        {
            applySnapshot(scene, restoredClear, before);
            setStatus("Cannot duplicate: " + error.message(), true);
            return {};
        }
    }

    bool EditorOperations::remove(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        return removeSelected(scene, clearColor);
    }

    bool EditorOperations::removeSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        commitTransaction(scene, clearColor);
        selection_.pruneMissing(scene);
        const auto selected = selection_.selectedEntities();
        if (selected.empty())
            return false;

        std::unordered_map<uint64_t, size_t> childCounts;
        for (const auto id : selected)
            childCounts.emplace(id.value(), 0);
        for (size_t index = 0; index < scene.entityCount(); ++index)
        {
            const auto entity = scene.entityAt(index);
            if (const auto parent = childCounts.find(entity.parent.value()); parent != childCounts.end())
                ++parent->second;
        }

        // 只有未删除子级计数归零的节点才加入删除顺序。
        std::vector<Scene::EntityId> order;
        order.reserve(selected.size());
        for (const auto id : selected)
        {
            if (childCounts.at(id.value()) == 0)
                order.push_back(id);
        }
        for (size_t i = 0; i < order.size(); ++i)
        {
            const auto parentId = scene.lookup(order[i])->parent;
            if (const auto parent = childCounts.find(parentId.value()); parent != childCounts.end() &&
                --parent->second == 0)
                order.push_back(parentId);
        }

        const size_t selectedCount = selected.size();
        const size_t protectedCount = selectedCount - order.size();
        if (!order.empty())
        {
            auto before = captureSnapshot(scene, clearColor, currentRevision_);
            for (const auto id : order)
                scene.destroyEntity(id);
            selection_.pruneMissing(scene);
            pushUndoSnapshot(std::move(before), order.size() == 1u ? "Delete object" : "Delete objects");
        }
        if (protectedCount && selectedCount == 1)
        {
            const auto entity = scene.lookup(selection_.selected());
            setStatus(fmt::format("Cannot delete '{}' (#{}): unparent or move children first",
                                  entity->name.empty() ? "Unnamed" : entity->name, entity->id.value()), true);
        }
        else if (protectedCount)
            setStatus(fmt::format("Deleted {}. Kept {} with remaining children", order.size(), protectedCount),
                      NoticeLevel::Warning);
        else
            setStatus(fmt::format("Deleted {} selected", order.size()));
        if (protectedCount)
            Log::Registry::get("editor").warn("{}", message_);
        return !order.empty();
    }

    bool EditorOperations::clear(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        commitTransaction(scene, clearColor);
        if (scene.entityCount() == 0)
        {
            selection_.clear(scene);
            return false;
        }
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        selection_.clear(scene);
        pushUndoSnapshot(std::move(before), "Clear scene");
        return true;
    }

    void EditorOperations::newDocument(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        const Scene::SceneDescription defaults;
        scene.clear();
        scene.setLighting(defaults.lighting);
        scene.setDisplay(defaults.display);
        scene.setShadows(defaults.shadows);
        scene.setIblEnabled(defaults.iblEnabled);
        scene.setFxaaEnabled(defaults.fxaaEnabled);
        scene.setEnvironmentPath({});
        clearColor = defaults.clearColor;
        resetDocumentHistory({});
        setStatus("New scene");
    }

    void EditorOperations::resetForProjectSwitch(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        newDocument(scene, clearColor);
        if (renderer_)
            cache_ = std::make_unique<Model::ModelManager>(*renderer_);
        else
            cache_.reset();
    }

    void EditorOperations::resetDocumentHistory(std::string_view path)
    {
        currentFile_ = path;
        selection_.select({});
        undoStack_.clear();
        redoStack_.clear();
        transaction_.reset();
        currentRevision_ = nextRevision_++;
        initialRevision_ = currentRevision_;
        savedRevision_ = currentRevision_;
    }

    bool EditorOperations::setLighting(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                       Render::Lighting lighting)
    {
        if (scene.lighting() == lighting)
            return true;
        if (transaction_)
        {
            scene.setLighting(lighting);
            return true;
        }
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        scene.setLighting(lighting);
        pushUndoSnapshot(std::move(before), "Edit lighting");
        return true;
    }

    bool EditorOperations::setDisplay(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                      Render::DisplaySettings display)
    {
        if (scene.display() == display)
            return true;
        if (transaction_)
        {
            scene.setDisplay(display);
            return true;
        }
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        scene.setDisplay(display);
        pushUndoSnapshot(std::move(before), "Edit display");
        return true;
    }

    bool EditorOperations::setShadows(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                      Render::ShadowSettings shadows)
    {
        if (scene.shadows() == shadows)
            return true;
        if (transaction_)
        {
            scene.setShadows(shadows);
            return true;
        }
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        scene.setShadows(shadows);
        pushUndoSnapshot(std::move(before), "Edit shadows");
        return true;
    }

    bool EditorOperations::setIblEnabled(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool enabled)
    {
        if (scene.iblEnabled() == enabled)
            return true;
        if (transaction_)
        {
            scene.setIblEnabled(enabled);
            return true;
        }
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        scene.setIblEnabled(enabled);
        pushUndoSnapshot(std::move(before), "Toggle IBL");
        return true;
    }

    bool EditorOperations::setFxaaEnabled(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool enabled)
    {
        if (scene.fxaaEnabled() == enabled)
            return true;
        if (transaction_)
        {
            scene.setFxaaEnabled(enabled);
            return true;
        }
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        scene.setFxaaEnabled(enabled);
        pushUndoSnapshot(std::move(before), "Toggle FXAA");
        return true;
    }

    bool EditorOperations::setEnvironmentPath(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                              std::string_view path)
    {
        const auto normalized = Scene::normalizeEnvironmentPath(path);
        if (scene.environmentPath() == normalized)
            return true;
        if (transaction_)
        {
            scene.setEnvironmentPath(normalized);
            return true;
        }
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        scene.setEnvironmentPath(normalized);
        pushUndoSnapshot(std::move(before), "Change environment");
        return true;
    }

    bool EditorOperations::setClearColor(const Scene::Scene& scene, std::array<float, 4>& clearColor,
                                         const std::array<float, 4>& newColor)
    {
        if (clearColor == newColor)
            return true;
        if (transaction_)
        {
            clearColor = newColor;
            return true;
        }
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        clearColor = newColor;
        pushUndoSnapshot(std::move(before), "Edit background");
        return true;
    }

    bool EditorOperations::undo(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        commitTransaction(scene, clearColor);
        if (transaction_ || undoStack_.empty() || undoStack_.back().owner != scene.snapshotOwner())
            return false;
        const auto& target = undoStack_.back();
        auto current = captureSnapshot(scene, clearColor, currentRevision_, target.label);
        applySnapshot(scene, clearColor, target);
        redoStack_.push_back(std::move(current));
        messageError_ = false;
        message_ = target.label.empty() ? std::string("Undid last action") : "Undid: " + target.label;
        undoStack_.pop_back();
        return true;
    }

    bool EditorOperations::redo(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        commitTransaction(scene, clearColor);
        if (transaction_ || redoStack_.empty() || redoStack_.back().owner != scene.snapshotOwner())
            return false;
        const auto& target = redoStack_.back();
        auto current = captureSnapshot(scene, clearColor, currentRevision_, target.label);
        applySnapshot(scene, clearColor, target);
        undoStack_.push_back(std::move(current));
        if (undoStack_.size() > MAX_HISTORY)
        {
            const uint64_t evictedRevision = undoStack_.front().revision;
            undoStack_.erase(undoStack_.begin());
            if (savedRevision_ && *savedRevision_ == evictedRevision)
                savedRevision_.reset();
        }
        messageError_ = false;
        message_ = target.label.empty() ? std::string("Redid action") : "Redid: " + target.label;
        redoStack_.pop_back();
        return true;
    }

    std::string_view EditorOperations::undoLabel() const noexcept
    {
        return undoStack_.empty() ? std::string_view{} : std::string_view(undoStack_.back().label);
    }

    std::string_view EditorOperations::redoLabel() const noexcept
    {
        return redoStack_.empty() ? std::string_view{} : std::string_view(redoStack_.back().label);
    }

    std::vector<HistoryEntry> EditorOperations::historyEntries() const
    {
        std::vector<HistoryEntry> entries;
        entries.reserve(undoStack_.size() + 1u + redoStack_.size());
        const size_t currentStep = undoStack_.size();
        const uint64_t baseRevision = undoStack_.empty() ? currentRevision_ : undoStack_.front().revision;
        const char* initialLabel = currentFile_.empty() ? "Initial state" : "Loaded / Initial";
        entries.push_back({0u,
                           baseRevision == initialRevision_ ? initialLabel : "Oldest available state",
                           baseRevision,
                           currentStep == 0u,
                           savedRevision_.has_value() && baseRevision == *savedRevision_});
        for (size_t i = 0; i < undoStack_.size(); ++i)
        {
            const size_t step = i + 1u;
            const uint64_t rev = (step < undoStack_.size()) ? undoStack_[step].revision : currentRevision_;
            entries.push_back({step,
                               undoStack_[i].label.empty() ? "Edit" : undoStack_[i].label,
                               rev,
                               step == currentStep,
                               savedRevision_.has_value() && rev == *savedRevision_});
        }
        size_t nextStep = currentStep + 1u;
        for (auto it = redoStack_.rbegin(); it != redoStack_.rend(); ++it, ++nextStep)
        {
            entries.push_back({nextStep,
                               it->label.empty() ? "Edit" : it->label,
                               it->revision,
                               false,
                               savedRevision_.has_value() && it->revision == *savedRevision_});
        }
        return entries;
    }

    bool EditorOperations::jumpToHistory(Scene::Scene& scene, std::array<float, 4>& clearColor, size_t targetStepIndex)
    {
        commitTransaction(scene, clearColor);
        const size_t currentStep = undoStack_.size();
        const size_t maxStep = undoStack_.size() + redoStack_.size();
        if (transaction_ || targetStepIndex > maxStep)
            return false;
        if (targetStepIndex == currentStep)
            return true;

        // 先检查整个跳转区间，避免跨场景时只执行前几步。
        const bool backwards = targetStepIndex < currentStep;
        const auto& stack = backwards ? undoStack_ : redoStack_;
        const size_t steps = backwards ? currentStep - targetStepIndex : targetStepIndex - currentStep;
        for (size_t i = 0; i < steps; ++i)
            if (stack[stack.size() - 1 - i].owner != scene.snapshotOwner())
                return false;
        for (size_t i = 0; i < steps; ++i)
        {
            if (!(backwards ? undo(scene, clearColor) : redo(scene, clearColor)))
                return false;
        }
        return true;
    }

    bool EditorOperations::save(FileIO::FileIO& file, const Scene::Scene& scene, const std::array<float, 4>& color,
                                std::string_view path)
    {
        try
        {
            commitTransaction(scene, color);
            std::string target(path);
            Scene::writeScene(file, path, Scene::captureScene(scene, color));
            currentFile_ = std::move(target);
            savedRevision_ = currentRevision_;
            setStatus("Saved: " + currentFile_, NoticeLevel::Success);
            Log::Registry::get("editor").info("Saved scene '{}' ({} entities)", logPath(currentFile_),
                                              scene.entityCount());
            return true;
        }
        catch (const Error::Exception& error)
        {
            setStatus(error.message(), true);
            Log::Registry::get("editor").error("Failed to save scene '{}': {}", path, error.message());
            return false;
        }
    }

    std::optional<Scene::RebuiltScene> EditorOperations::load(FileIO::FileIO& file, std::string_view path, bool rethrow)
    {
        try
        {
            const auto description = Scene::readScene(file, path);
            Scene::MaterialOverrideResolver overrideResolver;
            if (renderer_)
            {
                overrideResolver = [this](const Model::PreparedModel& model, const Scene::MaterialOverride& ov) {
                    return Model::prepareMaterialOverride(*renderer_, model, ov.materialSlot, ov.color,
                                                          ov.roughnessMode, ov.roughness, ov.metallicMode, ov.metallic,
                                                          ov.doubleSided);
                };
            }
            auto rebuilt = Scene::rebuildScene(
                description, [this](const auto& source) { return cache_->resolve(source); }, overrideResolver);
            resetDocumentHistory(path);
            message_ = "Loaded: " + currentFile_;
            messageError_ = false;
            Log::Registry::get("editor").info("Loaded scene '{}' ({} entities)", logPath(currentFile_),
                                              rebuilt.scene->entityCount());
            return rebuilt;
        }
        catch (const Error::Exception& error)
        {
            if (rethrow)
                throw;
            setStatus(error.message(), true);
            if (!dynamic_cast<const Model::LoadError*>(&error))
                Log::Registry::get("editor").error("Failed to load scene '{}': {}", path, error.message());
            return std::nullopt;
        }
    }

    size_t EditorOperations::collectUnusedModels()
    {
        const auto removed = cache_->collectUnused();
        messageError_ = false;
        message_ = "Removed " + std::to_string(removed) + " unused cached models";
        return removed;
    }

    std::shared_ptr<const Model::PreparedModel> EditorOperations::thumbnailModel(std::string_view virtualPath)
    {
        if (auto model = cache_->find(Model::ModelReference(virtualPath, PREVIEW_OPTIONS)))
            return model;
        return Model::prepareModel(*renderer_, virtualPath, PREVIEW_OPTIONS);
    }

    std::optional<ModelReloadReport> EditorOperations::reloadModel(Scene::Scene& scene, std::string_view virtualPath)
    {
        if (inTransaction())
        {
            setStatus("Finish the active edit before reloading a model", NoticeLevel::Warning);
            return std::nullopt;
        }

        struct Replacement
        {
            Scene::EntityId id;
            Scene::EntitySnapshot* snapshotEntity;
            std::shared_ptr<const Model::PreparedModel> model;
            std::vector<Scene::EntityMaterialOverride> overrides;
        };
        std::vector<Replacement> replacements;
        ModelReloadReport report;
        std::string success = fmt::format("No cached model for '{}'", virtualPath);
        try
        {
            if (cache_)
            {
                cache_->reloadByPath(virtualPath, [&](std::span<const Model::ReloadedModel> variants) {
                    report.reloadedVariants = variants.size();
                    for (const auto& variant : variants)
                    {
                        for (const auto* model : {variant.previous.get(), variant.current.get()})
                        {
                            const auto& paths = model->texturePaths();
                            report.affectedTexturePaths.insert(report.affectedTexturePaths.end(), paths.begin(),
                                                               paths.end());
                        }
                    }
                    const auto prepare = [&](const auto& entity, Scene::EntitySnapshot* snapshotEntity) {
                        const auto variant = std::ranges::find(variants, entity.model, &Model::ReloadedModel::previous);
                        if (variant == variants.end())
                            return;
                        Replacement replacement{entity.id, snapshotEntity, variant->current, {}};
                        replacement.overrides.reserve(entity.materialOverrides.size());
                        for (const auto& entry : entity.materialOverrides)
                        {
                            const auto& value = entry.value;
                            try
                            {
                                auto compiled = Model::prepareMaterialOverride(
                                    *renderer_, *variant->current, value.materialSlot, value.color,
                                    value.roughnessMode, value.roughness, value.metallicMode, value.metallic,
                                    value.doubleSided);
                                replacement.overrides.push_back({value, std::move(compiled)});
                            }
                            catch (const Error::Exception& error)
                            {
                                throw Error::Exception(
                                    error.code(), fmt::format("Entity '{}' ({}), material slot {}: {}",
                                                              entity.name, entity.id.value(), value.materialSlot,
                                                              error.message()));
                            }
                        }
                        replacements.push_back(std::move(replacement));
                    };
                    for (size_t i = 0; i < scene.entityCount(); ++i)
                        prepare(scene.entityAt(i), nullptr);
                    report.updatedEntities = replacements.size();
                    for (auto* stack : {&undoStack_, &redoStack_})
                    {
                        for (auto& snapshot : *stack)
                        {
                            const auto before = replacements.size();
                            for (auto& entity : snapshot.entities)
                                prepare(entity, &entity);
                            if (replacements.size() != before)
                                ++report.updatedHistorySnapshots;
                        }
                    }
                    success = fmt::format("Reloaded '{}': {} variants, {} entities, {} history snapshots",
                                          variants.front().current->source().path(), report.reloadedVariants,
                                          report.updatedEntities, report.updatedHistorySnapshots);
                });
            }
        }
        catch (const Error::Exception& error)
        {
            setStatus(error.message(), true);
            return std::nullopt;
        }

        // 缓存已通过验证，场景与历史只移动准备完成的模型和覆盖。
        for (auto& replacement : replacements)
        {
            if (auto* entity = replacement.snapshotEntity)
            {
                entity->materialOverrides = std::move(replacement.overrides);
                entity->model = std::move(replacement.model);
            }
            else
            {
                scene.setReloadedModel(replacement.id, std::move(replacement.model),
                                       std::move(replacement.overrides));
            }
        }
        setStatus(std::move(success), report.reloadedVariants ? NoticeLevel::Success : NoticeLevel::Info);
        return report;
    }

    void EditorOperations::setStatus(std::string message, bool error)
    {
        message_ = std::move(message);
        messageError_ = error;
        if (error && noticeSink_)
            noticeSink_(NoticeLevel::Error, message_);
    }

    void EditorOperations::setStatus(std::string message, NoticeLevel level)
    {
        message_ = std::move(message);
        messageError_ = level == NoticeLevel::Error || level == NoticeLevel::Warning;
        if (noticeSink_)
            noticeSink_(level, message_);
    }

    void EditorOperations::setNoticeSink(std::function<void(NoticeLevel, std::string_view)> sink)
    {
        noticeSink_ = std::move(sink);
    }

    std::string EditorOperations::logPath(std::string_view path)
    {
        std::error_code error;
        const auto absolute = std::filesystem::absolute(Utils::Utf8::toFsPath(path), error);
        return error ? std::string(path) : Utils::Utf8::toUtf8String(absolute.lexically_normal());
    }
}  // namespace Incubator::Editor
