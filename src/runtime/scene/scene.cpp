#include "runtime/scene/scene.h"

#include "runtime/core/utils/utf8.h"
#include "runtime/resource/resource_id.h"

#include <algorithm>
#include <cstdint>
#include <glm/mat3x3.hpp>
#include <limits>
#include <unordered_map>
#include <utility>

#include "runtime/core/error/error.h"
#include "runtime/model/prepared_model.h"

namespace Incubator::Scene
{
    namespace
    {
        // 所有 Scene 共用一个计数器。Scene 操作遵循 Runtime 的主线程约定。
        uint64_t gNextEntityId = 1;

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

    EntityId Scene::createEntity(std::shared_ptr<const Model::PreparedModel> model, Transform transform, bool visible,
                                 std::string name)
    {
        if (!validEntityName(name))
            throw Error::Exception(Error::Code::CONFIG, "Entity name must be UTF-8 without NUL");
        if (gNextEntityId == 0)
            throw Error::Exception(Error::Code::CONFIG, "EntityId space is exhausted");
        const EntityId id(gNextEntityId++);
        entityIndices_.reserve(entities_.size() + 1);
        entities_.push_back({id, std::move(transform), visible, std::move(model), std::move(name)});
        entityIndices_.emplace(id.value(), entities_.size() - 1);
        return id;
    }

    EntityId Scene::duplicateEntity(EntityId id)
    {
        const auto entity = lookup(id);
        if (!entity)
            return {};
        const auto parent = entity->parent;
        std::vector<EntityMaterialOverride> overrides(entity->materialOverrides.begin(), entity->materialOverrides.end());
        const auto created = createEntity(entity->model, entity->transform, entity->visible, entity->name);
        findMutable(created)->materialOverrides = std::move(overrides);
        if (parent.valid())
            setParent(created, parent);
        return created;
    }

    std::vector<EntitySnapshot> Scene::captureEntities() const
    {
        return entities_;
    }

    void Scene::restoreEntities(std::span<const EntitySnapshot> entities)
    {
        std::unordered_map<uint64_t, size_t> idToIndex;
        idToIndex.reserve(entities.size());
        uint64_t maxId = 0;
        for (size_t i = 0; i < entities.size(); ++i)
        {
            const auto& entity = entities[i];
            if (!entity.id.valid())
                throw Error::Exception(Error::Code::CONFIG, "Entity restore requires valid EntityId");
            if (!validEntityName(entity.name))
                throw Error::Exception(Error::Code::CONFIG, "Entity name must be UTF-8 without NUL");
            if (!idToIndex.emplace(entity.id.value(), i).second)
                throw Error::Exception(Error::Code::CONFIG, "Entity restore requires unique EntityIds");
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
            maxId = std::max(maxId, entity.id.value());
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

        std::vector<EntitySnapshot> restored(entities.begin(), entities.end());
        entities_ = std::move(restored);
        entityIndices_ = std::move(idToIndex);
        if (maxId > 0 && (gNextEntityId == 0 || maxId >= gNextEntityId))
        {
            gNextEntityId = (maxId == std::numeric_limits<uint64_t>::max()) ? 0 : (maxId + 1);
        }
    }

    size_t Scene::entityCount() const
    {
        return entities_.size();
    }

    EntityView Scene::entityAt(size_t index) const
    {
        const auto& entity = entities_.at(index);
        return {entity.id, entity.transform, entity.visible, entity.model, entity.name, entity.parent,
                entity.materialOverrides};
    }

    std::optional<EntityView> Scene::lookup(EntityId id) const
    {
        const auto found = entityIndices_.find(id.value());
        if (found == entityIndices_.end())
            return std::nullopt;
        return entityAt(found->second);
    }

    const Entity* Scene::find(EntityId id) const
    {
        if (!id.valid())
            return nullptr;
        const auto found = entityIndices_.find(id.value());
        return found == entityIndices_.end() ? nullptr : &entities_[found->second];
    }

    Entity* Scene::findMutable(EntityId id)
    {
        if (!id.valid())
            return nullptr;
        const auto found = entityIndices_.find(id.value());
        return found == entityIndices_.end() ? nullptr : &entities_[found->second];
    }

    bool Scene::setTransform(EntityId id, Transform transform)
    {
        auto* entity = findMutable(id);
        if (!entity)
            return false;
        entity->transform = std::move(transform);
        return true;
    }

    bool Scene::setVisible(EntityId id, bool visible)
    {
        auto* entity = findMutable(id);
        if (!entity)
            return false;
        entity->visible = visible;
        return true;
    }

    bool Scene::setName(EntityId id, std::string name)
    {
        auto* entity = findMutable(id);
        if (!entity)
            return false;
        if (!validEntityName(name))
            throw Error::Exception(Error::Code::CONFIG, "Entity name must be UTF-8 without NUL");
        entity->name = std::move(name);
        return true;
    }

    bool Scene::setModel(EntityId id, std::shared_ptr<const Model::PreparedModel> model)
    {
        auto* entity = findMutable(id);
        if (!entity)
            return false;
        if (entity->model != model)
            entity->materialOverrides.clear();
        entity->model = std::move(model);
        return true;
    }

    bool Scene::setReloadedModel(EntityId id, std::shared_ptr<const Model::PreparedModel> model,
                                 std::vector<EntityMaterialOverride> overrides) noexcept
    {
        auto* entity = findMutable(id);
        if (!entity)
            return false;
        entity->materialOverrides = std::move(overrides);
        entity->model = std::move(model);
        return true;
    }

    bool Scene::setMaterialOverride(EntityId id, MaterialOverride overrideValue,
                                    std::shared_ptr<const Model::PreparedMaterialOverride> compiled)
    {
        auto* entity = findMutable(id);
        if (!entity)
            return false;
        if (!overrideValue.valid())
            throw Error::Exception(Error::Code::CONFIG, "Material override parameters are invalid");
        if (!entity->model)
            throw Error::Exception(Error::Code::CONFIG, "Material override requires an entity model");
        const auto* slot = entity->model->findMaterialSlot(overrideValue.materialSlot);
        if (!slot)
            throw Error::Exception(Error::Code::CONFIG, "Material override slot does not exist on entity model");
        if (slot->sourceDesc.shading != Render::ShadingMode::Pbr)
            throw Error::Exception(Error::Code::CONFIG, "Material override is only supported on PBR slots");

        auto existing = std::ranges::find(entity->materialOverrides, overrideValue.materialSlot,
                                          [](const EntityMaterialOverride& entry) { return entry.value.materialSlot; });
        if (existing != entity->materialOverrides.end())
        {
            existing->value = overrideValue;
            existing->compiled = std::move(compiled);
        }
        else
        {
            entity->materialOverrides.push_back({overrideValue, std::move(compiled)});
            std::ranges::sort(entity->materialOverrides,
                              [](const EntityMaterialOverride& a, const EntityMaterialOverride& b) {
                                  return a.value.materialSlot < b.value.materialSlot;
                              });
        }
        return true;
    }

    bool Scene::clearMaterialOverride(EntityId id, uint32_t materialSlot)
    {
        auto* entity = findMutable(id);
        if (!entity)
            return false;
        return std::erase_if(entity->materialOverrides,
                             [materialSlot](const EntityMaterialOverride& entry) {
                                 return entry.value.materialSlot == materialSlot;
                             }) != 0;
    }

    bool Scene::clearMaterialOverrides(EntityId id)
    {
        auto* entity = findMutable(id);
        if (!entity || entity->materialOverrides.empty())
            return false;
        entity->materialOverrides.clear();
        return true;
    }

    bool Scene::setParent(EntityId id, EntityId parent)
    {
        auto* entity = findMutable(id);
        if (!entity)
            return false;
        if (entity->parent == parent)
            return true;
        if (parent.valid())
        {
            EntityId cursor = parent;
            for (size_t steps = 0; cursor.valid() && steps < entityCount(); ++steps)
            {
                if (cursor == id)
                    return false;
                const auto ancestor = lookup(cursor);
                if (!ancestor)
                    return false;
                cursor = ancestor->parent;
            }
        }
        entity->parent = parent;
        return true;
    }

    bool Scene::hasChildren(EntityId id) const
    {
        if (!id.valid())
            return false;
        for (size_t i = 0; i < entityCount(); ++i)
            if (entityAt(i).parent == id)
                return true;
        return false;
    }

    std::optional<glm::mat4> Scene::worldMatrix(EntityId id) const
    {
        const auto entity = lookup(id);
        if (!entity)
            return std::nullopt;
        glm::mat4 result = entity->transform.matrix();
        EntityId cursor = entity->parent;
        for (size_t steps = 0; cursor.valid() && steps < entityCount(); ++steps)
        {
            const auto parent = lookup(cursor);
            if (!parent)
                break;
            result = parent->transform.matrix() * result;
            cursor = parent->parent;
        }
        return result;
    }

    bool Scene::destroyEntity(EntityId id)
    {
        if (!id.valid() || hasChildren(id))
            return false;
        const auto found = entityIndices_.find(id.value());
        if (found == entityIndices_.end())
            return false;
        const size_t index = found->second;
        entities_.erase(entities_.begin() + static_cast<std::ptrdiff_t>(index));
        entityIndices_.erase(found);
        for (size_t i = index; i < entities_.size(); ++i)
            entityIndices_[entities_[i].id.value()] = i;
        return true;
    }

    void Scene::clear()
    {
        entities_.clear();
        entityIndices_.clear();
    }

    std::span<const Entity> Scene::entities() const
    {
        return entities_;
    }

    std::optional<PickHit> Scene::pick(const Math::LineSegment& segment) const
    {
        std::optional<PickHit> nearest;
        for (size_t index = 0; index < entityCount(); ++index)
        {
            const auto entity = entityAt(index);
            if (!entity.visible || !entity.model || !entity.model->bounds())
                continue;
            const auto world = worldMatrix(entity.id);
            if (!world)
                continue;
            const auto bounds = entity.model->bounds()->transformed(*world);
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
                if (const auto meshHit = pickMesh(segment, mesh, *world, bestParameter))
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
        lighting_ = lighting;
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
