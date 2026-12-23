#include "runtime/scene/scene_description.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <utility>

#include "runtime/core/error/error.h"
#include "runtime/model/prepared_model.h"
#include "runtime/resource/script_source.h"
#include "runtime/scene/scene.h"

namespace Incubator::Scene
{
    std::optional<HierarchyValidationError> findInvalidParentHierarchy(std::span<const EntityDescription> entities)
    {
        for (size_t i = 0; i < entities.size(); ++i)
        {
            const auto& parent = entities[i].parent;
            if (!parent)
                continue;
            if (*parent >= entities.size())
                return HierarchyValidationError{i, "parent index out of range"};
            if (*parent == i)
                return HierarchyValidationError{i, "entity cannot parent itself"};
        }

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
                if (!entities[current].parent)
                    break;
                const size_t next = *entities[current].parent;
                if (visitState[next] == 1)
                    return HierarchyValidationError{i, "parent cycle detected"};
                current = next;
            }
            for (const size_t idx : chain)
                visitState[idx] = 2;
        }
        return std::nullopt;
    }

    bool SceneDescription::valid() const noexcept
    {
        try
        {
            if (normalizeEnvironmentPath(environmentPath) != environmentPath)
                return false;
        }
        catch (const Error::Exception&)
        {
            return false;
        }
        size_t entityLightCount = 0;
        bool hasPrimary = false;
        for (const auto& entity : entities)
        {
            if (!validEntityName(entity.name))
                return false;
            if (!entity.materialOverrides.empty() && !entity.model)
                return false;
            if (entity.light && (!entity.light->valid() || ++entityLightCount > Render::MAX_LOCAL_LIGHTS))
                return false;
            if (entity.camera)
            {
                if (!entity.camera->perspective.valid() || (entity.camera->primary && hasPrimary))
                    return false;
                hasPrimary |= entity.camera->primary;
            }
            if (entity.script)
            {
                try
                {
                    if (Resource::normalizeScriptPath(entity.script->path) != entity.script->path)
                        return false;
                }
                catch (const Error::Exception&)
                {
                    return false;
                }
            }
            for (size_t i = 0; i < entity.materialOverrides.size(); ++i)
            {
                if (!entity.materialOverrides[i].valid())
                    return false;
                for (size_t j = i + 1; j < entity.materialOverrides.size(); ++j)
                {
                    if (entity.materialOverrides[i].materialSlot == entity.materialOverrides[j].materialSlot)
                        return false;
                }
            }
        }
        return lighting.localLights.empty() && lighting.valid() && display.valid() && shadows.valid() &&
               std::ranges::all_of(clearColor,
                                   [](float value) { return std::isfinite(value) && value >= 0.0f && value <= 1.0f; }) &&
               !findInvalidParentHierarchy(entities).has_value();
    }

    SceneDescription captureScene(const Scene& scene, std::array<float, 4> clearColor)
    {
        SceneDescription result;
        result.camera = scene.camera();
        result.lighting = scene.lighting();
        result.display = scene.display();
        result.shadows = scene.shadows();
        result.iblEnabled = scene.iblEnabled();
        result.fxaaEnabled = scene.fxaaEnabled();
        result.environmentPath = scene.environmentPath();
        result.clearColor = clearColor;
        if (!result.valid())
            throw Error::Exception(Error::Code::CONFIG, "Scene background must contain finite values in [0, 1]");
        const size_t count = scene.entityCount();
        std::unordered_map<uint64_t, size_t> idToIndex;
        idToIndex.reserve(count);
        for (size_t i = 0; i < count; ++i)
            idToIndex.emplace(scene.entityAt(i).id.value(), i);

        result.entities.reserve(count);
        for (size_t i = 0; i < count; ++i)
        {
            const auto entity = scene.entityAt(i);
            std::optional<Model::ModelReference> model;
            if (entity.model)
                model = entity.model->source();
            std::optional<size_t> parentIndex;
            if (entity.parent.valid())
                parentIndex = idToIndex.at(entity.parent.value());
            std::vector<MaterialOverride> overrides;
            overrides.reserve(entity.materialOverrides.size());
            for (const auto& entry : entity.materialOverrides)
                overrides.push_back(entry.value);
            std::ranges::sort(overrides, {}, &MaterialOverride::materialSlot);
            result.entities.push_back({std::move(model), entity.transform, entity.visible, entity.name, parentIndex,
                                       std::move(overrides), entity.light, entity.camera, entity.script});
        }
        return result;
    }
}  // namespace Incubator::Scene
