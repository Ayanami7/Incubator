#include "app/editor/viewport/selection_overlay.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/common.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "app/common/viewport_input.h"
#include "runtime/model/prepared_model.h"
#include "runtime/render/frame_input.h"
#include "runtime/scene/scene.h"

namespace Incubator::Editor
{
    namespace
    {
        constexpr std::array<glm::dvec4, 2> DEPTH_PLANES = {
            glm::dvec4(0.0, 0.0, 1.0, 0.0),   // z >= 0
            glm::dvec4(0.0, 0.0, -1.0, 1.0),  // w - z >= 0
        };
        constexpr std::array<glm::dvec4, 6> CLIP_PLANES = {
            glm::dvec4(1.0, 0.0, 0.0, 1.0),   // x + w >= 0
            glm::dvec4(-1.0, 0.0, 0.0, 1.0),  // w - x >= 0
            glm::dvec4(0.0, 1.0, 0.0, 1.0),   // y + w >= 0
            glm::dvec4(0.0, -1.0, 0.0, 1.0),  // w - y >= 0
            DEPTH_PLANES[0],
            DEPTH_PLANES[1],
        };
        constexpr std::array<std::pair<size_t, size_t>, 12> AABB_EDGES = {
            {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}}};

        std::optional<std::pair<glm::dvec4, glm::dvec4>> clipSegment(
            const glm::dvec4& start, const glm::dvec4& end, std::span<const glm::dvec4> planes) noexcept
        {
            const auto finite = [](const glm::dvec4& value) {
                return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) &&
                       std::isfinite(value.w);
            };
            if (!finite(start) || !finite(end))
                return std::nullopt;

            double tMin = 0.0;
            double tMax = 1.0;
            for (const auto& plane : planes)
            {
                const double d0 = glm::dot(plane, start);
                const double d1 = glm::dot(plane, end);
                if (d0 < 0.0 && d1 < 0.0)
                    return std::nullopt;
                if (d0 < 0.0 || d1 < 0.0)
                {
                    const double denom = d0 - d1;
                    if (denom == 0.0 || !std::isfinite(denom))
                        return std::nullopt;
                    const double t = d0 / denom;
                    if (!std::isfinite(t))
                        return std::nullopt;
                    if (d0 < 0.0)
                        tMin = std::max(tMin, t);
                    else
                        tMax = std::min(tMax, t);
                    if (tMin > tMax)
                        return std::nullopt;
                }
            }

            const glm::dvec4 clippedStart = start + (end - start) * tMin;
            const glm::dvec4 clippedEnd = start + (end - start) * tMax;
            if (!finite(clippedStart) || !finite(clippedEnd) || clippedStart.w <= 0.0 || clippedEnd.w <= 0.0)
                return std::nullopt;
            return std::pair{clippedStart, clippedEnd};
        }

        std::array<glm::dvec4, 8> clipCorners(const Math::Aabb& bounds, const glm::dmat4& viewProjection)
        {
            std::array<glm::dvec4, 8> corners;
            for (size_t i = 0; i < corners.size(); ++i)
            {
                const glm::dvec4 point((i & 1) ? bounds.max.x : bounds.min.x,
                                       (i & 2) ? bounds.max.y : bounds.min.y,
                                       (i & 4) ? bounds.max.z : bounds.min.z, 1.0);
                corners[i] = viewProjection * point;
            }
            return corners;
        }

        std::optional<glm::dvec2> toScreen(const glm::dvec4& clip, const App::ViewportRegion& region)
        {
            // 相机投影矩阵已经适配 Vulkan Y 轴，直接映射到窗口逻辑坐标。
            const double x = region.origin.x + (clip.x / clip.w + 1.0) * 0.5 * region.size.x;
            const double y = region.origin.y + (clip.y / clip.w + 1.0) * 0.5 * region.size.y;
            if (!std::isfinite(x) || !std::isfinite(y))
                return std::nullopt;
            return glm::dvec2(x, y);
        }
    }  // namespace

    std::optional<std::pair<glm::dvec4, glm::dvec4>> clipHomogeneousSegment(const glm::dvec4& start,
                                                                            const glm::dvec4& end) noexcept
    {
        return clipSegment(start, end, CLIP_PLANES);
    }

    bool marqueeIntersectsAabb(const Math::Aabb& bounds, const glm::dmat4& viewProjection,
                              const App::ViewportRegion& region, const OverlayRect& rect)
    {
        const auto corners = clipCorners(bounds, viewProjection);
        glm::dvec2 min(std::numeric_limits<double>::infinity());
        glm::dvec2 max(-std::numeric_limits<double>::infinity());
        // 只裁剪深度，保留跨过图像边缘或包住整个视口的投影范围。
        for (const auto& [a, b] : AABB_EDGES)
        {
            if (const auto clipped = clipSegment(corners[a], corners[b], DEPTH_PLANES))
            {
                for (const auto& endpoint : {clipped->first, clipped->second})
                {
                    if (const auto point = toScreen(endpoint, region))
                    {
                        min = glm::min(min, *point);
                        max = glm::max(max, *point);
                    }
                }
            }
        }
        return min.x <= rect.max.x && max.x >= rect.min.x && min.y <= rect.max.y && max.y >= rect.min.y;
    }

    std::vector<Scene::EntityId> entitiesInMarquee(const Scene::Scene& scene, Render::FrameExtent extent,
                                                 const App::ViewportRegion& region, const OverlayRect& rect)
    {
        if (!extent.width || !extent.height || region.size.x <= 0.0 || region.size.y <= 0.0)
            return {};
        const auto matrices = scene.camera().matrices(extent);
        const glm::dmat4 viewProjection = glm::dmat4(matrices.projection) * glm::dmat4(matrices.view);
        std::vector<Scene::EntityId> hits;
        for (size_t index = 0; index < scene.entityCount(); ++index)
        {
            const auto entity = scene.entityAt(index);
            if (!entity.visible)
                continue;
            const auto world = scene.worldMatrix(entity.id);
            if (!world)
                continue;
            const glm::vec3 position((*world)[3]);
            std::optional<Math::Aabb> bounds = Math::Aabb{position, position};
            if (entity.model)
                bounds = entity.model->bounds() ? entity.model->bounds()->transformed(*world) : std::nullopt;
            if (bounds && marqueeIntersectsAabb(*bounds, viewProjection, region, rect))
                hits.push_back(entity.id);
        }
        return hits;
    }

    std::vector<OverlaySegment> projectAabbOverlay(const Math::Aabb& worldBounds, const Scene::Camera& camera,
                                                   Render::FrameExtent extent, const App::ViewportRegion& region)
    {
        if (!extent.width || !extent.height || !std::isfinite(region.origin.x) || !std::isfinite(region.origin.y) ||
            !std::isfinite(region.size.x) || !std::isfinite(region.size.y) || region.size.x <= 0.0 ||
            region.size.y <= 0.0)
            return {};

        const auto matrices = camera.matrices(extent);
        const glm::dmat4 viewProjection = glm::dmat4(matrices.projection) * glm::dmat4(matrices.view);

        const auto corners = clipCorners(worldBounds, viewProjection);
        std::vector<OverlaySegment> segments;
        segments.reserve(AABB_EDGES.size());
        for (const auto& [a, b] : AABB_EDGES)
        {
            const auto clipped = clipHomogeneousSegment(corners[a], corners[b]);
            if (!clipped)
                continue;
            const auto p0 = toScreen(clipped->first, region);
            const auto p1 = toScreen(clipped->second, region);
            if (!p0 || !p1)
                continue;
            segments.push_back({glm::vec2(*p0), glm::vec2(*p1)});
        }
        return segments;
    }

    std::vector<OverlaySegment> projectSelectionBox(const Scene::Scene& scene, Scene::EntityId selected,
                                                    Render::FrameExtent extent, const App::ViewportRegion& region)
    {
        const auto entity = scene.lookup(selected);
        if (!entity || !entity->visible || !entity->model || !entity->model->bounds())
            return {};
        const auto world = scene.worldMatrix(selected);
        if (!world)
            return {};
        const auto worldBounds = entity->model->bounds()->transformed(*world);
        if (!worldBounds)
            return {};
        return projectAabbOverlay(*worldBounds, scene.camera(), extent, region);
    }

    std::vector<OverlaySegment> projectSelectionBoxes(const Scene::Scene& scene,
                                                      std::span<const Scene::EntityId> selectedEntities,
                                                      Render::FrameExtent extent, const App::ViewportRegion& region)
    {
        std::vector<OverlaySegment> segments;
        for (const auto id : selectedEntities)
        {
            const auto projected = projectSelectionBox(scene, id, extent, region);
            segments.insert(segments.end(), projected.begin(), projected.end());
        }
        return segments;
    }
}  // namespace Incubator::Editor
