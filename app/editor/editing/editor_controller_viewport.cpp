#include "app/editor/editing/editor_controller.h"

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <spdlog/fmt/fmt.h>
#include <utility>

#include "app/editor/editor_app.h"
#include "runtime/core/log/logger.h"
#include "runtime/model/prepared_model.h"
#include "runtime/scene/scene.h"

namespace Incubator::Editor
{
    void EditorController::select(Scene::EntityId id)
    {
        if (id != operations_.selected() || selectedEntities().size() > 1)
        {
            gizmoDrag_ = {};
            lightGizmoDragging_ = false;
            lightGizmoIndex_ = 0;
            hoveredGizmoAxis_ = GizmoAxis::None;
        }
        selectedLocalLight_.reset();
        operations_.select(id);
        outlinerAnchor_ = {};
        marqueeDrag_.reset();
    }

    void EditorController::select(Scene::Scene& scene, std::array<float, 4>& clearColor, Scene::EntityId id)
    {
        if (id != operations_.selected() || selectedEntities().size() > 1 || lightGizmoDragging_)
            cancelGizmoDrag(scene, clearColor);
        selectedLocalLight_.reset();
        operations_.select(id);
        outlinerAnchor_ = {};
        marqueeDrag_.reset();
    }

    void EditorController::select(EditorApp& app, Scene::EntityId id)
    {
        select(app.scene(), app.clearColor(), id);
    }

    void EditorController::selectInOutliner(Scene::Scene& scene, std::array<float, 4>& clearColor, Scene::EntityId id,
                                           std::span<const Scene::EntityId> visible, bool ctrl, bool shift)
    {
        cancelGizmoDrag(scene, clearColor);
        commitPanelTransactions(scene, clearColor);
        selectedLocalLight_.reset();
        marqueeDrag_.reset();
        if (shift)
        {
            auto anchor = operations_.isSelected(outlinerAnchor_) ? outlinerAnchor_ : selected();
            auto first = std::ranges::find(visible, anchor);
            if (first == visible.end())
            {
                anchor = selected();
                first = std::ranges::find(visible, anchor);
            }
            const auto last = std::ranges::find(visible, id);
            if (first != visible.end() && last != visible.end())
            {
                const auto [low, high] = std::minmax(first, last);
                operations_.selectMany(std::span(low, high + 1), id);
                outlinerAnchor_ = anchor;
                return;
            }
        }
        if (ctrl && !shift)
            operations_.toggleSelection(id);
        else
            operations_.select(id);
        outlinerAnchor_ = selected();
    }

    void EditorController::selectLocalLight(const Scene::Scene& scene, std::optional<size_t> index)
    {
        if (index && *index >= scene.lighting().localLights.size())
            index.reset();
        if (!index)
        {
            if (selectedLocalLight_)
            {
                gizmoDrag_ = {};
                lightGizmoDragging_ = false;
                lightGizmoIndex_ = 0;
                hoveredGizmoAxis_ = GizmoAxis::None;
            }
            selectedLocalLight_.reset();
            return;
        }
        if (selectedLocalLight_ != index || lightGizmoDragging_)
        {
            gizmoDrag_ = {};
            lightGizmoDragging_ = false;
            lightGizmoIndex_ = 0;
            hoveredGizmoAxis_ = GizmoAxis::None;
        }
        operations_.clearSelection();
        outlinerAnchor_ = {};
        marqueeDrag_.reset();
        selectedLocalLight_ = index;
    }

    void EditorController::selectLocalLight(EditorApp& app, std::optional<size_t> index)
    {
        cancelGizmoDrag(app.scene(), app.clearColor());
        commitPanelTransactions(app);
        selectLocalLight(app.scene(), index);
    }

    void EditorController::pruneSelectedLocalLight(const Scene::Scene& scene) noexcept
    {
        if (selectedLocalLight_ && *selectedLocalLight_ >= scene.lighting().localLights.size())
        {
            selectedLocalLight_.reset();
            if (lightGizmoDragging_)
            {
                lightGizmoDragging_ = false;
                lightGizmoIndex_ = 0;
                gizmoDrag_ = {};
                hoveredGizmoAxis_ = GizmoAxis::None;
            }
        }
    }

    void EditorController::setGizmoMode(GizmoMode mode) noexcept
    {
        // 拖拽进行中锁定模式，避免在单次几何求解过程中切换分支或坐标轴定义。
        if (gizmoDrag_.active || lightGizmoDragging_)
            return;
        gizmoMode_ = mode;
    }

    void EditorController::setGizmoSpace(GizmoSpace space) noexcept
    {
        if (gizmoDrag_.active || lightGizmoDragging_)
            return;
        gizmoSpace_ = space;
    }

    void EditorController::toggleGizmoSpace() noexcept
    {
        setGizmoSpace(gizmoSpace_ == GizmoSpace::World ? GizmoSpace::Local : GizmoSpace::World);
    }

    void EditorController::setSnapSettings(GizmoSnapSettings settings) noexcept
    {
        snapSettings_ = sanitizeGizmoSnapSettings(settings);
    }

    void EditorController::cancelInteraction(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                             bool windowUnavailable, bool viewportVisible)
    {
        orbit_.cancel();
        cameraBookmarks_.cancelFlight();
        marqueeDrag_.reset();
        orientationGizmoActive_ = false;
        orientationGizmoDragging_ = false;
        orientationGizmoStartAxis_.reset();
        hoveredOrientationAxis_.reset();
        rightClickPending_ = false;
        rightClickDragged_ = false;
        const bool wasGizmoDragging = gizmoDrag_.active || lightGizmoDragging_;
        gizmoDrag_ = {};
        lightGizmoDragging_ = false;
        lightGizmoIndex_ = 0;
        hoveredGizmoAxis_ = GizmoAxis::None;
        extent_ = {0, 0};
        if (windowUnavailable)
            shortcutSuspended_ = true;
        // 仅因 Scene 视口折叠或关闭触发的取消只重置视口手势（含 Gizmo 拖拽），保留 Properties 面板正在进行的属性事务。
        if (windowUnavailable || viewportVisible || wasGizmoDragging)
        {
            activePanelTransaction_ = PanelTransactionKind::None;
            operations_.cancelTransaction(scene, clearColor);
        }
        else if (!operations_.inTransaction())
        {
            activePanelTransaction_ = PanelTransactionKind::None;
        }
    }

    void EditorController::cancelInteraction(EditorApp& app)
    {
        int fbWidth = 0;
        int fbHeight = 0;
        app.window().getFramebufferSize(fbWidth, fbHeight);
        const auto& raw = app.window().input();
        const bool windowUnavailable = !raw.focused() || raw.focusLost() || fbWidth <= 0 || fbHeight <= 0;
        const bool viewportVisible = app.sceneExtent().width > 0 && app.sceneExtent().height > 0;
        cancelInteraction(app.scene(), app.clearColor(), windowUnavailable, viewportVisible);
    }

    std::optional<Math::Aabb> EditorController::selectionFocusBounds(const Scene::Scene& scene) const
    {
        const auto ids = selectedEntities();
        const bool multiple = ids.size() > 1;
        std::optional<Math::Aabb> merged;
        for (const auto id : ids)
        {
            const auto entity = scene.lookup(id);
            if (!entity || (multiple && !entity->visible))
                continue;
            const auto world = scene.worldMatrix(id);
            if (!world)
                continue;
            std::optional<Math::Aabb> bounds;
            if (entity->model && entity->model->bounds())
                bounds = entity->model->bounds()->transformed(*world);
            else if (multiple && !entity->model)
            {
                const glm::vec3 position((*world)[3]);
                if (std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z))
                    bounds = Math::Aabb{position, position};
            }
            if (bounds && merged)
                merged->merge(*bounds);
            else if (bounds)
                merged = bounds;
        }
        return merged;
    }

    bool EditorController::focusSelected(Scene::Scene& scene, Render::FrameExtent extent)
    {
        auto camera = scene.camera();
        if (!orbit_.focus(camera, selectionFocusBounds(scene), extent))
            return false;
        scene.setCamera(camera);
        return true;
    }

    bool EditorController::focusSelected(EditorApp& app, Render::FrameExtent extent)
    {
        return focusSelected(app.scene(), extent);
    }

    namespace
    {
        float safeDpiScale(float dpiScale) noexcept
        {
            return (std::isfinite(dpiScale) && dpiScale > 0.0f) ? dpiScale : 1.0f;
        }
    }  // namespace

    std::optional<OrientationGizmoLayout> EditorController::orientationGizmoLayout(
        const Scene::Scene& scene, const App::ViewportRegion& region, float dpiScale) const noexcept
    {
        const float scale = safeDpiScale(dpiScale);
        const float maxRadius =
            std::min(static_cast<float>(region.size.x), static_cast<float>(region.size.y)) * 0.14f;
        const float radius = std::min(36.0f * scale, maxRadius);
        if (radius < 18.0f || region.size.x < 96.0f || region.size.y < 96.0f)
            return std::nullopt;
        const float effectiveScale = radius / 36.0f;
        const float padding = 10.0f * effectiveScale;
        const glm::vec2 center = computeOrientationGizmoCenter(region, radius, padding, statsOverlaySize_);
        return buildOrientationGizmoLayout(scene.camera().rotation(), center, radius, effectiveScale);
    }

    bool EditorController::flyToOrientationAxis(Scene::Scene& scene, OrientationAxis axis)
    {
        orbit_.synchronize(scene.camera());
        const auto from = CameraBookmarkManager::captureFromCamera(orbit_, scene.camera());
        const auto targetAngles = orbitAnglesForAxis(axis);
        CameraBookmark to = from;
        to.yaw = targetAngles.yaw;
        to.pitch = targetAngles.pitch;
        return cameraBookmarks_.startFlight(from, to);
    }

    std::optional<ViewportContextRequest> EditorController::consumeViewportContextRequest() noexcept
    {
        auto request = viewportContextRequest_;
        viewportContextRequest_.reset();
        return request;
    }

    void EditorController::input(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::FrameExtent extent,
                                 const App::ViewportRegion& region, Input::PointerValue windowSize,
                                 const App::UiInput& uiInput, float dragThreshold, float dpiScale)
    {
        extent_ = extent;
        pruneSelectedLocalLight(scene);
        const float scale = safeDpiScale(dpiScale);
        const float gizmoScreenLength = 90.0f * scale;
        const float gizmoPickTolerance = 8.0f * scale;
        if (fileAction_ != FileAction::None || pendingAction_ != PendingAction::None)
        {
            orbit_.cancel();
            marqueeDrag_.reset();
            hoveredGizmoAxis_ = GizmoAxis::None;
            if (gizmoDrag_.active || lightGizmoDragging_)
                cancelGizmoDrag(scene, clearColor);
            return;
        }
        auto camera = scene.camera();
        const auto logicalSize = region.size.x > 0 && region.size.y > 0 ? region.size : windowSize;
        const glm::vec2 cursorScreenPos(static_cast<float>(region.origin.x + uiInput.position.x),
                                        static_cast<float>(region.origin.y + uiInput.position.y));
        const bool cameraGesture = uiInput.rotate.down || uiInput.rotate.pressed || uiInput.rotate.released ||
                                   uiInput.pan.down || uiInput.pan.pressed || uiInput.pan.released ||
                                   uiInput.scroll.y != 0 || orbit_.dragging();

        // 区分独立的右键单击（弹出视口上下文菜单）与右键拖拽（旋转轨道相机）或组合键手势。
        if (uiInput.rotate.pressed && !uiInput.captureMouse && !uiInput.select.down && !uiInput.pan.down &&
            !marqueeDrag_ && !gizmoDrag_.active && !lightGizmoDragging_)
        {
            rightClickPending_ = true;
            rightClickDragged_ = false;
            rightClickStart_ = cursorScreenPos;
        }
        if (rightClickPending_)
        {
            if (uiInput.select.down || uiInput.pan.down || gizmoDrag_.active || lightGizmoDragging_ ||
                uiInput.captureMouse)
            {
                rightClickPending_ = false;
                rightClickDragged_ = false;
            }
            else if (glm::length(cursorScreenPos - rightClickStart_) >= dragThreshold)
            {
                rightClickDragged_ = true;
            }
            if (rightClickPending_ && (uiInput.rotate.released || !uiInput.rotate.down))
            {
                if (!rightClickDragged_ && extent.width && extent.height &&
                    region.size.x > 0 && region.size.y > 0)
                {
                    const glm::vec2 normalized(
                        static_cast<float>((cursorScreenPos.x - region.origin.x) / region.size.x),
                        static_cast<float>((cursorScreenPos.y - region.origin.y) / region.size.y));
                    Scene::EntityId hitEntity;
                    if (normalized.x >= 0.0f && normalized.x <= 1.0f && normalized.y >= 0.0f && normalized.y <= 1.0f)
                    {
                        if (const auto hit = scene.pick(extent, normalized))
                        {
                            hitEntity = hit->id;
                            if (!operations_.isSelected(hitEntity))
                            {
                                selectedLocalLight_.reset();
                                operations_.select(hitEntity);
                            }
                        }
                    }
                    viewportContextRequest_ = ViewportContextRequest{cursorScreenPos, hitEntity};
                }
                rightClickPending_ = false;
                rightClickDragged_ = false;
            }
        }

        // 方向轴罗盘优先拦截左键输入：短点击平滑切正交视角，拖动直接旋转轨道相机。
        const auto compassLayout = orientationGizmoLayout(scene, region, scale);
        hoveredOrientationAxis_ =
            (compassLayout && !uiInput.captureMouse) ? hitTestOrientationGizmo(*compassLayout, cursorScreenPos)
                                                     : std::nullopt;
        if (orientationGizmoActive_)
        {
            if (glm::length(cursorScreenPos - orientationGizmoStartCursor_) >= dragThreshold)
                orientationGizmoDragging_ = true;
            if (orientationGizmoDragging_ && (uiInput.delta.x != 0.0 || uiInput.delta.y != 0.0))
            {
                cameraBookmarks_.cancelFlight();
                orbit_.synchronize(camera);
                const float nextYaw = orbit_.yaw() - static_cast<float>(uiInput.delta.x) * 0.005f;
                const float nextPitch = orbit_.pitch() - static_cast<float>(uiInput.delta.y) * 0.005f;
                orbit_.setOrbitState(camera, orbit_.target(), nextYaw, nextPitch, orbit_.distance(),
                                     camera.perspective().verticalFov);
                scene.setCamera(camera);
            }
            if (uiInput.select.released || !uiInput.select.down)
            {
                if (!orientationGizmoDragging_ && orientationGizmoStartAxis_)
                    flyToOrientationAxis(scene, *orientationGizmoStartAxis_);
                orientationGizmoActive_ = false;
                orientationGizmoDragging_ = false;
                orientationGizmoStartAxis_.reset();
            }
            return;
        }
        if (compassLayout && uiInput.select.pressed && !uiInput.captureMouse && !cameraGesture && !gizmoDrag_.active &&
            !lightGizmoDragging_ && isInsideOrientationGizmo(*compassLayout, cursorScreenPos))
        {
            orientationGizmoActive_ = true;
            orientationGizmoDragging_ = false;
            orientationGizmoStartCursor_ = cursorScreenPos;
            orientationGizmoStartAxis_ = hitTestOrientationGizmo(*compassLayout, cursorScreenPos);
            marqueeDrag_.reset();
            return;
        }

        if (lightGizmoDragging_)
        {
            if (!lightGizmoEnabled_ || !selectedLocalLight_ || *selectedLocalLight_ != lightGizmoIndex_ ||
                lightGizmoIndex_ >= scene.lighting().localLights.size())
            {
                cancelLightGizmoDrag(scene, clearColor);
                return;
            }
            hoveredGizmoAxis_ = gizmoDrag_.axis;
            if (uiInput.select.down || uiInput.select.released)
            {
                const auto updated = updateGizmoDrag(gizmoDrag_, camera, extent, region, cursorScreenPos,
                                                     snapSettings_, uiInput.keyCtrl);
                auto lighting = scene.lighting();
                auto& light = lighting.localLights[lightGizmoIndex_];
                if (gizmoDrag_.mode == GizmoMode::Translate)
                {
                    light.position = updated.position();
                }
                else if (gizmoDrag_.mode == GizmoMode::Rotate && light.type == Render::LocalLightType::Spot)
                {
                    const glm::vec3 rawDir = updated.rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
                    const float lenSq = glm::dot(rawDir, rawDir);
                    if (std::isfinite(lenSq) && lenSq > 1e-8f)
                        light.direction = glm::normalize(rawDir);
                }
                operations_.setLighting(scene, clearColor, std::move(lighting));
            }
            if (uiInput.select.released || !uiInput.select.down)
            {
                lightGizmoDragging_ = false;
                lightGizmoIndex_ = 0;
                gizmoDrag_ = {};
                commitPanelTransactions(scene, clearColor);
                if (!cameraGesture && !uiInput.captureMouse && lightGizmoEnabled_ && selectedLocalLight_)
                {
                    const auto gizmo = projectLocalLightGizmo(scene, *selectedLocalLight_, gizmoMode_, extent, region,
                                                              gizmoScreenLength);
                    hoveredGizmoAxis_ = pickGizmoAxis(cursorScreenPos, gizmo, gizmoPickTolerance);
                }
                else
                {
                    hoveredGizmoAxis_ = GizmoAxis::None;
                }
            }
            return;
        }

        if (gizmoDrag_.active)
        {
            const bool group = !gizmoDrag_.groupTargets.empty();
            const bool matching = group ? std::ranges::equal(selectedEntities(), gizmoDrag_.groupSelection) &&
                std::ranges::all_of(gizmoDrag_.groupTargets, [&](const auto& target) { return scene.lookup(target.id).has_value(); })
                : selectedEntities().size() == 1;
            if (!matching || gizmoDrag_.entity != selected() || !scene.lookup(gizmoDrag_.entity))
            {
                cancelGizmoDrag(scene, clearColor);
                return;
            }
            hoveredGizmoAxis_ = gizmoDrag_.axis;
            if (uiInput.select.down || uiInput.select.released)
            {
                const auto updated = updateGizmoDrag(gizmoDrag_, camera, extent, region, cursorScreenPos,
                                                     snapSettings_, uiInput.keyCtrl);
                if (group)
                {
                    for (const auto& [id, transform] : groupGizmoTransforms(gizmoDrag_, updated))
                        scene.setTransform(id, transform);
                }
                else
                    operations_.setTransform(scene, clearColor, updated);
            }
            if (uiInput.select.released || !uiInput.select.down)
            {
                gizmoDrag_ = {};
                operations_.commitTransaction(scene, clearColor);
                if (!cameraGesture && !uiInput.captureMouse)
                {
                    const auto gizmo =
                        projectGizmo(scene, selectedEntities(), selected(), gizmoMode_, extent, region,
                                     gizmoScreenLength, gizmoSpace_);
                    hoveredGizmoAxis_ = pickGizmoAxis(cursorScreenPos, gizmo, gizmoPickTolerance);
                }
                else
                {
                    hoveredGizmoAxis_ = GizmoAxis::None;
                }
            }
            // Gizmo 拖拽活跃帧独占视口交互，屏蔽左键点选、相机轨道旋转/平移/滚轮缩放与 F 键聚焦。
            return;
        }

        const bool activeLightGizmo = lightGizmoEnabled_ && selectedLocalLight_.has_value() &&
                                      *selectedLocalLight_ < scene.lighting().localLights.size();
        if (!cameraGesture && !uiInput.captureMouse &&
            (!marqueeDrag_ || !marqueeDrag_->active))
        {
            const auto gizmo =
                activeLightGizmo
                    ? projectLocalLightGizmo(scene, *selectedLocalLight_, gizmoMode_, extent, region,
                                             gizmoScreenLength)
                    : projectGizmo(scene, selectedEntities(), selected(), gizmoMode_, extent, region,
                                   gizmoScreenLength, gizmoSpace_);
            hoveredGizmoAxis_ = pickGizmoAxis(cursorScreenPos, gizmo, gizmoPickTolerance);
        }
        else
        {
            hoveredGizmoAxis_ = GizmoAxis::None;
        }

        if (uiInput.select.pressed && !uiInput.captureMouse && !cameraGesture)
        {
            marqueeDrag_.reset();
            if (hoveredGizmoAxis_ != GizmoAxis::None)
            {
                if (activeLightGizmo)
                {
                    auto drag = beginLocalLightGizmoDrag(scene, *selectedLocalLight_, gizmoMode_, hoveredGizmoAxis_,
                                                         extent, region, cursorScreenPos, gizmoScreenLength);
                    const char* dragLabel =
                        drag.mode == GizmoMode::Rotate ? "Rotate spot light" : "Move local light";
                    if (drag.active &&
                        beginPanelTransaction(scene, clearColor, PanelTransactionKind::Lighting, dragLabel))
                    {
                        lightGizmoDragging_ = true;
                        lightGizmoIndex_ = *selectedLocalLight_;
                        gizmoDrag_ = std::move(drag);
                        return;
                    }
                }
                else
                {
                    auto drag = beginSelectionGizmoDrag(scene, selectedEntities(), selected(), gizmoMode_,
                                                        hoveredGizmoAxis_, extent, region, cursorScreenPos,
                                                        gizmoSpace_, gizmoScreenLength);
                    if (drag.active)
                    {
                        commitPanelTransactions(scene, clearColor);
                        const char* dragLabel = gizmoMode_ == GizmoMode::Translate ? "Move object"
                                                : gizmoMode_ == GizmoMode::Rotate  ? "Rotate object"
                                                                                   : "Scale object";
                        operations_.beginTransaction(scene, clearColor, dragLabel);
                        gizmoDrag_ = std::move(drag);
                    }
                }
            }
            else if (lightGizmoEnabled_)
            {
                if (const auto hitLight =
                        pickLocalLightMarker(scene, extent, region, cursorScreenPos, 12.0f * scale))
                {
                    commitPanelTransactions(scene, clearColor);
                    selectLocalLight(scene, *hitLight);
                    return;
                }
                const glm::vec2 cursor(uiInput.position.x, uiInput.position.y);
                marqueeDrag_ = MarqueeDragState{cursor, cursor, false, uiInput.keyShift, uiInput.keyCtrl};
            }
            else
            {
                const glm::vec2 cursor(uiInput.position.x, uiInput.position.y);
                marqueeDrag_ = MarqueeDragState{cursor, cursor, false, uiInput.keyShift, uiInput.keyCtrl};
            }
        }
        updateViewportSelection(scene, extent, region, uiInput, cameraGesture, dragThreshold);
        const bool userCameraInput = !uiInput.captureMouse &&
                                     (uiInput.rotate.pressed || uiInput.pan.pressed || uiInput.scroll.y != 0.0);
        if (userCameraInput || orbit_.dragging())
            cameraBookmarks_.cancelFlight();
        if (orbit_.apply(camera, uiInput, logicalSize))
        {
            cameraBookmarks_.cancelFlight();
            scene.setCamera(camera);
        }
        if (uiInput.focusPressed && !uiInput.captureKeyboard && (!marqueeDrag_ || !marqueeDrag_->active))
        {
            cameraBookmarks_.cancelFlight();
            focusSelected(scene, extent);
        }
    }

    void EditorController::updateViewportSelection(const Scene::Scene& scene, Render::FrameExtent extent,
                                                   const App::ViewportRegion& region, const App::UiInput& input,
                                                   bool cameraGesture, float dragThreshold)
    {
        if (!marqueeDrag_)
            return;
        const glm::vec2 cursor(input.position.x, input.position.y);
        const glm::vec2 size(region.size.x, region.size.y);
        const bool inside = cursor.x >= 0 && cursor.x <= size.x && cursor.y >= 0 && cursor.y <= size.y;
        // 在图像内被其他 UI 捕获时取消；已持有的框选手势允许越出图像边界。
        if (!extent.width || !extent.height || size.x <= 0 || size.y <= 0 || !std::isfinite(cursor.x) ||
            !std::isfinite(cursor.y) || cameraGesture || (input.captureMouse && inside) ||
            (!input.select.down && !input.select.pressed && !input.select.released))
        {
            marqueeDrag_.reset();
            return;
        }

        auto& drag = *marqueeDrag_;
        const auto delta = cursor - drag.startCursor;
        const float distanceSquared = std::max(glm::dot(delta, delta), input.selectDragDistanceSquared);
        if (!drag.active && distanceSquared > dragThreshold * dragThreshold)
        {
            if (scene.pick(extent, drag.startCursor / size))
            {
                marqueeDrag_.reset();
                return;
            }
            drag.active = true;
        }
        if (!drag.active && !inside)
        {
            marqueeDrag_.reset();
            return;
        }
        drag.currentCursor = cursor;
        if (!input.select.released)
            return;

        const auto completed = drag;
        const auto rect = marqueeRect(region);
        marqueeDrag_.reset();
        if (rect)
            applyViewportSelection(entitiesInMarquee(scene, extent, region, *rect), completed);
        else
        {
            const auto hit = scene.pick(extent, cursor / size);
            applyViewportSelection(hit ? std::span<const Scene::EntityId>(&hit->id, 1)
                                       : std::span<const Scene::EntityId>{}, completed);
        }
    }

    std::optional<OverlayRect> EditorController::marqueeRect(const App::ViewportRegion& region) const
    {
        if (!marqueeDrag_ || !marqueeDrag_->active)
            return std::nullopt;
        const glm::vec2 origin(region.origin.x, region.origin.y);
        const glm::vec2 size(region.size.x, region.size.y);
        const auto start = glm::clamp(marqueeDrag_->startCursor, glm::vec2(0), size);
        const auto end = glm::clamp(marqueeDrag_->currentCursor, glm::vec2(0), size);
        return OverlayRect{origin + glm::min(start, end), origin + glm::max(start, end),
                           {80, 155, 255, 64}, {105, 185, 255, 255}};
    }

    void EditorController::applyViewportSelection(std::span<const Scene::EntityId> hits, const MarqueeDragState& drag)
    {
        if (hits.empty() && (drag.toggle || drag.additive))
            return;
        selectedLocalLight_.reset();
        outlinerAnchor_ = {};
        if (drag.toggle)
        {
            for (const auto id : hits)
                operations_.toggleSelection(id);
        }
        else if (drag.additive)
        {
            for (const auto id : hits)
                operations_.addSelection(id);
        }
        else
            operations_.selectMany(hits, hits.empty() ? Scene::EntityId{} : hits.back());
    }

    void EditorController::input(EditorApp& app, Render::FrameExtent extent, const App::UiInput& uiInput,
                                 float dragThreshold)
    {
        int width = 0;
        int height = 0;
        app.window().getWindowSize(width, height);
        input(app.scene(), app.clearColor(), extent, app.viewportRegion(), {double(width), double(height)}, uiInput,
              dragThreshold, app.window().getContentScale());
    }

    void EditorController::resetCamera(Scene::Scene& scene)
    {
        cameraBookmarks_.cancelFlight();
        scene.setCamera(Scene::Camera({0, 0, 6}));
        orbit_.synchronize(scene.camera());
    }

    void EditorController::resetCamera(EditorApp& app)
    {
        resetCamera(app.scene());
    }

    void EditorController::syncCameraBookmarkScene(FileIO::FileIO* fileIO, bool reloadFile)
    {
        if (reloadFile)
        {
            cameraBookmarks_.clearAll();
            if (fileIO && projectRoot_)
            {
                std::string error;
                const auto path = CameraBookmarkManager::projectBookmarksPath(*projectRoot_);
                if (!cameraBookmarks_.loadFromFile(*fileIO, path, &error) && !error.empty())
                    Log::Registry::get("editor").warn("Cannot load camera bookmarks: {}", error);
            }
        }
        const std::string_view currentFile = operations_.currentFile();
        if (currentFile.empty())
            cameraBookmarks_.setActiveSceneKey(CameraBookmarkManager::UNSAVED_SCENE_KEY);
        else
            cameraBookmarks_.setActiveSceneKey(displayScenePath(currentFile));
    }

    bool EditorController::saveCameraBookmarkSlot(EditorApp& app, size_t slotIndex, std::string name)
    {
        if (slotIndex >= CameraBookmarkManager::MAX_SLOTS)
            return false;
        syncCameraBookmarkScene(&app.fileIO(), false);
        orbit_.synchronize(app.scene().camera());
        auto bm = CameraBookmarkManager::captureFromCamera(orbit_, app.scene().camera(), std::move(name));
        if (!cameraBookmarks_.saveSlot(slotIndex, std::move(bm)))
            return false;

        bool persisted = true;
        if (projectRoot_)
        {
            std::string error;
            const auto path = CameraBookmarkManager::projectBookmarksPath(*projectRoot_);
            if (!cameraBookmarks_.saveToFile(app.fileIO(), path, &error))
            {
                persisted = false;
                Log::Registry::get("editor").warn("Cannot save camera bookmarks: {}", error);
                operations_.setStatus(
                    fmt::format("Saved camera {} in session only (could not write bookmarks file).", slotIndex + 1),
                    NoticeLevel::Warning);
            }
        }
        if (persisted)
        {
            const auto* saved = cameraBookmarks_.slot(slotIndex);
            operations_.setStatus(
                fmt::format("Saved camera '{}' (slot {})", saved ? saved->name : "", slotIndex + 1),
                NoticeLevel::Success);
        }
        return true;
    }

    bool EditorController::flyToCameraBookmarkSlot(EditorApp& app, size_t slotIndex)
    {
        const auto* target = cameraBookmarks_.slot(slotIndex);
        if (!target)
            return false;
        orbit_.synchronize(app.scene().camera());
        const auto from = CameraBookmarkManager::captureFromCamera(orbit_, app.scene().camera());
        if (!cameraBookmarks_.startFlight(from, *target))
            return false;
        return true;
    }

    bool EditorController::removeCameraBookmarkSlot(EditorApp& app, size_t slotIndex)
    {
        if (!cameraBookmarks_.removeSlot(slotIndex))
            return false;
        if (projectRoot_)
        {
            std::string error;
            const auto path = CameraBookmarkManager::projectBookmarksPath(*projectRoot_);
            if (!cameraBookmarks_.saveToFile(app.fileIO(), path, &error))
                Log::Registry::get("editor").warn("Cannot save camera bookmarks: {}", error);
        }
        operations_.setStatus(fmt::format("Removed camera slot {}", slotIndex + 1), NoticeLevel::Info);
        return true;
    }

    bool EditorController::updateCameraFlight(EditorApp& app, double deltaSeconds)
    {
        if (!cameraBookmarks_.isFlying())
            return false;
        const auto next = cameraBookmarks_.updateFlight(deltaSeconds);
        if (!next)
            return false;
        auto camera = app.scene().camera();
        CameraBookmarkManager::applyToCamera(*next, orbit_, camera);
        app.scene().setCamera(camera);
        return true;
    }

    void EditorController::handleShortcuts(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                           const ShortcutInput& state)
    {
        if (!state.focused || state.focusLost)
        {
            shortcutSuspended_ = true;
            return;
        }
        if (state.escapePressed && lightGizmoDragging_)
        {
            cancelLightGizmoDrag(scene, clearColor);
            return;
        }
        if (shortcutSuspended_)
        {
            if (state.inputQueueEmpty && !state.wDown && !state.eDown && !state.rDown && !state.xDown &&
                !state.zDown && !state.yDown && !state.sDown && !state.dDown && !state.deleteDown && !state.endDown &&
                !state.hDown && !state.f2Down)
                shortcutSuspended_ = false;
            return;
        }
        if (state.wantTextInput || fileAction_ != FileAction::None || pendingAction_ != PendingAction::None ||
            state.popupOpen || operations_.inTransaction() || orbit_.dragging() || gizmoDrag_.active ||
            lightGizmoDragging_)
            return;
        if (state.keySuper)
            return;
        if (state.keyAlt)
        {
            if (!state.keyCtrl && !state.keyShift && state.hPressed)
                showAll(scene, clearColor);
            return;
        }
        if (state.keyCtrl)
        {
            if (!state.keyShift && state.zPressed)
                undo(scene, clearColor);
            else if ((!state.keyShift && state.yPressed) || (state.keyShift && state.zPressed))
                redo(scene, clearColor);
            else if (!state.keyShift && state.sPressed)
                requestSave();
            else if (!state.keyShift && state.dPressed)
                duplicateSelected(scene, clearColor);
            return;
        }
        if (state.mouseRightDown || state.mouseMiddleDown)
            return;
        if (state.wPressed)
            setGizmoMode(GizmoMode::Translate);
        else if (state.ePressed)
            setGizmoMode(GizmoMode::Rotate);
        else if (state.rPressed)
            setGizmoMode(GizmoMode::Scale);
        else if (state.xPressed)
            toggleGizmoSpace();
        else if (state.deletePressed)
            deleteSelected(scene, clearColor);
        else if (state.endPressed)
            snapSelectedToGround(scene, clearColor);
        else if (!state.keyShift && state.hPressed && !selectedEntities().empty())
            setSelectedVisible(scene, clearColor, false);
        else if (!state.keyShift && state.f2Pressed && selectedEntities().size() == 1u && selected().valid())
            renameRequested_ = true;
    }

    void EditorController::handleShortcuts(EditorApp& app, const ShortcutInput& state)
    {
        handleShortcuts(app.scene(), app.clearColor(), state);
    }

    ViewportOverlay EditorController::buildViewportOverlay(const Scene::Scene& scene, Render::FrameExtent extent,
                                                           const App::ViewportRegion& region, float dpiScale) const
    {
        ViewportOverlay overlay;
        overlay.clipMin = {static_cast<float>(region.origin.x), static_cast<float>(region.origin.y)};
        overlay.clipMax = {static_cast<float>(region.origin.x + region.size.x),
                           static_cast<float>(region.origin.y + region.size.y)};
        if (extent.width && extent.height && region.size.x > 0 && region.size.y > 0)
            overlay.marqueeRect = marqueeRect(region);

        const float scale = safeDpiScale(dpiScale);
        const bool showLightGizmo = lightGizmoEnabled_ && selectedLocalLight_.has_value() &&
                                    *selectedLocalLight_ < scene.lighting().localLights.size();
        const auto gizmo =
            showLightGizmo
                ? projectLocalLightGizmo(scene, *selectedLocalLight_, gizmoMode_, extent, region, 90.0f * scale)
                : projectGizmo(scene, selectedEntities(), selected(), gizmoMode_, extent, region, 90.0f * scale,
                               gizmoSpace_);
        if (gizmo.segments.empty())
            return overlay;

        constexpr OverlayColor kHighlightColor{255, 240, 100, 255};
        constexpr OverlayColor kTrackballViewColor{235, 240, 250, 220};
        const GizmoAxis highlightedAxis = gizmoDrag_.active ? gizmoDrag_.axis : hoveredGizmoAxis_;
        const auto axisDefaultColor = [](GizmoAxis axis) -> OverlayColor {
            switch (axis)
            {
                case GizmoAxis::X: return {230, 70, 70, 255};
                case GizmoAxis::Y: return {70, 210, 90, 255};
                case GizmoAxis::Z: return {70, 140, 245, 255};
                case GizmoAxis::View: return {185, 195, 210, 88};
                case GizmoAxis::Trackball:
                case GizmoAxis::None: break;
            }
            return {255, 255, 255, 255};
        };

        overlay.lines.reserve(gizmo.segments.size());
        for (const bool drawHighlighted : {false, true})
        {
            for (const auto& gizmoSegment : gizmo.segments)
            {
                const bool highlighted =
                    gizmoSegment.axis != GizmoAxis::None && gizmoSegment.axis == highlightedAxis;
                if (highlighted != drawHighlighted)
                    continue;
                const bool isViewRing = gizmoSegment.axis == GizmoAxis::View;
                const bool isTrackballHint =
                    !highlighted && isViewRing && highlightedAxis == GizmoAxis::Trackball;
                OverlayColor color = highlighted ? kHighlightColor : axisDefaultColor(gizmoSegment.axis);
                float thickness = (highlighted ? 3.5f : (isViewRing ? 1.3f : 2.2f)) * scale;
                if (isTrackballHint)
                {
                    color = kTrackballViewColor;
                    thickness = 2.4f * scale;
                }
                else if (gizmoDrag_.active && !highlighted)
                {
                    // 拖拽期间淡化非活跃轴，聚焦当前旋转/平移方向。
                    color.a = static_cast<uint8_t>(color.a / 4);
                    thickness = (isViewRing ? 1.0f : 1.5f) * scale;
                }
                overlay.lines.push_back({gizmoSegment.segment, color, thickness});
            }
        }
        return overlay;
    }

    ViewportOverlay EditorController::buildViewportOverlay(EditorApp& app) const
    {
        return buildViewportOverlay(app.scene(), app.sceneExtent(), app.viewportRegion(),
                                    app.window().getContentScale());
    }

    void EditorController::cancelGizmoDrag(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        if (lightGizmoDragging_)
        {
            cancelLightGizmoDrag(scene, clearColor);
            return;
        }
        hoveredGizmoAxis_ = GizmoAxis::None;
        if (!gizmoDrag_.active)
            return;
        gizmoDrag_ = {};
        operations_.cancelTransaction(scene, clearColor);
    }

    void EditorController::cancelLightGizmoDrag(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        hoveredGizmoAxis_ = GizmoAxis::None;
        if (!lightGizmoDragging_)
            return;
        lightGizmoDragging_ = false;
        lightGizmoIndex_ = 0;
        gizmoDrag_ = {};
        activePanelTransaction_ = PanelTransactionKind::None;
        operations_.cancelTransaction(scene, clearColor);
    }

    void EditorController::syncViewportExtent(Render::FrameExtent extent) noexcept
    {
        if (extent.width > 0 && extent.height > 0)
            extent_ = extent;
    }

}  // namespace Incubator::Editor
