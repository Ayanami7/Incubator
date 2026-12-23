#include "app/editor/editing/editor_operations.h"

#include "runtime/core/error/error.h"
#include "runtime/resource/script_source.h"

namespace Incubator::Editor
{
    namespace
    {
        bool hasCamera(const Scene::Scene& scene)
        {
            for (size_t i = 0; i < scene.entityCount(); ++i)
                if (scene.entityAt(i).camera)
                    return true;
            return false;
        }
    }  // namespace

    Scene::EntityId EditorOperations::createCamera(Scene::Scene& scene, const std::array<float, 4>& clearColor)
    {
        commitTransaction(scene, clearColor);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        const auto& view = scene.camera();
        const Scene::CameraComponent camera{view.perspective(), !hasCamera(scene)};
        const auto id = scene.createEntity({}, Scene::Transform(view.position(), view.rotation()), true, "Camera");
        scene.setCameraComponent(id, camera);
        selection_.select(id);
        pushUndoSnapshot(std::move(before), "Create camera");
        return id;
    }

    bool EditorOperations::setEntityCamera(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                           Scene::EntityId id, std::optional<Scene::CameraComponent> camera)
    {
        const auto entity = scene.lookup(id);
        if (!entity || (camera && !camera->perspective.valid()))
            return false;
        if (entity->camera == camera)
            return true;
        const bool adding = !entity->camera;
        if (adding)
            camera->primary = !hasCamera(scene);
        const bool discrete = adding || !camera || entity->camera->primary != camera->primary;
        if (discrete)
            commitTransaction(scene, clearColor);
        if (transaction_)
            return scene.setCameraComponent(id, *camera);

        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (camera)
            scene.setCameraComponent(id, *camera);
        else
            scene.removeCameraComponent(id);
        pushUndoSnapshot(std::move(before), adding ? "Add camera" : camera ? "Edit camera" : "Remove camera");
        return true;
    }

    bool EditorOperations::setEntityScript(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                           Scene::EntityId id, std::optional<std::string_view> path)
    {
        const auto entity = scene.lookup(id);
        if (!entity)
            return false;

        std::optional<std::string> normalized;
        if (path)
        {
            try
            {
                normalized = Resource::normalizeScriptPath(*path);
            }
            catch (const Error::Exception& error)
            {
                setStatus("Cannot attach script: " + error.message(), true);
                return false;
            }
        }

        const bool hadScript = entity->script.has_value();
        if ((!hadScript && !normalized) || (hadScript && normalized && entity->script->path == *normalized))
            return true;

        commitTransaction(scene, clearColor);
        auto before = captureSnapshot(scene, clearColor, currentRevision_);
        if (normalized)
            scene.setScriptComponent(id, *normalized);
        else
            scene.removeScriptComponent(id);
        const char* label = !hadScript ? "Attach script" : normalized ? "Replace script" : "Remove script";
        pushUndoSnapshot(std::move(before), label);
        return true;
    }
}  // namespace Incubator::Editor
