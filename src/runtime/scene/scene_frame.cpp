#include "runtime/scene/scene_frame.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "runtime/model/prepared_model.h"
#include "runtime/scene/frustum.h"
#include "runtime/scene/scene.h"

namespace Incubator::Scene
{
    Render::FrameInput SceneFrame::input() const&
    {
        Render::FrameInput result{extent, camera, draws, lighting, shadow, shadowDraws, display, iblEnabled};
        result.spotShadowResolution = spotShadowResolution;
        result.spotShadowDepthBias = spotShadowDepthBias;
        result.spotShadowNormalBias = spotShadowNormalBias;
        result.outlineDraws = outlineDraws;
        return result;
    }

    Render::Lighting extractSceneLighting(const Scene& scene)
    {
        const auto& global = scene.lighting();
        Render::Lighting result;
        result.direction = global.direction;
        result.color = global.color;
        result.intensity = global.intensity;
        result.ambient = global.ambient;
        const size_t count = scene.entityCount();
        result.localLights.reserve(scene.lightCount());
        for (size_t i = 0; i < count; ++i)
        {
            const auto entity = scene.entityAt(i);
            if (!entity.light)
                continue;
            const auto& light = *entity.light;
            const glm::mat4 world = scene.worldMatrix(entity);
            const glm::dquat rotation = scene.worldRotation(entity);
            const glm::dvec3 direction = glm::normalize(rotation * glm::dvec3(0.0, 0.0, -1.0));

            Render::LocalLight out;
            out.type = light.type;
            out.enabled = entity.visible && light.enabled;
            out.position = glm::vec3(world[3]);
            out.direction = glm::vec3(direction);
            out.color = light.color;
            out.intensity = light.intensity;
            out.range = light.range;
            out.innerConeAngle = light.innerConeAngle;
            out.outerConeAngle = light.outerConeAngle;
            out.castShadow = light.castShadow;
            result.localLights.push_back(out);
        }
        return result;
    }

    std::optional<SceneFrame> extractSceneFrame(const Scene& scene, Render::FrameExtent extent, bool frustumCulling,
                                                const Render::ShadowSettings& shadows, bool iblEnabled,
                                                EntityId selectedEntity)
    {
        const auto selected = selectedEntity.valid() ? std::span<const EntityId>(&selectedEntity, 1)
                                                     : std::span<const EntityId>{};
        return extractSceneFrame(scene, extent, frustumCulling, shadows, iblEnabled, selected);
    }

    std::optional<SceneFrame> extractSceneFrame(const Scene& scene, Render::FrameExtent extent, bool frustumCulling,
                                                std::span<const EntityId> selectedEntities)
    {
        return extractSceneFrame(scene, extent, frustumCulling, scene.shadows(), scene.iblEnabled(), selectedEntities);
    }

    std::optional<SceneFrame> extractSceneFrame(const Scene& scene, Render::FrameExtent extent, bool frustumCulling,
                                                const Render::ShadowSettings& shadows, bool iblEnabled,
                                                std::span<const EntityId> selectedEntities)
    {
        if (extent.width == 0 || extent.height == 0)
            return std::nullopt;

        const auto camera = scene.camera().matrices(extent);
        Render::Lighting frameLighting = extractSceneLighting(scene);
        // 先校验启用的阴影配置与方向，有效时再按投射物边界或级联视锥更新具体矩阵。
        auto shadow = Render::makeShadowFrame(shadows, frameLighting.direction);
        const auto& perspective = scene.camera().perspective();
        // 级联范围为空时，仅投影聚光灯仍需收集投射物。
        if (shadows.cascadeCount > 1u && perspective.nearPlane >= shadows.maxDistance)
            shadow.reset();
        const bool collectShadowDraws = shadow.has_value() || Render::hasActiveSpotShadow(frameLighting);
        const Frustum frustum(camera);
        const glm::dmat4 view(camera.view);

        struct BlendDraw
        {
            Render::DrawItem item;
            double depth = 0.0;
        };
        std::vector<Render::DrawItem> opaqueDraws;
        std::vector<Render::DrawItem> maskDraws;
        std::vector<BlendDraw> blendDraws;
        std::vector<Render::DrawItem> shadowDraws;
        std::vector<Render::DrawItem> outlineDraws;
        std::optional<Math::Aabb> casterBounds;

        const auto drawAlphaMode = [](const Model::PreparedModel& model, size_t index) -> Render::AlphaMode {
            const auto& drawSlots = model.drawMaterialSlots();
            const auto& slots = model.materialSlots();
            if (index < drawSlots.size() && drawSlots[index] < slots.size())
                return slots[drawSlots[index]].sourceDesc.alphaMode;
            return Render::AlphaMode::Opaque;
        };

        const auto drawWorldCenter = [](const Model::PreparedModel& model, size_t index, const glm::mat4& transform,
                                        const Render::DrawItem& draw) -> glm::dvec3 {
            const auto& bounds = model.drawBounds();
            if (index < bounds.size() && bounds[index])
            {
                if (const auto worldBounds = bounds[index]->transformed(transform))
                {
                    const glm::dvec3 center = (glm::dvec3(worldBounds->min) + glm::dvec3(worldBounds->max)) * 0.5;
                    if (std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z))
                        return center;
                }
            }
            const glm::dvec3 fallback(draw.model[3]);
            if (std::isfinite(fallback.x) && std::isfinite(fallback.y) && std::isfinite(fallback.z))
                return fallback;
            return glm::dvec3(0.0);
        };

        const auto makeEntityDraw = [](const Model::PreparedModel& model, size_t index, const glm::mat4& transform,
                                       std::span<const EntityMaterialOverride> overrides) -> Render::DrawItem {
            auto draw = model.draws()[index];
            draw.model = transform * draw.model;
            const auto& drawSlots = model.drawMaterialSlots();
            const auto& slots = model.materialSlots();
            if (!overrides.empty() && index < drawSlots.size() && drawSlots[index] < slots.size())
            {
                const uint32_t sourceSlot = slots[drawSlots[index]].sourceMaterialIndex;
                const auto found = std::ranges::find(overrides, sourceSlot, [](const EntityMaterialOverride& e) {
                    return e.value.materialSlot;
                });
                if (found != overrides.end() && found->compiled && found->compiled->material.valid())
                    draw.material = found->compiled->material;
            }
            return draw;
        };

        for (size_t entityIndex = 0; entityIndex < scene.entityCount(); ++entityIndex)
        {
            const auto entity = scene.entityAt(entityIndex);
            if (!entity.visible || !entity.model)
                continue;
            const auto transform = scene.worldMatrix(entity);
            const auto& model = *entity.model;
            const size_t drawCount = model.draws().size();
            if (collectShadowDraws)
            {
                bool hasShadowCasterDraw = false;
                for (size_t i = 0; i < drawCount; ++i)
                {
                    if (drawAlphaMode(model, i) == Render::AlphaMode::Blend)
                        continue;
                    shadowDraws.push_back(makeEntityDraw(model, i, transform, entity.materialOverrides));
                    hasShadowCasterDraw = true;
                }
                if (shadow && hasShadowCasterDraw && model.bounds())
                {
                    if (const auto worldBounds = model.bounds()->transformed(transform))
                    {
                        if (casterBounds)
                            casterBounds->merge(*worldBounds);
                        else
                            casterBounds = worldBounds;
                    }
                }
            }
            if (frustumCulling && model.bounds())
            {
                const auto worldBounds = model.bounds()->transformed(transform);
                if (worldBounds && !frustum.intersects(*worldBounds))
                    continue;
            }
            const bool selected = std::ranges::find(selectedEntities, entity.id) != selectedEntities.end();
            const auto& drawBoundsList = model.drawBounds();
            for (size_t i = 0; i < drawCount; ++i)
            {
                if (frustumCulling && model.bounds() && drawCount > 1u && i < drawBoundsList.size() &&
                    drawBoundsList[i])
                {
                    const auto subWorldBounds = drawBoundsList[i]->transformed(transform);
                    if (subWorldBounds && !frustum.intersects(*subWorldBounds))
                        continue;
                }
                auto draw = makeEntityDraw(model, i, transform, entity.materialOverrides);
                if (selected)
                    outlineDraws.push_back(draw);
                switch (drawAlphaMode(model, i))
                {
                    case Render::AlphaMode::Mask:
                        maskDraws.push_back(std::move(draw));
                        break;
                    case Render::AlphaMode::Blend:
                    {
                        const double depth = -(view * glm::dvec4(drawWorldCenter(model, i, transform, draw), 1.0)).z;
                        blendDraws.push_back({std::move(draw), std::isfinite(depth) ? depth : 0.0});
                        break;
                    }
                    case Render::AlphaMode::Opaque:
                    default:
                        opaqueDraws.push_back(std::move(draw));
                        break;
                }
            }
        }

        if (shadow)
        {
            if (shadows.cascadeCount > 1u)
            {
                shadow = Render::makeCascadedShadowFrame(shadows, frameLighting.direction, camera,
                                                         perspective.nearPlane, perspective.farPlane, casterBounds);
            }
            else if (shadows.fitToBounds && casterBounds)
            {
                shadow = Render::makeShadowFrameForBounds(shadows, frameLighting.direction, *casterBounds);
            }
        }

        // 半透明绘制项按视图空间深度从远到近稳定排序。
        std::stable_sort(blendDraws.begin(), blendDraws.end(), [](const BlendDraw& a, const BlendDraw& b) {
            return a.depth > b.depth;
        });

        std::vector<Render::DrawItem> draws;
        draws.reserve(opaqueDraws.size() + maskDraws.size() + blendDraws.size());
        draws.insert(draws.end(), std::make_move_iterator(opaqueDraws.begin()),
                     std::make_move_iterator(opaqueDraws.end()));
        draws.insert(draws.end(), std::make_move_iterator(maskDraws.begin()), std::make_move_iterator(maskDraws.end()));
        for (auto& blend : blendDraws)
            draws.push_back(std::move(blend.item));

        return SceneFrame{extent,           camera,     std::move(draws),      std::move(frameLighting), shadow,
                          std::move(shadowDraws), std::move(outlineDraws), scene.display(), iblEnabled,
                          shadows.spotShadowResolution, shadows.spotShadowDepthBias, shadows.spotShadowNormalBias};
    }
}  // namespace Incubator::Scene
