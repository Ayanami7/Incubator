#include "runtime/scene/scene.h"

#include "runtime/core/utils/utf8.h"
#include "runtime/resource/resource_id.h"

#include <algorithm>
#include <cstdint>
#include <glm/mat3x3.hpp>
#include <unordered_map>
#include <utility>

#include "runtime/core/error/error.h"
#include "runtime/model/prepared_model.h"
#include "runtime/resource/script_source.h"
#include "runtime/scene/detail/entity_components.h"

namespace Incubator::Scene
{
    namespace
    {
        // 所有 Scene 共用一个计数器。Scene 操作遵循 Runtime 的主线程约定。
        uint64_t gNextEntityId = 1;
        uint64_t gNextSnapshotOwner = 1;

        EntitySnapshot snapshotOf(const EntityView& entity)
        {
            EntitySnapshot result;
            result.id = entity.id;
            result.transform = entity.transform;
            result.visible = entity.visible;
            result.model = entity.model;
            result.name = entity.name;
            result.parent = entity.parent;
            result.materialOverrides.assign(entity.materialOverrides.begin(), entity.materialOverrides.end());
            result.light = entity.light;
            result.camera = entity.camera;
            result.script = entity.script;
            return result;
        }

        std::optional<double> pickMesh(const Math::LineSegment& segment, const Model::PreparedPickMesh& mesh,
                                       const glm::mat4& entityWorld, double bestParameter)
        {
            const glm::mat4 meshWorld = entityWorld * mesh.modelMatrix;
            const auto worldBounds = mesh.bounds.transformed(meshWorld);
            if (!worldBounds)
                return std::nullopt;
            const auto entry = Math::intersectSegment(segment, *worldBounds);
            if (!entry || *entry > bestParameter)
                return std::nullopt;

            const glm::dmat3 linear(meshWorld);
            if (glm::determinant(linear) == 0.0)
                return std::nullopt;
            // 仿射逆变换保留线段参数。先减平移，再将端点变换到网格局部空间。
            const glm::dmat3 inverse = glm::inverse(linear);
            const glm::dvec3 translation(meshWorld[3]);
            const glm::dvec3 start = inverse * (glm::dvec3(segment.start) - translation);
            const glm::dvec3 end = inverse * (glm::dvec3(segment.end) - translation);

            std::optional<double> nearest;
            const auto& indices = mesh.indices;
            const auto& positions = mesh.positions;
            for (size_t index = 0; index + 2 < indices.size(); index += 3)
            {
                const auto hit = Math::intersectSegmentTriangle(start, end, positions[indices[index]],
                                                                positions[indices[index + 1]],
                                                                positions[indices[index + 2]]);
                if (hit && *hit <= bestParameter)
                {
                    bestParameter = *hit;
                    nearest = hit;
                }
            }
            return nearest;
        }
    }  // namespace

    Scene::Scene() : snapshotOwner_(gNextSnapshotOwner++) {}

    PlaySceneCopy Scene::cloneForPlay(std::optional<EntityId> target) const
    {
        if (target && !storage_.handles.contains(target->value()))
            throw Error::Exception(Error::Code::CONFIG, "Play target does not exist in the source scene");

        auto copy = std::make_unique<Scene>();
        copy->camera_ = camera_;
        copy->lighting_ = lighting_;
        copy->display_ = display_;
        copy->shadows_ = shadows_;
        copy->iblEnabled_ = iblEnabled_;
        copy->fxaaEnabled_ = fxaaEnabled_;
        copy->environmentPath_ = environmentPath_;

        std::unordered_map<uint64_t, EntityId> ids;
        ids.reserve(entityCount());
        for (size_t i = 0; i < entityCount(); ++i)
        {
            const auto source = entityAt(i);
            ids.emplace(source.id.value(), copy->createFromValues(snapshotOf(source)));
        }

        // 父级可能排在子级之后。完整复制后直接重映射已合法的层级，避免逐个回溯父链。
        copy->storage_.registry.view<Detail::EntityMetadata>().each([&](ECS::Entity, Detail::EntityMetadata& meta) {
            if (meta.parent.valid())
                meta.parent = ids.at(meta.parent.value());
        });
        return {std::move(copy), target ? ids.at(target->value()) : EntityId{}};
    }

    void Scene::EntityStorage::append(EntitySnapshot entity)
    {
        const auto handle = registry.create();
        try
        {
            registry.emplace<Detail::EntityMetadata>(
                handle, Detail::EntityMetadata{entity.id, std::move(entity.name), entity.parent, entity.visible});
            registry.emplace<Transform>(handle, std::move(entity.transform));
            if (entity.model)
                registry.emplace<Detail::ModelBinding>(
                    handle, Detail::ModelBinding{std::move(entity.model), std::move(entity.materialOverrides)});
            if (entity.light)
                registry.emplace<LightComponent>(handle, *entity.light);
            if (entity.camera)
                registry.emplace<CameraComponent>(handle, *entity.camera);
            if (entity.script)
                registry.emplace<ScriptComponent>(handle, *entity.script);
            handles.emplace(entity.id.value(), handle);
            order.push_back(entity.id);
        }
        catch (...)
        {
            // 组件池或索引扩容失败时，撤回未完整创建的实体。
            handles.erase(entity.id.value());
            registry.destroy(handle);
            throw;
        }
    }

    ECS::Entity Scene::EntityStorage::handle(EntityId id) const noexcept
    {
        const auto found = handles.find(id.value());
        return found == handles.end() ? ECS::Entity{} : found->second;
    }

    EntityView Scene::EntityStorage::read(ECS::Entity handle) const
    {
        const auto& metadata = registry.get<Detail::EntityMetadata>(handle);
        const auto* binding = registry.tryGet<Detail::ModelBinding>(handle);
        EntityView result{metadata.id, registry.get<Transform>(handle), metadata.visible, {}, metadata.name,
                          metadata.parent, {}, {}, {}};
        if (binding)
        {
            result.model = binding->model;
            result.materialOverrides = binding->materialOverrides;
        }
        if (const auto* light = registry.tryGet<LightComponent>(handle))
            result.light = *light;
        if (const auto* camera = registry.tryGet<CameraComponent>(handle))
            result.camera = *camera;
        if (const auto* script = registry.tryGet<ScriptComponent>(handle))
            result.script = *script;
        return result;
    }

    EntityId Scene::createEntity(std::shared_ptr<const Model::PreparedModel> model, Transform transform, bool visible,
                                 std::string name)
    {
        if (!validEntityName(name))
            throw Error::Exception(Error::Code::CONFIG, "Entity name must be UTF-8 without NUL");
        EntitySnapshot entity;
        entity.transform = std::move(transform);
        entity.visible = visible;
        entity.model = std::move(model);
        entity.name = std::move(name);
        return createFromValues(std::move(entity));
    }

    EntityId Scene::createFromValues(EntitySnapshot entity)
    {
        if (gNextEntityId == 0)
            throw Error::Exception(Error::Code::CONFIG, "EntityId space is exhausted");
        const EntityId id(gNextEntityId++);
        entity.id = id;
        storage_.append(std::move(entity));
        return id;
    }

    EntityId Scene::duplicateEntity(EntityId id)
    {
        const auto entity = lookup(id);
        if (!entity)
            return {};
        if (entity->light && !canAddLights(1))
            throw Error::Exception(Error::Code::CONFIG, "Scene local light limit reached");
        auto copy = snapshotOf(*entity);
        if (copy.camera)
            copy.camera->primary = false;
        return createFromValues(std::move(copy));
    }

    std::vector<EntitySnapshot> Scene::captureEntities() const
    {
        std::vector<EntitySnapshot> snapshot;
        snapshot.reserve(entityCount());
        for (size_t i = 0; i < entityCount(); ++i)
        {
            auto& entry = snapshot.emplace_back(snapshotOf(entityAt(i)));
            entry.sourceScene_ = snapshotOwner_;
            entry.capturedId_ = entry.id;
        }
        return snapshot;
    }

    void Scene::restoreEntities(std::span<const EntitySnapshot> entities)
    {
        std::unordered_map<uint64_t, size_t> idToIndex;
        idToIndex.reserve(entities.size());
        size_t lightCount = 0;
        bool hasPrimary = false;
        for (size_t i = 0; i < entities.size(); ++i)
        {
            const auto& entity = entities[i];
            if (entity.sourceScene_ != snapshotOwner_ || entity.id != entity.capturedId_)
                throw Error::Exception(Error::Code::CONFIG, "Entity restore requires original IDs from this scene");
            if (!validEntityName(entity.name))
                throw Error::Exception(Error::Code::CONFIG, "Entity name must be UTF-8 without NUL");
            if (!idToIndex.emplace(entity.id.value(), i).second)
                throw Error::Exception(Error::Code::CONFIG, "Entity restore requires unique EntityIds");
            if (entity.light)
            {
                if (!entity.light->valid())
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore requires valid light parameters");
                if (++lightCount > Render::MAX_LOCAL_LIGHTS)
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore exceeds local light limit");
            }
            if (entity.camera)
            {
                if (!entity.camera->perspective.valid())
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore requires a valid camera perspective");
                if (entity.camera->primary && hasPrimary)
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore has multiple primary cameras");
                hasPrimary |= entity.camera->primary;
            }
            if (entity.script)
            {
                const std::string normalized = Resource::normalizeScriptPath(entity.script->path);
                if (normalized != entity.script->path)
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore requires normalized script path");
            }
            if (!entity.materialOverrides.empty())
            {
                if (!entity.model)
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore material override requires a model");
                for (size_t a = 0; a < entity.materialOverrides.size(); ++a)
                {
                    const auto& ov = entity.materialOverrides[a].value;
                    if (!ov.valid())
                        throw Error::Exception(Error::Code::CONFIG, "Entity restore requires valid material override");
                    const auto* slot = entity.model->findMaterialSlot(ov.materialSlot);
                    if (!slot || slot->sourceDesc.shading != Render::ShadingMode::Pbr)
                        throw Error::Exception(Error::Code::CONFIG,
                                               "Entity restore material override requires a PBR model slot");
                    for (size_t b = a + 1; b < entity.materialOverrides.size(); ++b)
                    {
                        if (entity.materialOverrides[b].value.materialSlot == ov.materialSlot)
                            throw Error::Exception(Error::Code::CONFIG,
                                                   "Entity restore cannot contain duplicate material slot overrides");
                    }
                }
            }
        }

        // 在替换前校验整份快照的父级引用、自指与循环，允许父级位于子级之后。
        std::vector<uint8_t> visitState(entities.size(), 0);
        for (size_t i = 0; i < entities.size(); ++i)
        {
            if (visitState[i] == 2)
                continue;
            std::vector<size_t> chain;
            size_t current = i;
            while (visitState[current] == 0)
            {
                visitState[current] = 1;
                chain.push_back(current);
                const EntityId parent = entities[current].parent;
                if (!parent.valid())
                    break;
                if (parent == entities[current].id)
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore cannot parent an entity to itself");
                const auto found = idToIndex.find(parent.value());
                if (found == idToIndex.end())
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore requires existing parent EntityId");
                current = found->second;
                if (visitState[current] == 1)
                    throw Error::Exception(Error::Code::CONFIG, "Entity restore cannot contain parent cycles");
            }
            for (const size_t idx : chain)
                visitState[idx] = 2;
        }

        EntityStorage restored;
        restored.handles.reserve(entities.size());
        restored.order.reserve(entities.size());
        for (const auto& entity : entities)
            restored.append(entity);
        storage_ = std::move(restored);
    }

    size_t Scene::entityCount() const
    {
        return storage_.order.size();
    }

    EntityView Scene::entityAt(size_t index) const
    {
        return storage_.read(storage_.handles.at(storage_.order.at(index).value()));
    }

    std::optional<EntityView> Scene::lookup(EntityId id) const
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return std::nullopt;
        return storage_.read(handle);
    }

    bool Scene::setTransform(EntityId id, Transform transform)
    {
        auto* local = storage_.registry.tryGet<Transform>(storage_.handle(id));
        if (!local)
            return false;
        *local = std::move(transform);
        return true;
    }

    bool Scene::setVisible(EntityId id, bool visible)
    {
        auto* metadata = storage_.registry.tryGet<Detail::EntityMetadata>(storage_.handle(id));
        if (!metadata)
            return false;
        metadata->visible = visible;
        return true;
    }

    bool Scene::setName(EntityId id, std::string name)
    {
        auto* metadata = storage_.registry.tryGet<Detail::EntityMetadata>(storage_.handle(id));
        if (!metadata)
            return false;
        if (!validEntityName(name))
            throw Error::Exception(Error::Code::CONFIG, "Entity name must be UTF-8 without NUL");
        metadata->name = std::move(name);
        return true;
    }

    bool Scene::setModel(EntityId id, std::shared_ptr<const Model::PreparedModel> model)
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return false;
        if (!model)
        {
            storage_.registry.remove<Detail::ModelBinding>(handle);
            return true;
        }
        if (auto* binding = storage_.registry.tryGet<Detail::ModelBinding>(handle))
        {
            if (binding->model != model)
                binding->materialOverrides.clear();
            binding->model = std::move(model);
        }
        else
        {
            storage_.registry.emplace<Detail::ModelBinding>(handle, Detail::ModelBinding{std::move(model), {}});
        }
        return true;
    }

    bool Scene::setReloadedModel(EntityId id, std::shared_ptr<const Model::PreparedModel> model,
                                 std::vector<EntityMaterialOverride> overrides) noexcept
    {
        auto* binding = storage_.registry.tryGet<Detail::ModelBinding>(storage_.handle(id));
        if (!binding)
            return false;
        binding->materialOverrides = std::move(overrides);
        binding->model = std::move(model);
        return true;
    }

    bool Scene::setMaterialOverride(EntityId id, MaterialOverride overrideValue,
                                    std::shared_ptr<const Model::PreparedMaterialOverride> compiled)
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return false;
        if (!overrideValue.valid())
            throw Error::Exception(Error::Code::CONFIG, "Material override parameters are invalid");
        auto* binding = storage_.registry.tryGet<Detail::ModelBinding>(handle);
        if (!binding || !binding->model)
            throw Error::Exception(Error::Code::CONFIG, "Material override requires an entity model");
        const auto* slot = binding->model->findMaterialSlot(overrideValue.materialSlot);
        if (!slot)
            throw Error::Exception(Error::Code::CONFIG, "Material override slot does not exist on entity model");
        if (slot->sourceDesc.shading != Render::ShadingMode::Pbr)
            throw Error::Exception(Error::Code::CONFIG, "Material override is only supported on PBR slots");

        auto existing = std::ranges::find(binding->materialOverrides, overrideValue.materialSlot,
                                          [](const EntityMaterialOverride& entry) { return entry.value.materialSlot; });
        if (existing != binding->materialOverrides.end())
        {
            existing->value = overrideValue;
            existing->compiled = std::move(compiled);
        }
        else
        {
            binding->materialOverrides.push_back({overrideValue, std::move(compiled)});
            std::ranges::sort(binding->materialOverrides,
                              [](const EntityMaterialOverride& a, const EntityMaterialOverride& b) {
                                  return a.value.materialSlot < b.value.materialSlot;
                              });
        }
        return true;
    }

    bool Scene::clearMaterialOverride(EntityId id, uint32_t materialSlot)
    {
        auto* binding = storage_.registry.tryGet<Detail::ModelBinding>(storage_.handle(id));
        if (!binding)
            return false;
        return std::erase_if(binding->materialOverrides,
                             [materialSlot](const EntityMaterialOverride& entry) {
                                 return entry.value.materialSlot == materialSlot;
                             }) != 0;
    }

    bool Scene::clearMaterialOverrides(EntityId id)
    {
        auto* binding = storage_.registry.tryGet<Detail::ModelBinding>(storage_.handle(id));
        if (!binding || binding->materialOverrides.empty())
            return false;
        binding->materialOverrides.clear();
        return true;
    }

    size_t Scene::lightCount() const noexcept
    {
        return storage_.registry.components<LightComponent>().size();
    }

    bool Scene::canAddLights(size_t count) const noexcept
    {
        const size_t current = lightCount();
        return current <= Render::MAX_LOCAL_LIGHTS && count <= Render::MAX_LOCAL_LIGHTS - current;
    }

    bool Scene::setLight(EntityId id, LightComponent light)
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return false;
        if (!light.valid())
            throw Error::Exception(Error::Code::CONFIG, "Light component parameters are invalid");
        if (auto* existing = storage_.registry.tryGet<LightComponent>(handle))
        {
            *existing = light;
            return true;
        }
        if (!canAddLights(1))
            throw Error::Exception(Error::Code::CONFIG, "Scene local light limit reached");
        storage_.registry.emplace<LightComponent>(handle, light);
        return true;
    }

    bool Scene::removeLight(EntityId id)
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return false;
        return storage_.registry.remove<LightComponent>(handle);
    }

    bool Scene::setCameraComponent(EntityId id, CameraComponent camera)
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return false;
        if (!camera.perspective.valid())
            throw Error::Exception(Error::Code::CONFIG, "Invalid entity camera perspective");

        auto& registry = storage_.registry;
        if (auto* existing = registry.tryGet<CameraComponent>(handle))
            *existing = camera;
        else
            registry.emplace<CameraComponent>(handle, camera);
        if (camera.primary)
            registry.view<CameraComponent>().each([handle](ECS::Entity entity, CameraComponent& component) {
                component.primary = entity == handle;
            });
        return true;
    }

    bool Scene::removeCameraComponent(EntityId id)
    {
        return storage_.registry.remove<CameraComponent>(storage_.handle(id));
    }

    bool Scene::setScriptComponent(EntityId id, std::string_view path)
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return false;
        std::string normalized = Resource::normalizeScriptPath(path);
        auto& registry = storage_.registry;
        if (auto* existing = registry.tryGet<ScriptComponent>(handle))
            existing->path = std::move(normalized);
        else
            registry.emplace<ScriptComponent>(handle, ScriptComponent{std::move(normalized)});
        return true;
    }

    bool Scene::removeScriptComponent(EntityId id)
    {
        return storage_.registry.remove<ScriptComponent>(storage_.handle(id));
    }

    std::optional<Camera> Scene::primaryCamera() const
    {
        std::optional<Camera> result;
        storage_.registry.view<CameraComponent>().each([&](ECS::Entity handle, const CameraComponent& camera) {
            if (!camera.primary)
                return;
            const auto& local = storage_.registry.get<Transform>(handle);
            const auto parent = storage_.registry.get<Detail::EntityMetadata>(handle).parent;
            result.emplace(glm::vec3(composeWorld(local, parent)[3]), glm::quat(composeWorldRotation(local, parent)),
                           camera.perspective);
        });
        return result;
    }

    bool Scene::setParent(EntityId id, EntityId parent)
    {
        auto* metadata = storage_.registry.tryGet<Detail::EntityMetadata>(storage_.handle(id));
        if (!metadata)
            return false;
        if (metadata->parent == parent)
            return true;
        if (parent.valid())
        {
            EntityId cursor = parent;
            for (size_t steps = 0; cursor.valid() && steps < entityCount(); ++steps)
            {
                if (cursor == id)
                    return false;
                const auto* ancestor = storage_.registry.tryGet<Detail::EntityMetadata>(storage_.handle(cursor));
                if (!ancestor)
                    return false;
                cursor = ancestor->parent;
            }
        }
        metadata->parent = parent;
        return true;
    }

    bool Scene::hasChildren(EntityId id) const
    {
        if (!id.valid())
            return false;
        const auto metadata = storage_.registry.components<Detail::EntityMetadata>();
        return std::ranges::find(metadata, id, &Detail::EntityMetadata::parent) != metadata.end();
    }

    std::optional<glm::mat4> Scene::worldMatrix(EntityId id) const
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return std::nullopt;
        return composeWorld(storage_.registry.get<Transform>(handle),
                            storage_.registry.get<Detail::EntityMetadata>(handle).parent);
    }

    glm::mat4 Scene::worldMatrix(const EntityView& entity) const
    {
        return composeWorld(entity.transform, entity.parent);
    }

    glm::mat4 Scene::composeWorld(const Transform& local, EntityId parent) const
    {
        glm::mat4 result = local.matrix();
        // 设置父级和恢复快照时已验证父链存在且无环。
        while (parent.valid())
        {
            const auto handle = storage_.handle(parent);
            result = storage_.registry.get<Transform>(handle).matrix() * result;
            parent = storage_.registry.get<Detail::EntityMetadata>(handle).parent;
        }
        return result;
    }

    std::optional<glm::dquat> Scene::worldRotation(EntityId id) const
    {
        const auto handle = storage_.handle(id);
        if (handle == ECS::Entity{})
            return std::nullopt;
        return composeWorldRotation(storage_.registry.get<Transform>(handle),
                                    storage_.registry.get<Detail::EntityMetadata>(handle).parent);
    }

    glm::dquat Scene::worldRotation(const EntityView& entity) const
    {
        return composeWorldRotation(entity.transform, entity.parent);
    }

    glm::dquat Scene::composeWorldRotation(const Transform& local, EntityId parent) const
    {
        glm::dquat rotation = glm::normalize(glm::dquat(local.rotation()));
        // 设置父级和恢复快照时已验证父链存在且无环。
        while (parent.valid())
        {
            const auto handle = storage_.handle(parent);
            rotation = glm::normalize(glm::dquat(storage_.registry.get<Transform>(handle).rotation()) * rotation);
            parent = storage_.registry.get<Detail::EntityMetadata>(handle).parent;
        }
        return glm::normalize(rotation);
    }

    bool Scene::destroyEntity(EntityId id)
    {
        const auto found = storage_.handles.find(id.value());
        if (found == storage_.handles.end() || hasChildren(id))
            return false;
        storage_.registry.destroy(found->second);
        storage_.handles.erase(found);
        std::erase(storage_.order, id);
        return true;
    }

    void Scene::clear()
    {
        storage_.registry.clear();
        storage_.handles.clear();
        storage_.order.clear();
    }

    std::optional<PickHit> Scene::pick(const Math::LineSegment& segment) const
    {
        std::optional<PickHit> nearest;
        for (size_t index = 0; index < entityCount(); ++index)
        {
            const auto entity = entityAt(index);
            if (!entity.visible || !entity.model || !entity.model->bounds())
                continue;
            const auto world = worldMatrix(entity);
            const auto bounds = entity.model->bounds()->transformed(world);
            if (!bounds)
                continue;
            const auto entry = Math::intersectSegment(segment, *bounds);
            double bestParameter = nearest ? nearest->parameter : 1.0;
            if (!entry || *entry > bestParameter)
                continue;

            std::optional<double> hit;
            const auto& meshes = entity.model->pickMeshes();
            if (meshes.empty())
                hit = entry;
            for (const auto& mesh : meshes)
            {
                if (const auto meshHit = pickMesh(segment, mesh, world, bestParameter))
                {
                    bestParameter = *meshHit;
                    hit = meshHit;
                }
            }
            if (hit && (!nearest || *hit < nearest->parameter ||
                        (*hit == nearest->parameter && entity.id.value() < nearest->id.value())))
                nearest = PickHit{entity.id, *hit};
        }
        return nearest;
    }

    std::optional<PickHit> Scene::pick(Render::FrameExtent extent, glm::vec2 position) const
    {
        const auto segment = camera_.viewportSegment(extent, position);
        return segment ? pick(*segment) : std::nullopt;
    }

    const Camera& Scene::camera() const
    {
        return camera_;
    }

    void Scene::setCamera(Camera camera)
    {
        camera_ = std::move(camera);
    }

    const Render::Lighting& Scene::lighting() const
    {
        return lighting_;
    }

    void Scene::setLighting(Render::Lighting lighting)
    {
        if (!lighting.valid())
            throw Error::Exception(Error::Code::CONFIG,
                                   "Scene lighting requires a finite nonzero direction, RGB and "
                                   "ambient in [0, 1], and nonnegative finite intensity");
        if (!lighting.localLights.empty())
            throw Error::Exception(Error::Code::CONFIG,
                                   "Scene global lighting cannot contain local lights; attach LightComponent to entities");
        lighting_ = std::move(lighting);
    }

    const Render::DisplaySettings& Scene::display() const
    {
        return display_;
    }

    std::string normalizeEnvironmentPath(std::string_view path)
    {
        if (path.empty())
            return {};
        const auto invalid = [] {
            throw Error::Exception(Error::Code::CONFIG, "Environment path must be a relative UTF-8 asset path");
        };
        if (path.front() == '/' || path.front() == '\\' || path.back() == '/' || path.back() == '\\' ||
            path.find(':') != std::string_view::npos || path.find('\0') != std::string_view::npos ||
            !Utils::Utf8::isValid(path))
            invalid();
        auto key = Resource::canonicalizeResourceKey(path);
        if (key.empty() || key == ".")
            invalid();
        return key;
    }

    void Scene::setEnvironmentPath(std::string_view path)
    {
        environmentPath_ = normalizeEnvironmentPath(path);
    }

    void Scene::setDisplay(Render::DisplaySettings display)
    {
        if (!display.valid())
            throw Error::Exception(Error::Code::CONFIG,
                                   "Scene display requires valid tone mapping mode and finite exposureEv in [-8, 8]");
        display_ = display;
    }

    void Scene::setShadows(Render::ShadowSettings shadows)
    {
        Render::validateShadowSettings(shadows);
        shadows_ = shadows;
    }
}  // namespace Incubator::Scene
