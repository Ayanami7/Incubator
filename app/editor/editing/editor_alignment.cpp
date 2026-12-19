#include "app/editor/editing/editor_alignment.h"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <unordered_set>

#include "runtime/core/math/aabb.h"
#include "runtime/model/prepared_model.h"
#include "runtime/scene/scene.h"

namespace Incubator::Editor
{
    namespace
    {
        constexpr float kEpsilon = 1e-5f;
        constexpr float kMinDeterminant = 1e-8f;

        bool isFiniteVec3(const glm::vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        int axisIndex(AlignAxis axis) noexcept
        {
            switch (axis)
            {
                case AlignAxis::X: return 0;
                case AlignAxis::Y: return 1;
                case AlignAxis::Z: return 2;
            }
            return 1;
        }

        struct EntityBoundInfo
        {
            Scene::EntityId id;
            const Scene::Entity* entity = nullptr;
            Math::Aabb worldAabb{};
        };

        std::optional<EntityBoundInfo> computeEntityWorldAabb(const Scene::Scene& scene, Scene::EntityId id,
                                                              const LocalBoundsResolver& boundsResolver)
        {
            const auto* entity = scene.find(id);
            if (!entity)
                return std::nullopt;
            const auto worldMat = scene.worldMatrix(id);
            if (!worldMat)
                return std::nullopt;
            const glm::vec3 worldPos((*worldMat)[3]);
            if (!isFiniteVec3(worldPos))
                return std::nullopt;

            Math::Aabb aabb(worldPos, worldPos);
            const std::optional<Math::Aabb> localBounds = boundsResolver
                                                              ? boundsResolver(*entity)
                                                              : (entity->model ? entity->model->bounds() : std::nullopt);
            if (localBounds)
            {
                const auto transformed = localBounds->transformed(*worldMat);
                if (!transformed || !isFiniteVec3(transformed->min) || !isFiniteVec3(transformed->max))
                    return std::nullopt;
                aabb = *transformed;
            }
            return EntityBoundInfo{id, entity, aabb};
        }

        std::optional<Scene::Transform> applyWorldDelta(const Scene::Scene& scene, const Scene::Entity& entity,
                                                        const glm::vec3& deltaWorld)
        {
            if (!isFiniteVec3(deltaWorld) || glm::length(deltaWorld) <= kEpsilon)
                return std::nullopt;

            glm::vec3 localDelta = deltaWorld;
            if (entity.parent.valid() && scene.find(entity.parent) != nullptr)
            {
                const auto parentWorld = scene.worldMatrix(entity.parent);
                if (!parentWorld)
                    return std::nullopt;
                const float det = glm::determinant(*parentWorld);
                if (!std::isfinite(det) || std::abs(det) <= kMinDeterminant)
                    return std::nullopt;
                localDelta = glm::vec3(glm::inverse(*parentWorld) * glm::vec4(deltaWorld, 0.0f));
                if (!isFiniteVec3(localDelta))
                    return std::nullopt;
            }

            const glm::vec3 nextPos = entity.transform.position() + localDelta;
            if (!isFiniteVec3(nextPos))
                return std::nullopt;

            Scene::Transform updated = entity.transform;
            updated.setPosition(nextPos);
            return updated;
        }

        float boundCoordinate(const Math::Aabb& aabb, int axis, AlignMode mode) noexcept
        {
            switch (mode)
            {
                case AlignMode::Min: return aabb.min[axis];
                case AlignMode::Center: return (aabb.min[axis] + aabb.max[axis]) * 0.5f;
                case AlignMode::Max: return aabb.max[axis];
            }
            return (aabb.min[axis] + aabb.max[axis]) * 0.5f;
        }

        std::vector<EntityBoundInfo> collectTopLevelBounds(const Scene::Scene& scene,
                                                           std::span<const Scene::EntityId> selected,
                                                           const LocalBoundsResolver& boundsResolver)
        {
            const auto topLevel = filterTopLevelSelectedEntities(scene, selected);
            std::vector<EntityBoundInfo> result;
            result.reserve(topLevel.size());
            for (const auto id : topLevel)
            {
                if (auto info = computeEntityWorldAabb(scene, id, boundsResolver))
                    result.push_back(*info);
            }
            return result;
        }
    }  // namespace

    std::vector<Scene::EntityId> filterTopLevelSelectedEntities(const Scene::Scene& scene,
                                                                std::span<const Scene::EntityId> selected)
    {
        std::unordered_set<uint64_t> selectedSet;
        selectedSet.reserve(selected.size());
        for (const auto id : selected)
        {
            if (id.valid() && scene.find(id) != nullptr)
                selectedSet.insert(id.value());
        }

        std::vector<Scene::EntityId> result;
        result.reserve(selectedSet.size());
        std::unordered_set<uint64_t> emitted;
        const size_t maxDepth = scene.entities().size() + 1;

        for (const auto id : selected)
        {
            if (!id.valid() || !selectedSet.contains(id.value()) || emitted.contains(id.value()))
                continue;
            const auto* entity = scene.find(id);
            if (!entity)
                continue;

            bool hasSelectedAncestor = false;
            Scene::EntityId cursor = entity->parent;
            for (size_t depth = 0; cursor.valid() && depth < maxDepth; ++depth)
            {
                if (selectedSet.contains(cursor.value()))
                {
                    hasSelectedAncestor = true;
                    break;
                }
                const auto* parentNode = scene.find(cursor);
                cursor = parentNode ? parentNode->parent : Scene::EntityId{};
            }
            if (!hasSelectedAncestor)
            {
                result.push_back(id);
                emitted.insert(id.value());
            }
        }
        return result;
    }

    std::vector<TransformUpdate> computeSnapToGround(const Scene::Scene& scene,
                                                     std::span<const Scene::EntityId> selected,
                                                     float groundY,
                                                     const LocalBoundsResolver& boundsResolver)
    {
        std::vector<TransformUpdate> updates;
        if (!std::isfinite(groundY))
            return updates;

        const auto infos = collectTopLevelBounds(scene, selected, boundsResolver);
        updates.reserve(infos.size());
        for (const auto& info : infos)
        {
            const float deltaY = groundY - info.worldAabb.min.y;
            if (!std::isfinite(deltaY) || std::abs(deltaY) <= kEpsilon)
                continue;
            if (auto updated = applyWorldDelta(scene, *info.entity, glm::vec3(0.0f, deltaY, 0.0f)))
                updates.push_back({info.id, *updated});
        }
        return updates;
    }

    std::vector<TransformUpdate> computeAlignEntities(const Scene::Scene& scene,
                                                      std::span<const Scene::EntityId> selected,
                                                      Scene::EntityId primary,
                                                      AlignAxis axis,
                                                      AlignMode mode,
                                                      AlignReference reference,
                                                      const LocalBoundsResolver& boundsResolver)
    {
        std::vector<TransformUpdate> updates;
        const auto infos = collectTopLevelBounds(scene, selected, boundsResolver);
        if (infos.size() < 2u)
            return updates;

        const int c = axisIndex(axis);
        bool hasPrimaryAnchor = false;
        float anchor = 0.0f;
        if (reference == AlignReference::Primary && primary.valid())
        {
            for (const auto& info : infos)
            {
                if (info.id == primary)
                {
                    anchor = boundCoordinate(info.worldAabb, c, mode);
                    hasPrimaryAnchor = true;
                    break;
                }
            }
        }

        if (!hasPrimaryAnchor)
        {
            float combinedMin = infos.front().worldAabb.min[c];
            float combinedMax = infos.front().worldAabb.max[c];
            for (size_t i = 1; i < infos.size(); ++i)
            {
                combinedMin = std::min(combinedMin, infos[i].worldAabb.min[c]);
                combinedMax = std::max(combinedMax, infos[i].worldAabb.max[c]);
            }
            if (mode == AlignMode::Min)
                anchor = combinedMin;
            else if (mode == AlignMode::Max)
                anchor = combinedMax;
            else
                anchor = (combinedMin + combinedMax) * 0.5f;
        }

        updates.reserve(infos.size());
        for (const auto& info : infos)
        {
            const float current = boundCoordinate(info.worldAabb, c, mode);
            const float delta = anchor - current;
            if (!std::isfinite(delta) || std::abs(delta) <= kEpsilon)
                continue;
            glm::vec3 deltaWorld(0.0f);
            deltaWorld[c] = delta;
            if (auto updated = applyWorldDelta(scene, *info.entity, deltaWorld))
                updates.push_back({info.id, *updated});
        }
        return updates;
    }

    std::vector<TransformUpdate> computeDistributeEntities(const Scene::Scene& scene,
                                                           std::span<const Scene::EntityId> selected,
                                                           AlignAxis axis,
                                                           const LocalBoundsResolver& boundsResolver)
    {
        std::vector<TransformUpdate> updates;
        auto infos = collectTopLevelBounds(scene, selected, boundsResolver);
        if (infos.size() < 3u)
            return updates;

        const int c = axisIndex(axis);
        std::sort(infos.begin(), infos.end(), [c](const EntityBoundInfo& a, const EntityBoundInfo& b) {
            const float ca = boundCoordinate(a.worldAabb, c, AlignMode::Center);
            const float cb = boundCoordinate(b.worldAabb, c, AlignMode::Center);
            if (ca != cb)
                return ca < cb;
            return a.id.value() < b.id.value();
        });

        const float firstCenter = boundCoordinate(infos.front().worldAabb, c, AlignMode::Center);
        const float lastCenter = boundCoordinate(infos.back().worldAabb, c, AlignMode::Center);
        const float span = lastCenter - firstCenter;
        if (!std::isfinite(span) || std::abs(span) <= kEpsilon)
            return updates;

        const float divisor = static_cast<float>(infos.size() - 1u);
        for (size_t i = 1; i + 1 < infos.size(); ++i)
        {
            const float currentCenter = boundCoordinate(infos[i].worldAabb, c, AlignMode::Center);
            const float targetCenter = firstCenter + span * (static_cast<float>(i) / divisor);
            const float delta = targetCenter - currentCenter;
            if (!std::isfinite(delta) || std::abs(delta) <= kEpsilon)
                continue;
            glm::vec3 deltaWorld(0.0f);
            deltaWorld[c] = delta;
            if (auto updated = applyWorldDelta(scene, *infos[i].entity, deltaWorld))
                updates.push_back({infos[i].id, *updated});
        }
        return updates;
    }
}  // namespace Incubator::Editor
