#include "app/editor/viewport/gizmo.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/ext/scalar_constants.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>
#include <limits>
#include <utility>

#include "app/common/viewport_input.h"
#include "runtime/scene/scene.h"

namespace Incubator::Editor
{
    namespace
    {
        constexpr int ROTATE_RING_SEGMENTS = 48;

        bool isValidViewport(Render::FrameExtent extent, const App::ViewportRegion& region) noexcept
        {
            return extent.width > 0 && extent.height > 0 && std::isfinite(region.origin.x) &&
                   std::isfinite(region.origin.y) && std::isfinite(region.size.x) && std::isfinite(region.size.y) &&
                   region.size.x > 0.0 && region.size.y > 0.0;
        }

        bool isFiniteVec3(const glm::vec3& value) noexcept
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        std::optional<glm::vec2> clipToScreen(const glm::dvec4& clip, const App::ViewportRegion& region) noexcept
        {
            if (clip.w <= 0.0)
                return std::nullopt;
            const double ndcX = clip.x / clip.w;
            const double ndcY = clip.y / clip.w;
            if (!std::isfinite(ndcX) || !std::isfinite(ndcY))
                return std::nullopt;
            // Camera::matrices 已完成 Vulkan Y 轴适配，此处直接将 [-1, 1] 映射到视口逻辑区域。
            const double sx = region.origin.x + (ndcX + 1.0) * 0.5 * region.size.x;
            const double sy = region.origin.y + (ndcY + 1.0) * 0.5 * region.size.y;
            if (!std::isfinite(sx) || !std::isfinite(sy))
                return std::nullopt;
            return glm::vec2(static_cast<float>(sx), static_cast<float>(sy));
        }

        double distancePointToSegment(const glm::dvec2& point, const glm::dvec2& start,
                                      const glm::dvec2& end) noexcept
        {
            const glm::dvec2 delta = end - start;
            const double lenSq = glm::dot(delta, delta);
            const double t = lenSq > 0.0 ? std::clamp(glm::dot(point - start, delta) / lenSq, 0.0, 1.0) : 0.0;
            return glm::length(point - (start + delta * t));
        }

        size_t axisIndex(GizmoAxis axis) noexcept
        {
            switch (axis)
            {
                case GizmoAxis::X:
                    return 0;
                case GizmoAxis::Y:
                    return 1;
                case GizmoAxis::Z:
                    return 2;
                case GizmoAxis::View:
                    return 3;
                case GizmoAxis::Trackball:
                case GizmoAxis::None:
                    break;
            }
            return 4;
        }

        std::optional<glm::dvec3> worldAxisVector(GizmoAxis axis) noexcept
        {
            switch (axis)
            {
                case GizmoAxis::X:
                    return glm::dvec3(1.0, 0.0, 0.0);
                case GizmoAxis::Y:
                    return glm::dvec3(0.0, 1.0, 0.0);
                case GizmoAxis::Z:
                    return glm::dvec3(0.0, 0.0, 1.0);
                case GizmoAxis::View:
                case GizmoAxis::Trackball:
                case GizmoAxis::None:
                    break;
            }
            return std::nullopt;
        }

        glm::dquat computeParentWorldRotation(const Scene::Scene& scene, Scene::EntityId parentId) noexcept
        {
            glm::dquat rotation(1.0, 0.0, 0.0, 0.0);
            Scene::EntityId cursor = parentId;
            const size_t limit = scene.entityCount();
            for (size_t step = 0; cursor.valid() && step < limit; ++step)
            {
                const auto node = scene.lookup(cursor);
                if (!node)
                    break;
                rotation = glm::normalize(glm::dquat(node->transform.rotation()) * rotation);
                cursor = node->parent;
            }
            return glm::normalize(rotation);
        }

        struct ViewportRay
        {
            glm::dvec3 origin{0.0};
            glm::dvec3 direction{0.0, 0.0, -1.0};
        };

        std::optional<ViewportRay> unclippedViewportRay(const Scene::Camera& camera, Render::FrameExtent extent,
                                                        const App::ViewportRegion& region,
                                                        glm::vec2 cursorPosition) noexcept
        {
            if (!isValidViewport(extent, region) || !std::isfinite(cursorPosition.x) ||
                !std::isfinite(cursorPosition.y))
                return std::nullopt;

            const double nx =
                (static_cast<double>(cursorPosition.x) - static_cast<double>(region.origin.x)) / region.size.x;
            const double ny =
                (static_cast<double>(cursorPosition.y) - static_cast<double>(region.origin.y)) / region.size.y;
            const double ndcX = 2.0 * nx - 1.0;
            const double ndcY = 2.0 * ny - 1.0;
            if (!std::isfinite(ndcX) || !std::isfinite(ndcY))
                return std::nullopt;

            const auto matrices = camera.matrices(extent);
            const glm::dmat4 inverseVp = glm::inverse(glm::dmat4(matrices.projection) * glm::dmat4(matrices.view));
            const auto unproject = [&](double ndcZ) -> std::optional<glm::dvec3> {
                const glm::dvec4 h = inverseVp * glm::dvec4(ndcX, ndcY, ndcZ, 1.0);
                if (!std::isfinite(h.w) || h.w == 0.0)
                    return std::nullopt;
                const glm::dvec3 p = glm::dvec3(h) / h.w;
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                    return std::nullopt;
                return p;
            };

            const auto nearPoint = unproject(0.0);
            const auto farPoint = unproject(1.0);
            if (!nearPoint || !farPoint)
                return std::nullopt;

            const glm::dvec3 delta = *farPoint - *nearPoint;
            const double lenSq = glm::dot(delta, delta);
            const glm::dvec3 eye(camera.position());
            if (!std::isfinite(lenSq) || lenSq <= 1e-24 || !std::isfinite(eye.x) || !std::isfinite(eye.y) ||
                !std::isfinite(eye.z))
                return std::nullopt;

            return ViewportRay{eye, delta / std::sqrt(lenSq)};
        }

        std::optional<double> closestAxisParam(const ViewportRay& ray, const glm::dvec3& center,
                                               const glm::dvec3& axisDir) noexcept
        {
            const double b = glm::dot(axisDir, ray.direction);
            if (!std::isfinite(b) || std::abs(b) > 0.999)
                return std::nullopt;

            const double denom = 1.0 - b * b;
            if (denom <= 1e-6)
                return std::nullopt;

            const glm::dvec3 w0 = center - ray.origin;
            const double d1 = glm::dot(axisDir, w0);
            const double e = glm::dot(ray.direction, w0);
            const double t = (b * e - d1) / denom;
            const double s = (e - b * d1) / denom;
            if (!std::isfinite(t) || !std::isfinite(s) || s <= 0.0)
                return std::nullopt;
            return t;
        }

        std::optional<glm::dvec3> intersectAxisPlane(const ViewportRay& ray, const glm::dvec3& center,
                                                     const glm::dvec3& normal) noexcept
        {
            const double denom = glm::dot(ray.direction, normal);
            if (!std::isfinite(denom) || std::abs(denom) < 1e-4)
                return std::nullopt;

            const double s = glm::dot(center - ray.origin, normal) / denom;
            if (!std::isfinite(s) || s <= 0.0)
                return std::nullopt;

            const glm::dvec3 v = (ray.origin + ray.direction * s) - center;
            const double lenSq = glm::dot(v, v);
            if (!std::isfinite(lenSq) || lenSq < 1e-12)
                return std::nullopt;
            return v;
        }

        glm::dvec2 computeRotateScreenTangent(const glm::dvec3& center, const glm::dvec3& worldAxis,
                                              const glm::dvec3& rayDir, float worldLength,
                                              const glm::dmat4& viewProjection,
                                              const App::ViewportRegion& region) noexcept
        {
            glm::dvec3 worldTangent = glm::cross(worldAxis, -rayDir);
            double tangentLen = glm::length(worldTangent);
            if (!std::isfinite(tangentLen) || tangentLen < 1e-6)
            {
                const glm::dvec3 fallbackUp =
                    std::abs(worldAxis.y) < 0.9 ? glm::dvec3(0.0, 1.0, 0.0) : glm::dvec3(1.0, 0.0, 0.0);
                worldTangent = glm::cross(worldAxis, fallbackUp);
                tangentLen = glm::length(worldTangent);
            }
            if (!std::isfinite(tangentLen) || tangentLen < 1e-6)
                return glm::dvec2(1.0, 0.0);
            worldTangent /= tangentLen;

            const double step = std::max(static_cast<double>(worldLength) * 0.5, 1e-3);
            const auto p0 = clipToScreen(viewProjection * glm::dvec4(center, 1.0), region);
            const auto p1 = clipToScreen(viewProjection * glm::dvec4(center + worldTangent * step, 1.0), region);
            if (!p0 || !p1)
                return glm::dvec2(1.0, 0.0);

            const glm::dvec2 delta = glm::dvec2(*p1) - glm::dvec2(*p0);
            const double screenLen = glm::length(delta);
            if (!std::isfinite(screenLen) || screenLen < 1e-6)
                return glm::dvec2(1.0, 0.0);
            return delta / screenLen;
        }
    }  // namespace

    std::optional<float> computeGizmoWorldLength(const glm::vec3& center, const Scene::Camera& camera,
                                                 Render::FrameExtent extent, const App::ViewportRegion& region,
                                                 float screenLength) noexcept
    {
        if (!isFiniteVec3(center) || !isValidViewport(extent, region) || !std::isfinite(screenLength) ||
            screenLength <= 0.0f)
            return std::nullopt;

        const auto matrices = camera.matrices(extent);
        const glm::dvec4 viewCenter = glm::dmat4(matrices.view) * glm::dvec4(glm::dvec3(center), 1.0);
        const double zView = -viewCenter.z;
        const double nearPlane = static_cast<double>(camera.perspective().nearPlane);
        if (!std::isfinite(zView) || !std::isfinite(nearPlane) || zView < nearPlane)
            return std::nullopt;

        const double safeDepth = std::max({zView, nearPlane, 0.1});
        const double halfFovTan = std::tan(static_cast<double>(camera.perspective().verticalFov) * 0.5);
        const double worldLength =
            safeDepth * 2.0 * halfFovTan * (static_cast<double>(screenLength) / region.size.y);
        if (!std::isfinite(worldLength) || worldLength <= 0.0)
            return std::nullopt;
        return static_cast<float>(worldLength);
    }

    namespace
    {
        std::optional<glm::dmat4> gizmoParentMatrix(const Scene::Scene& scene, Scene::EntityId parent)
        {
            if (!parent.valid())
                return glm::dmat4(1);
            const auto parentWorld = scene.worldMatrix(parent);
            if (!parentWorld)
                return std::nullopt;
            // 旋转矩阵累乘的舍入误差可能让零缩放父链得到非零行列式。
            for (auto ancestor = parent; ancestor.valid();)
            {
                const auto node = scene.lookup(ancestor);
                const auto scale = node->transform.scale();
                if (scale.x == 0.0f || scale.y == 0.0f || scale.z == 0.0f)
                    return std::nullopt;
                ancestor = node->parent;
            }
            const double det = glm::determinant(glm::dmat3(*parentWorld));
            if (!std::isfinite(det) || det == 0.0)
                return std::nullopt;
            return glm::dmat4(*parentWorld);
        }

        std::optional<GizmoDragTarget> gizmoTarget(const Scene::Scene& scene, Scene::EntityId id)
        {
            const auto entity = scene.lookup(id);
            if (!entity || !entity->visible)
                return std::nullopt;
            const auto parent = gizmoParentMatrix(scene, entity->parent);
            if (!parent)
                return std::nullopt;
            const glm::dvec3 position(*parent * glm::dvec4(glm::dvec3(entity->transform.position()), 1));
            if (!isFiniteVec3(glm::vec3(position)))
                return std::nullopt;
            return GizmoDragTarget{id, entity->transform, position, glm::inverse(*parent),
                                   computeParentWorldRotation(scene, entity->parent)};
        }

        glm::dquat groupOrientation(const Scene::Scene& scene, Scene::EntityId primary, GizmoSpace space)
        {
            const auto entity = scene.lookup(primary);
            if (space == GizmoSpace::Local && entity)
                return glm::normalize(computeParentWorldRotation(scene, entity->parent) *
                                      glm::dquat(entity->transform.rotation()));
            return glm::dquat(1, 0, 0, 0);
        }
    }  // namespace

    std::vector<Scene::EntityId> filterTopLevelSelected(const Scene::Scene& scene,
                                                        std::span<const Scene::EntityId> selection)
    {
        std::vector<Scene::EntityId> roots;
        for (const auto id : selection)
        {
            const auto entity = scene.lookup(id);
            if (!entity || !entity->visible || !gizmoParentMatrix(scene, entity->parent))
                continue;
            auto ancestor = entity->parent;
            while (ancestor.valid() && std::ranges::find(selection, ancestor) == selection.end())
                ancestor = scene.lookup(ancestor)->parent;
            if (!ancestor.valid())
                roots.push_back(id);
        }
        return roots;
    }

    static ProjectedGizmo projectGizmoAt(const Scene::Camera& camera, const glm::vec3& center,
                                          const glm::dquat& rotation, GizmoMode mode, Render::FrameExtent extent,
                                          const App::ViewportRegion& region, float screenLength, GizmoSpace space)
    {
        const auto worldLengthOpt = computeGizmoWorldLength(center, camera, extent, region, screenLength);
        if (!worldLengthOpt)
            return {};

        const double worldLength = static_cast<double>(*worldLengthOpt);
        const glm::dvec3 origin(center);
        const auto matrices = camera.matrices(extent);
        const glm::dmat4 viewProjection = glm::dmat4(matrices.projection) * glm::dmat4(matrices.view);

        ProjectedGizmo result;
        result.origin = center;
        result.worldLength = *worldLengthOpt;
        result.visible = true;
        if (const auto projectedOrigin = clipToScreen(viewProjection * glm::dvec4(origin, 1.0), region))
            result.screenOrigin = *projectedOrigin;

        auto emitWorldSegment = [&](GizmoAxis axis, const glm::dvec3& startWorld, const glm::dvec3& endWorld) {
            const glm::dvec4 clipStart = viewProjection * glm::dvec4(startWorld, 1.0);
            const glm::dvec4 clipEnd = viewProjection * glm::dvec4(endWorld, 1.0);
            const auto clipped = clipHomogeneousSegment(clipStart, clipEnd);
            if (!clipped)
                return;
            const auto p0 = clipToScreen(clipped->first, region);
            const auto p1 = clipToScreen(clipped->second, region);
            if (!p0 || !p1)
                return;
            result.segments.push_back({axis, {*p0, *p1}});
        };

        struct AxisBasis
        {
            GizmoAxis axis;
            glm::dvec3 dir;
            glm::dvec3 u;
            glm::dvec3 v;
        };

        std::array<AxisBasis, 3> bases = {{
            {GizmoAxis::X, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}},
            {GizmoAxis::Y, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}, {1.0, 0.0, 0.0}},
            {GizmoAxis::Z, {0.0, 0.0, 1.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}},
        }};

        if (mode == GizmoMode::Scale || space == GizmoSpace::Local)
        {
            for (auto& basis : bases)
            {
                basis.dir = glm::normalize(rotation * basis.dir);
                basis.u = glm::normalize(rotation * basis.u);
                basis.v = glm::normalize(rotation * basis.v);
            }
        }

        if (mode == GizmoMode::Translate)
        {
            result.segments.reserve(9);
            const double arrowBack = worldLength * 0.18;
            const double arrowSpread = worldLength * 0.07;
            for (const auto& basis : bases)
            {
                const glm::dvec3 tip = origin + basis.dir * worldLength;
                const glm::dvec3 shoulder = tip - basis.dir * arrowBack;
                emitWorldSegment(basis.axis, origin, tip);
                emitWorldSegment(basis.axis, tip, shoulder + basis.u * arrowSpread);
                emitWorldSegment(basis.axis, tip, shoulder - basis.u * arrowSpread);
            }
        }
        else if (mode == GizmoMode::Scale)
        {
            result.segments.reserve(15);
            const double halfBox = worldLength * 0.07;
            for (const auto& basis : bases)
            {
                const glm::dvec3 tip = origin + basis.dir * worldLength;
                emitWorldSegment(basis.axis, origin, tip);
                const std::array<glm::dvec3, 4> corners = {
                    tip + basis.u * halfBox + basis.v * halfBox,
                    tip - basis.u * halfBox + basis.v * halfBox,
                    tip - basis.u * halfBox - basis.v * halfBox,
                    tip + basis.u * halfBox - basis.v * halfBox,
                };
                for (size_t i = 0; i < 4; ++i)
                    emitWorldSegment(basis.axis, corners[i], corners[(i + 1) % 4]);
            }
        }
        else
        {
            constexpr double kRotateInnerScale = 75.0 / 90.0;
            constexpr double kRotateOuterScale = 85.0 / 75.0;
            const double ringRadius = worldLength * kRotateInnerScale;
            result.segments.reserve(static_cast<size_t>(4 * ROTATE_RING_SEGMENTS));
            const double step = glm::two_pi<double>() / static_cast<double>(ROTATE_RING_SEGMENTS);

            const glm::dvec3 toCamera = glm::dvec3(camera.position()) - origin;
            const double toCameraLen = glm::length(toCamera);
            const bool hasViewAxis = std::isfinite(toCameraLen) && toCameraLen > 1e-6;
            const glm::dvec3 viewAxis = hasViewAxis ? (toCamera / toCameraLen) : glm::dvec3(0.0, 0.0, 1.0);

            // X/Y/Z 旋转环仅输出朝向相机的前半球弧线，避免背面交叉遮挡；正对相机的赤道环保留完整 360°。
            for (const auto& basis : bases)
            {
                for (int i = 0; i < ROTATE_RING_SEGMENTS; ++i)
                {
                    const double a0 = step * static_cast<double>(i);
                    const double a1 = step * static_cast<double>((i + 1) % ROTATE_RING_SEGMENTS);
                    const glm::dvec3 p0 =
                        origin + (basis.u * std::cos(a0) + basis.v * std::sin(a0)) * ringRadius;
                    const glm::dvec3 p1 =
                        origin + (basis.u * std::cos(a1) + basis.v * std::sin(a1)) * ringRadius;
                    if (hasViewAxis)
                    {
                        const glm::dvec3 midOffset = (p0 + p1) * 0.5 - origin;
                        if (glm::dot(midOffset, viewAxis) < -1e-4 * ringRadius)
                            continue;
                    }
                    emitWorldSegment(basis.axis, p0, p1);
                }
            }

            // 绘制屏幕空间外环（绕视线轴旋转），并记录球面自由轨球命中半径。
            if (hasViewAxis)
            {
                const glm::dquat camRot = glm::normalize(glm::dquat(camera.rotation()));
                glm::dvec3 viewU = camRot * glm::dvec3(1.0, 0.0, 0.0);
                viewU = viewU - viewAxis * glm::dot(viewU, viewAxis);
                const double viewULen = glm::length(viewU);
                if (!std::isfinite(viewULen) || viewULen < 1e-6)
                {
                    const glm::dvec3 fallback =
                        std::abs(viewAxis.y) < 0.9 ? glm::dvec3(0.0, 1.0, 0.0) : glm::dvec3(1.0, 0.0, 0.0);
                    viewU = glm::normalize(glm::cross(viewAxis, fallback));
                }
                else
                {
                    viewU /= viewULen;
                }
                const glm::dvec3 viewV = glm::normalize(glm::cross(viewAxis, viewU));
                const double outerRadius = ringRadius * kRotateOuterScale;
                for (int i = 0; i < ROTATE_RING_SEGMENTS; ++i)
                {
                    const double a0 = step * static_cast<double>(i);
                    const double a1 = step * static_cast<double>((i + 1) % ROTATE_RING_SEGMENTS);
                    const glm::dvec3 p0 = origin + (viewU * std::cos(a0) + viewV * std::sin(a0)) * outerRadius;
                    const glm::dvec3 p1 = origin + (viewU * std::cos(a1) + viewV * std::sin(a1)) * outerRadius;
                    emitWorldSegment(GizmoAxis::View, p0, p1);
                }
                if (const auto projectedOrigin = clipToScreen(viewProjection * glm::dvec4(origin, 1.0), region))
                {
                    result.screenOrigin = *projectedOrigin;
                    if (const auto projectedRim =
                            clipToScreen(viewProjection * glm::dvec4(origin + viewU * ringRadius, 1.0), region))
                    {
                        const float radiusPx = glm::length(*projectedRim - *projectedOrigin);
                        if (std::isfinite(radiusPx) && radiusPx > 0.0f)
                        {
                            result.trackballScreenRadius = radiusPx;
                            result.hasTrackball = true;
                        }
                    }
                    if (!result.hasTrackball)
                    {
                        result.trackballScreenRadius = screenLength * static_cast<float>(kRotateInnerScale);
                        result.hasTrackball = true;
                    }
                }
            }
        }

        return result;
    }

    namespace
    {
        std::vector<GizmoDragTarget> groupTargets(const Scene::Scene& scene,
                                                  std::span<const Scene::EntityId> selection)
        {
            std::vector<GizmoDragTarget> targets;
            for (const auto id : filterTopLevelSelected(scene, selection))
            {
                if (const auto target = gizmoTarget(scene, id))
                    targets.push_back(*target);
            }
            return targets;
        }

        glm::vec3 groupCenter(std::span<const GizmoDragTarget> targets)
        {
            glm::dvec3 center(0);
            for (const auto& target : targets)
                center += target.worldPosition;
            return glm::vec3(center / static_cast<double>(targets.size()));
        }
    }  // namespace

    ProjectedGizmo projectGizmo(const Scene::Scene& scene, Scene::EntityId selected, GizmoMode mode,
                                Render::FrameExtent extent, const App::ViewportRegion& region, float screenLength,
                                GizmoSpace space)
    {
        const auto target = gizmoTarget(scene, selected);
        if (!target)
            return {};
        const auto rotation = glm::normalize(target->parentRotation * glm::dquat(target->local.rotation()));
        return projectGizmoAt(scene.camera(), glm::vec3(target->worldPosition), rotation, mode, extent, region,
                              screenLength, space);
    }

    ProjectedGizmo projectGizmo(const Scene::Scene& scene, std::span<const Scene::EntityId> selection,
                                Scene::EntityId primary, GizmoMode mode, Render::FrameExtent extent,
                                const App::ViewportRegion& region, float screenLength, GizmoSpace space)
    {
        if (selection.size() == 1)
            return projectGizmo(scene, selection.front(), mode, extent, region, screenLength, space);
        const auto targets = groupTargets(scene, selection);
        if (targets.empty())
            return {};
        return projectGizmoAt(scene.camera(), groupCenter(targets), groupOrientation(scene, primary, space), mode,
                              extent, region, screenLength, space);
    }

    glm::quat localLightOrientation(const Render::LocalLight& light) noexcept
    {
        if (light.type != Render::LocalLightType::Spot)
            return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        const float len = glm::length(light.direction);
        if (!std::isfinite(len) || len <= 1e-6f)
            return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        const glm::vec3 forward = light.direction / len;
        const glm::vec3 localForward(0.0f, 0.0f, -1.0f);
        const float dot = glm::dot(localForward, forward);
        if (dot > 1.0f - 1e-6f)
            return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        if (dot < -1.0f + 1e-6f)
            return glm::angleAxis(glm::pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f));
        return glm::normalize(glm::quat(1.0f + dot, glm::cross(localForward, forward)));
    }

    std::optional<size_t> pickLocalLightMarker(const Scene::Scene& scene, Render::FrameExtent extent,
                                               const App::ViewportRegion& region, glm::vec2 cursorPosition,
                                               float tolerance) noexcept
    {
        if (!isValidViewport(extent, region) || !std::isfinite(cursorPosition.x) ||
            !std::isfinite(cursorPosition.y) || !std::isfinite(tolerance) || tolerance < 0.0f)
            return std::nullopt;

        const auto matrices = scene.camera().matrices(extent);
        const glm::dmat4 viewProjection = glm::dmat4(matrices.projection) * glm::dmat4(matrices.view);
        const auto& lights = scene.lighting().localLights;

        std::optional<size_t> bestIndex;
        double bestDepth = std::numeric_limits<double>::infinity();
        double bestDist = std::numeric_limits<double>::infinity();
        for (size_t i = 0; i < lights.size(); ++i)
        {
            const auto& light = lights[i];
            if (!std::isfinite(light.position.x) || !std::isfinite(light.position.y) ||
                !std::isfinite(light.position.z))
                continue;
            const glm::dvec4 clip = viewProjection * glm::dvec4(light.position, 1.0);
            if (!std::isfinite(clip.w) || clip.w <= 1e-6)
                continue;
            const double ndcZ = clip.z / clip.w;
            if (!std::isfinite(ndcZ) || ndcZ < 0.0 || ndcZ > 1.0)
                continue;
            const auto screen = clipToScreen(clip, region);
            if (!screen)
                continue;
            const double dist = glm::length(glm::dvec2(cursorPosition) - glm::dvec2(*screen));
            if (dist > static_cast<double>(tolerance))
                continue;
            if (ndcZ < bestDepth - 1e-5 || (std::abs(ndcZ - bestDepth) <= 1e-5 && dist < bestDist))
            {
                bestDepth = ndcZ;
                bestDist = dist;
                bestIndex = i;
            }
        }
        return bestIndex;
    }

    ProjectedGizmo projectLocalLightGizmo(const Scene::Scene& scene, size_t lightIndex, GizmoMode mode,
                                          Render::FrameExtent extent, const App::ViewportRegion& region,
                                          float screenLength)
    {
        const auto& lights = scene.lighting().localLights;
        if (lightIndex >= lights.size())
            return {};
        const auto& light = lights[lightIndex];
        // 点光源不支持旋转或缩放，统一回退到 Translate Gizmo。
        const GizmoMode effectiveMode =
            (light.type == Render::LocalLightType::Spot && mode == GizmoMode::Rotate) ? GizmoMode::Rotate
                                                                                      : GizmoMode::Translate;
        const GizmoSpace effectiveSpace = effectiveMode == GizmoMode::Rotate ? GizmoSpace::Local : GizmoSpace::World;
        const glm::dquat rotation = glm::dquat(localLightOrientation(light));
        return projectGizmoAt(scene.camera(), light.position, rotation, effectiveMode, extent, region, screenLength,
                              effectiveSpace);
    }

    GizmoAxis pickGizmoAxis(glm::vec2 cursorPosition, const ProjectedGizmo& gizmo, float tolerance) noexcept
    {
        if (!gizmo.visible || !std::isfinite(cursorPosition.x) || !std::isfinite(cursorPosition.y) ||
            !std::isfinite(tolerance) || tolerance < 0.0f)
            return GizmoAxis::None;

        const glm::dvec2 cursor(cursorPosition);
        std::array<double, 4> minDistances = {
            std::numeric_limits<double>::infinity(),
            std::numeric_limits<double>::infinity(),
            std::numeric_limits<double>::infinity(),
            std::numeric_limits<double>::infinity(),
        };

        for (const auto& item : gizmo.segments)
        {
            const size_t idx = axisIndex(item.axis);
            if (idx >= 4)
                continue;
            const auto& seg = item.segment;
            if (!std::isfinite(seg.start.x) || !std::isfinite(seg.start.y) || !std::isfinite(seg.end.x) ||
                !std::isfinite(seg.end.y))
                continue;
            const double dist = distancePointToSegment(cursor, glm::dvec2(seg.start), glm::dvec2(seg.end));
            if (dist < minDistances[idx])
                minDistances[idx] = dist;
        }

        const std::array<GizmoAxis, 4> order = {GizmoAxis::X, GizmoAxis::Y, GizmoAxis::Z, GizmoAxis::View};
        double bestDist = static_cast<double>(tolerance);
        GizmoAxis bestAxis = GizmoAxis::None;
        for (size_t i = 0; i < 4; ++i)
        {
            const double dist = minDistances[i];
            if (!std::isfinite(dist) || dist > static_cast<double>(tolerance))
                continue;
            if (bestAxis == GizmoAxis::None || dist < bestDist)
            {
                bestDist = dist;
                bestAxis = order[i];
            }
        }
        if (bestAxis != GizmoAxis::None)
            return bestAxis;

        if (gizmo.hasTrackball && std::isfinite(gizmo.screenOrigin.x) && std::isfinite(gizmo.screenOrigin.y) &&
            std::isfinite(gizmo.trackballScreenRadius) && gizmo.trackballScreenRadius > 0.0f)
        {
            const double distToCenter = glm::length(cursor - glm::dvec2(gizmo.screenOrigin));
            if (std::isfinite(distToCenter) && distToCenter <= static_cast<double>(gizmo.trackballScreenRadius))
                return GizmoAxis::Trackball;
        }
        return GizmoAxis::None;
    }

    namespace
    {
        GizmoDragState beginGizmoDragImpl(Scene::EntityId entity, GizmoMode mode, GizmoAxis axis,
                                          const Scene::Transform& startTransform, const Scene::Camera& camera,
                                          Render::FrameExtent extent, const App::ViewportRegion& region,
                                          glm::vec2 cursorPosition, float screenLength,
                                          std::optional<glm::vec3> worldOrigin,
                                          const glm::dmat4& inverseParentWorld, GizmoSpace space,
                                          const glm::dquat& parentWorldRotation, bool allowInvalidEntity) noexcept
        {
            const auto worldAxisOpt = worldAxisVector(axis);
            const bool isRotateSpecial =
                mode == GizmoMode::Rotate && (axis == GizmoAxis::View || axis == GizmoAxis::Trackball);
            if ((!allowInvalidEntity && !entity.valid()) || (!worldAxisOpt && !isRotateSpecial) ||
                !isValidViewport(extent, region) || !std::isfinite(cursorPosition.x) ||
                !std::isfinite(cursorPosition.y) || !std::isfinite(screenLength) || screenLength <= 0.0f)
                return {};

            const glm::vec3 originWorld = worldOrigin.value_or(startTransform.position());
            const auto worldLengthOpt =
                computeGizmoWorldLength(originWorld, camera, extent, region, screenLength);
            if (!worldLengthOpt)
                return {};

            const auto rayOpt = unclippedViewportRay(camera, extent, region, cursorPosition);
            if (!rayOpt)
                return {};

            const double parentRotLenSq = glm::dot(parentWorldRotation, parentWorldRotation);
            if (!std::isfinite(parentRotLenSq) || parentRotLenSq <= 1e-12)
                return {};
            const glm::dquat qParent = glm::normalize(parentWorldRotation);
            const glm::dquat qLocal0 = glm::normalize(glm::dquat(startTransform.rotation()));
            const glm::dquat qWorld0 = glm::normalize(qParent * qLocal0);
            const glm::dquat camRot = glm::normalize(glm::dquat(camera.rotation()));

            GizmoDragState state;
            state.active = true;
            state.mode = mode;
            state.space = space;
            state.axis = axis;
            state.entity = entity;
            state.startTransform = startTransform;
            state.lastTransform = startTransform;
            state.startWorldLength = *worldLengthOpt;
            state.screenLength = screenLength;
            state.startCursor = glm::dvec2(cursorPosition);
            state.startWorldOrigin = glm::dvec3(originWorld);
            state.inverseParentWorld = inverseParentWorld;
            state.parentWorldRotation = qParent;
            state.startCameraRight = glm::normalize(camRot * glm::dvec3(1.0, 0.0, 0.0));
            state.startCameraUp = glm::normalize(camRot * glm::dvec3(0.0, 1.0, 0.0));

            const glm::dvec3 center = state.startWorldOrigin;
            if (mode == GizmoMode::Translate)
            {
                state.dragAxis = space == GizmoSpace::Local ? glm::normalize(qWorld0 * (*worldAxisOpt)) : *worldAxisOpt;
                if (const auto tOpt = closestAxisParam(*rayOpt, center, state.dragAxis))
                {
                    state.startAxisParam = *tOpt;
                    state.hasAxisReference = true;
                }
            }
            else if (mode == GizmoMode::Scale)
            {
                state.dragAxis = glm::normalize(qWorld0 * (*worldAxisOpt));
                if (const auto tOpt = closestAxisParam(*rayOpt, center, state.dragAxis))
                {
                    state.startAxisParam = *tOpt;
                    state.hasAxisReference = true;
                }
            }
            else if (axis == GizmoAxis::Trackball)
            {
                state.planarMode = false;
            }
            else
            {
                if (axis == GizmoAxis::View)
                {
                    const glm::dvec3 toCamera = glm::dvec3(camera.position()) - center;
                    const double len = glm::length(toCamera);
                    if (!std::isfinite(len) || len <= 1e-6)
                        return {};
                    state.dragAxis = toCamera / len;
                }
                else
                {
                    state.dragAxis =
                        space == GizmoSpace::Local ? glm::normalize(qWorld0 * (*worldAxisOpt)) : *worldAxisOpt;
                }
                // 在起手帧一次性锁定平面交点或屏幕切线分支，拖拽途中不再切换以消除阈值跳变。
                state.planarMode = std::abs(glm::dot(rayOpt->direction, state.dragAxis)) >= 0.15;
                if (const auto v0 = intersectAxisPlane(*rayOpt, center, state.dragAxis))
                {
                    state.startPlaneVector = glm::normalize(*v0);
                    state.hasPlaneReference = true;
                }
                const auto matrices = camera.matrices(extent);
                const glm::dmat4 viewProjection = glm::dmat4(matrices.projection) * glm::dmat4(matrices.view);
                state.startScreenTangent = computeRotateScreenTangent(center, state.dragAxis, rayOpt->direction,
                                                                      state.startWorldLength, viewProjection, region);
            }

            return state;
        }
    }  // namespace

    GizmoDragState beginGizmoDrag(Scene::EntityId entity, GizmoMode mode, GizmoAxis axis,
                                  const Scene::Transform& startTransform, const Scene::Camera& camera,
                                  Render::FrameExtent extent, const App::ViewportRegion& region,
                                  glm::vec2 cursorPosition, float screenLength,
                                  std::optional<glm::vec3> worldOrigin,
                                  const glm::dmat4& inverseParentWorld, GizmoSpace space,
                                  const glm::dquat& parentWorldRotation) noexcept
    {
        return beginGizmoDragImpl(entity, mode, axis, startTransform, camera, extent, region, cursorPosition,
                                  screenLength, worldOrigin, inverseParentWorld, space, parentWorldRotation, false);
    }

    GizmoDragState beginLocalLightGizmoDrag(const Scene::Scene& scene, size_t lightIndex, GizmoMode mode,
                                            GizmoAxis axis, Render::FrameExtent extent,
                                            const App::ViewportRegion& region, glm::vec2 cursorPosition,
                                            float screenLength) noexcept
    {
        const auto& lights = scene.lighting().localLights;
        if (lightIndex >= lights.size())
            return {};
        const auto& light = lights[lightIndex];
        const GizmoMode effectiveMode =
            (light.type == Render::LocalLightType::Spot && mode == GizmoMode::Rotate) ? GizmoMode::Rotate
                                                                                      : GizmoMode::Translate;
        const GizmoSpace effectiveSpace = effectiveMode == GizmoMode::Rotate ? GizmoSpace::Local : GizmoSpace::World;
        const Scene::Transform startTransform(light.position, localLightOrientation(light));
        return beginGizmoDragImpl(Scene::EntityId{}, effectiveMode, axis, startTransform, scene.camera(), extent,
                                  region, cursorPosition, screenLength, light.position, glm::dmat4(1.0),
                                  effectiveSpace, glm::dquat(1.0, 0.0, 0.0, 0.0), true);
    }

    GizmoDragState beginSelectionGizmoDrag(const Scene::Scene& scene, std::span<const Scene::EntityId> selection,
                                            Scene::EntityId primary, GizmoMode mode, GizmoAxis axis,
                                            Render::FrameExtent extent, const App::ViewportRegion& region,
                                            glm::vec2 cursorPosition, GizmoSpace space, float screenLength)
    {
        if (selection.size() == 1)
        {
            const auto target = gizmoTarget(scene, selection.front());
            if (!target)
                return {};
            return beginGizmoDrag(target->id, mode, axis, target->local, scene.camera(), extent, region, cursorPosition,
                                  screenLength, glm::vec3(target->worldPosition), target->inverseParent, space,
                                  target->parentRotation);
        }
        auto targets = groupTargets(scene, selection);
        if (targets.empty())
            return {};
        // 用质心和单位缩放复用单实体的几何求解，组变换再分发到各有效实体。
        const Scene::Transform pivot(groupCenter(targets), glm::quat(groupOrientation(scene, primary, space)));
        auto drag = beginGizmoDrag(primary, mode, axis, pivot, scene.camera(), extent, region, cursorPosition,
                                   screenLength, std::nullopt, glm::dmat4(1), space);
        if (drag.active)
        {
            drag.groupSelection.assign(selection.begin(), selection.end());
            drag.groupTargets = std::move(targets);
        }
        return drag;
    }

    GizmoSnapSettings sanitizeGizmoSnapSettings(GizmoSnapSettings settings) noexcept
    {
        const auto validStep = [](float value, float minimum, float fallback) {
            return std::isfinite(value) ? std::max(value, minimum) : fallback;
        };
        constexpr GizmoSnapSettings defaults;
        settings.translateStep = validStep(settings.translateStep, 0.01f, defaults.translateStep);
        settings.rotateStepDegrees = validStep(settings.rotateStepDegrees, 1.0f, defaults.rotateStepDegrees);
        settings.scaleStep = validStep(settings.scaleStep, 0.01f, defaults.scaleStep);
        return settings;
    }

    Scene::Transform updateGizmoDrag(GizmoDragState& state, const Scene::Camera& camera, Render::FrameExtent extent,
                                     const App::ViewportRegion& region, glm::vec2 cursorPosition,
                                     const GizmoSnapSettings& snap, bool invertSnap) noexcept
    {
        if (!state.active)
            return state.lastTransform;

        const auto rayOpt = unclippedViewportRay(camera, extent, region, cursorPosition);
        if (!rayOpt)
            return state.lastTransform;

        const bool effectiveSnap = snap.enabled != invertSnap;
        const auto steps = sanitizeGizmoSnapSettings(snap);
        const auto quantize = [effectiveSnap](double delta, double step) {
            return effectiveSnap ? std::round(delta / step) * step : delta;
        };
        const glm::dvec3 center = state.startWorldOrigin;
        if (state.mode == GizmoMode::Translate)
        {
            const auto tOpt = closestAxisParam(*rayOpt, center, state.dragAxis);
            if (!tOpt)
                return state.lastTransform;
            if (!state.hasAxisReference)
            {
                state.startAxisParam = *tOpt;
                state.hasAxisReference = true;
                return state.lastTransform;
            }
            const double delta = quantize(*tOpt - state.startAxisParam, steps.translateStep);
            if (effectiveSnap && delta == 0.0)
                return state.lastTransform = state.startTransform;
            const glm::dvec3 newWorldPos = state.startWorldOrigin + state.dragAxis * delta;
            const glm::vec3 newPos(state.inverseParentWorld * glm::dvec4(newWorldPos, 1.0));
            if (!isFiniteVec3(newPos))
                return state.lastTransform;
            state.lastTransform =
                Scene::Transform(newPos, state.startTransform.rotation(), state.startTransform.scale());
            return state.lastTransform;
        }

        if (state.mode == GizmoMode::Scale)
        {
            const size_t idx = axisIndex(state.axis);
            if (idx >= 3 || !std::isfinite(state.startWorldLength) || state.startWorldLength <= 0.0f)
                return state.lastTransform;
            const auto tOpt = closestAxisParam(*rayOpt, center, state.dragAxis);
            if (!tOpt)
                return state.lastTransform;
            if (!state.hasAxisReference)
            {
                state.startAxisParam = *tOpt;
                state.hasAxisReference = true;
                return state.lastTransform;
            }

            // 对相对起始比例的增量吸附，单位比例对应零增量。
            const double normalizedDelta = quantize((*tOpt - state.startAxisParam) / state.startWorldLength,
                                                     steps.scaleStep);
            if (effectiveSnap && normalizedDelta == 0.0)
                return state.lastTransform = state.startTransform;
            const glm::length_t comp = static_cast<glm::length_t>(idx);
            const double s0 = static_cast<double>(state.startTransform.scale()[comp]);
            double si = 0.0;
            if (std::abs(s0) >= 0.001)
            {
                si = s0 > 0.0 ? std::max(0.001, s0 * (1.0 + normalizedDelta))
                              : std::min(-0.001, s0 * (1.0 + normalizedDelta));
            }
            else
            {
                // 起始缩放接近 0 时以 1.0 为基准做加性缩放，避免 0 * (1 + delta) 恒为 0 导致卡死。
                si = std::copysign(std::max(0.001, std::abs(s0) + normalizedDelta), s0);
            }
            if (!std::isfinite(si))
                return state.lastTransform;

            glm::vec3 newScale = state.startTransform.scale();
            newScale[comp] = static_cast<float>(si);
            if (!isFiniteVec3(newScale))
                return state.lastTransform;
            state.lastTransform =
                Scene::Transform(state.startTransform.position(), state.startTransform.rotation(), newScale);
            return state.lastTransform;
        }

        const glm::dquat qParent = glm::normalize(state.parentWorldRotation);
        const glm::dquat qParentInv = glm::conjugate(qParent);
        const glm::dquat q0 = glm::normalize(glm::dquat(state.startTransform.rotation()));
        glm::dquat deltaWorld(1.0, 0.0, 0.0, 0.0);

        if (state.axis == GizmoAxis::Trackball)
        {
            const glm::dvec2 deltaCursor = glm::dvec2(cursorPosition) - state.startCursor;
            const double radiusPx = std::max(static_cast<double>(state.screenLength), 1.0);
            const double angleY = deltaCursor.x / radiusPx;
            const double angleX = deltaCursor.y / radiusPx;
            if (!std::isfinite(angleX) || !std::isfinite(angleY))
                return state.lastTransform;
            const glm::dvec3 rotVec = state.startCameraUp * angleY + state.startCameraRight * angleX;
            const double angle = glm::length(rotVec);
            if (std::isfinite(angle) && angle > 1e-9)
                deltaWorld = glm::angleAxis(angle, rotVec / angle);
        }
        else
        {
            double deltaTheta = 0.0;
            if (state.planarMode)
            {
                const auto v1Opt = intersectAxisPlane(*rayOpt, center, state.dragAxis);
                if (!v1Opt)
                    return state.lastTransform;
                const glm::dvec3 v1 = glm::normalize(*v1Opt);
                if (!state.hasPlaneReference)
                {
                    state.startPlaneVector = v1;
                    state.hasPlaneReference = true;
                    return state.lastTransform;
                }
                const double sinTerm = glm::dot(glm::cross(state.startPlaneVector, v1), state.dragAxis);
                const double cosTerm = glm::dot(state.startPlaneVector, v1);
                deltaTheta = std::atan2(sinTerm, cosTerm);
            }
            else
            {
                const glm::dvec2 deltaCursor = glm::dvec2(cursorPosition) - state.startCursor;
                const double projectedPx = glm::dot(deltaCursor, state.startScreenTangent);
                const double radiusPx = std::max(static_cast<double>(state.screenLength), 1.0);
                deltaTheta = projectedPx / radiusPx;
            }
            if (!std::isfinite(deltaTheta))
                return state.lastTransform;
            deltaTheta = quantize(deltaTheta, glm::radians(static_cast<double>(steps.rotateStepDegrees)));
            if (effectiveSnap && deltaTheta == 0.0)
                return state.lastTransform = state.startTransform;
            deltaWorld = glm::angleAxis(deltaTheta, state.dragAxis);
        }

        const glm::quat rawRot(glm::normalize(qParentInv * deltaWorld * qParent * q0));
        if (!std::isfinite(rawRot.w) || !std::isfinite(rawRot.x) || !std::isfinite(rawRot.y) ||
            !std::isfinite(rawRot.z))
            return state.lastTransform;
        const float rotLenSq = glm::dot(rawRot, rawRot);
        if (!std::isfinite(rotLenSq) || rotLenSq <= 1e-12f)
            return state.lastTransform;

        const glm::quat newRot = glm::normalize(rawRot);
        state.lastTransform =
            Scene::Transform(state.startTransform.position(), newRot, state.startTransform.scale());
        return state.lastTransform;
    }

    std::vector<std::pair<Scene::EntityId, Scene::Transform>> groupGizmoTransforms(
        const GizmoDragState& state, const Scene::Transform& pivotTransform)
    {
        std::vector<std::pair<Scene::EntityId, Scene::Transform>> transforms;
        transforms.reserve(state.groupTargets.size());
        const auto& start = state.startTransform;
        const auto pivot = state.startWorldOrigin;
        const glm::dvec3 translation = glm::dvec3(pivotTransform.position()) - pivot;
        const auto rotation = glm::normalize(glm::dquat(pivotTransform.rotation()) *
                                             glm::conjugate(glm::dquat(start.rotation())));
        const auto component = static_cast<glm::length_t>(axisIndex(state.axis));
        const double scale = state.mode == GizmoMode::Scale ? pivotTransform.scale()[component] : 1.0;
        for (const auto& target : state.groupTargets)
        {
            auto local = target.local;
            const auto offset = target.worldPosition - pivot;
            auto worldPosition = target.worldPosition;
            if (state.mode == GizmoMode::Translate)
                worldPosition += translation;
            else if (state.mode == GizmoMode::Rotate && pivotTransform.rotation() != start.rotation())
            {
                worldPosition = pivot + rotation * offset;
                const auto parent = target.parentRotation;
                local.setRotation(glm::quat(glm::conjugate(parent) * rotation * parent *
                                            glm::dquat(local.rotation())));
            }
            else if (state.mode == GizmoMode::Scale && scale != 1.0)
            {
                worldPosition += state.dragAxis * (glm::dot(offset, state.dragAxis) * (scale - 1.0));
                // 保留实体自身旋转，用沿 Gizmo 轴伸缩后的局部基向量长度更新各缩放分量。
                const auto worldRotation = target.parentRotation * glm::dquat(local.rotation());
                const auto axis = glm::conjugate(glm::normalize(worldRotation)) * state.dragAxis;
                const auto parallel = axis * axis;
                const auto lengths = glm::sqrt(glm::max(glm::dvec3(0), (1.0 - parallel) + parallel * scale * scale));
                const auto localScale = glm::vec3(glm::dvec3(local.scale()) * lengths);
                if (!isFiniteVec3(localScale))
                    return {};
                local.setScale(localScale);
            }
            if (worldPosition != target.worldPosition)
            {
                const glm::vec3 position(target.inverseParent * glm::dvec4(worldPosition, 1));
                if (!isFiniteVec3(position))
                    return {};
                local.setPosition(position);
            }
            transforms.emplace_back(target.id, local);
        }
        return transforms;
    }
}  // namespace Incubator::Editor
