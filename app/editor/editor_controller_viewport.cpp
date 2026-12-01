#include "editor_controller.h"

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <utility>

#include "editor_app.h"
#include "runtime/model/prepared_model.h"
#include "runtime/scene/scene.h"

namespace Incubator::Editor
{
    void EditorController::select(Scene::EntityId id)
    {
        if (id != operations_.selected() || selectedEntities().size() > 1)
        {
            gizmoDrag_ = {};
            hoveredGizmoAxis_ = GizmoAxis::None;
        }
        operations_.select(id);
        outlinerAnchor_ = {};
        marqueeDrag_.reset();
    }

    void EditorController::select(Scene::Scene& scene, std::array<float, 4>& clearColor, Scene::EntityId id)
    {
        if (id != operations_.selected() || selectedEntities().size() > 1)
            cancelGizmoDrag(scene, clearColor);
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

    void EditorController::setGizmoMode(GizmoMode mode) noexcept
    {
        // 拖拽进行中锁定模式，避免在单次几何求解过程中切换分支或坐标轴定义。
        if (gizmoDrag_.active)
            return;
        gizmoMode_ = mode;
    }

    void EditorController::setGizmoSpace(GizmoSpace space) noexcept
    {
        if (gizmoDrag_.active)
            return;
        gizmoSpace_ = space;
    }

    void EditorController::toggleGizmoSpace() noexcept
    {
        setGizmoSpace(gizmoSpace_ == GizmoSpace::World ? GizmoSpace::Local : GizmoSpace::World);
    }

    void EditorController::cancelInteraction(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                             bool windowUnavailable, bool viewportVisible)
    {
        orbit_.cancel();
        marqueeDrag_.reset();
        const bool wasGizmoDragging = gizmoDrag_.active;
        gizmoDrag_ = {};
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

    bool EditorController::focusSelected(Scene::Scene& scene, Render::FrameExtent extent)
    {
        if (selectedEntities().size() != 1)
            return false;
        const auto* entity = scene.find(operations_.selected());
        if (!entity || !entity->model || !entity->model->bounds())
            return false;
        const auto world = scene.worldMatrix(entity->id);
        if (!world)
            return false;
        const auto bounds = entity->model->bounds()->transformed(*world);
        auto camera = scene.camera();
        if (!orbit_.focus(camera, bounds, extent))
            return false;
        scene.setCamera(camera);
        return true;
    }

    bool EditorController::focusSelected(EditorApp& app, Render::FrameExtent extent)
    {
        return focusSelected(app.scene(), extent);
    }

    void EditorController::input(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::FrameExtent extent,
                                 const App::ViewportRegion& region, Input::PointerValue windowSize,
                                 const App::UiInput& uiInput, float dragThreshold)
    {
        extent_ = extent;
        if (fileAction_ != FileAction::None || pendingAction_ != PendingAction::None)
        {
            orbit_.cancel();
            marqueeDrag_.reset();
            hoveredGizmoAxis_ = GizmoAxis::None;
            if (gizmoDrag_.active)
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

        if (gizmoDrag_.active)
        {
            if (selectedEntities().size() != 1 || gizmoDrag_.entity != selected() || !scene.find(gizmoDrag_.entity))
            {
                cancelGizmoDrag(scene, clearColor);
                return;
            }
            hoveredGizmoAxis_ = gizmoDrag_.axis;
            if (uiInput.select.down)
            {
                const auto updated = updateGizmoDrag(gizmoDrag_, camera, extent, region, cursorScreenPos);
                operations_.setTransform(scene, clearColor, updated);
            }
            if (uiInput.select.released || !uiInput.select.down)
            {
                gizmoDrag_ = {};
                operations_.commitTransaction(scene, clearColor);
                if (!cameraGesture && !uiInput.captureMouse && selectedEntities().size() == 1)
                {
                    const auto gizmo =
                        projectGizmo(scene, operations_.selected(), gizmoMode_, extent, region, 90.0f, gizmoSpace_);
                    hoveredGizmoAxis_ = pickGizmoAxis(cursorScreenPos, gizmo);
                }
                else
                {
                    hoveredGizmoAxis_ = GizmoAxis::None;
                }
            }
            // Gizmo 拖拽活跃帧独占视口交互，屏蔽左键点选、相机轨道旋转/平移/滚轮缩放与 F 键聚焦。
            return;
        }

        if (!cameraGesture && !uiInput.captureMouse && selectedEntities().size() == 1 &&
            (!marqueeDrag_ || !marqueeDrag_->active))
        {
            const auto gizmo =
                projectGizmo(scene, operations_.selected(), gizmoMode_, extent, region, 90.0f, gizmoSpace_);
            hoveredGizmoAxis_ = pickGizmoAxis(cursorScreenPos, gizmo);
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
                if (const auto* entity = scene.find(operations_.selected()))
                {
                    bool canDrag = true;
                    std::optional<glm::vec3> worldOrigin;
                    glm::dmat4 inverseParentWorld(1.0);
                    glm::dquat parentWorldRotation(1.0, 0.0, 0.0, 0.0);
                    if (entity->parent.valid())
                    {
                        const auto parentWorld = scene.worldMatrix(entity->parent);
                        const auto entityWorld = scene.worldMatrix(entity->id);
                        if (!parentWorld || !entityWorld)
                        {
                            canDrag = false;
                        }
                        else
                        {
                            const double det = glm::determinant(glm::dmat3(*parentWorld));
                            if (!std::isfinite(det) || std::abs(det) <= 1e-8)
                            {
                                canDrag = false;
                            }
                            else
                            {
                                worldOrigin = glm::vec3((*entityWorld)[3]);
                                inverseParentWorld = glm::inverse(glm::dmat4(*parentWorld));
                                Scene::EntityId cursor = entity->parent;
                                const size_t limit = scene.entities().size();
                                for (size_t step = 0; cursor.valid() && step < limit; ++step)
                                {
                                    const auto* node = scene.find(cursor);
                                    if (!node)
                                        break;
                                    parentWorldRotation =
                                        glm::normalize(glm::dquat(node->transform.rotation()) * parentWorldRotation);
                                    cursor = node->parent;
                                }
                            }
                        }
                    }
                    const auto drag = canDrag
                                          ? beginGizmoDrag(operations_.selected(), gizmoMode_, hoveredGizmoAxis_,
                                                           entity->transform, camera, extent, region, cursorScreenPos,
                                                           90.0f, worldOrigin, inverseParentWorld, gizmoSpace_,
                                                           parentWorldRotation)
                                          : GizmoDragState{};
                    if (drag.active)
                    {
                        commitPanelTransactions(scene, clearColor);
                        operations_.beginTransaction(scene, clearColor);
                        gizmoDrag_ = drag;
                    }
                }
            }
            else
            {
                const glm::vec2 cursor(uiInput.position.x, uiInput.position.y);
                marqueeDrag_ = MarqueeDragState{cursor, cursor, false, uiInput.keyShift, uiInput.keyCtrl};
            }
        }
        updateViewportSelection(scene, extent, region, uiInput, cameraGesture, dragThreshold);
        if (orbit_.apply(camera, uiInput, logicalSize))
            scene.setCamera(camera);
        if (uiInput.focusPressed && !uiInput.captureKeyboard && (!marqueeDrag_ || !marqueeDrag_->active))
            focusSelected(scene, extent);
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
              dragThreshold);
    }

    void EditorController::resetCamera(Scene::Scene& scene)
    {
        scene.setCamera(Scene::Camera({0, 0, 6}));
        orbit_.synchronize(scene.camera());
    }

    void EditorController::resetCamera(EditorApp& app)
    {
        resetCamera(app.scene());
    }

    void EditorController::handleShortcuts(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                           const ShortcutInput& state)
    {
        if (!state.focused || state.focusLost)
        {
            shortcutSuspended_ = true;
            return;
        }
        if (shortcutSuspended_)
        {
            if (state.inputQueueEmpty && !state.wDown && !state.eDown && !state.rDown && !state.xDown &&
                !state.zDown && !state.yDown && !state.sDown && !state.dDown && !state.deleteDown)
                shortcutSuspended_ = false;
            return;
        }
        if (state.wantTextInput || fileAction_ != FileAction::None || pendingAction_ != PendingAction::None ||
            state.popupOpen || operations_.inTransaction() || orbit_.dragging() || gizmoDrag_.active)
            return;
        if (state.keyAlt || state.keySuper)
            return;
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
    }

    void EditorController::handleShortcuts(EditorApp& app, const ShortcutInput& state)
    {
        handleShortcuts(app.scene(), app.clearColor(), state);
    }

    ViewportOverlay EditorController::buildViewportOverlay(const Scene::Scene& scene, Render::FrameExtent extent,
                                                           const App::ViewportRegion& region) const
    {
        ViewportOverlay overlay;
        overlay.clipMin = {static_cast<float>(region.origin.x), static_cast<float>(region.origin.y)};
        overlay.clipMax = {static_cast<float>(region.origin.x + region.size.x),
                           static_cast<float>(region.origin.y + region.size.y)};
        if (extent.width && extent.height && region.size.x > 0 && region.size.y > 0)
            overlay.marqueeRect = marqueeRect(region);

        const auto boxSegments = projectSelectionBoxes(scene, selectedEntities(), extent, region);
        const auto gizmo = projectGizmo(scene, selectedEntities().size() == 1 ? selected() : Scene::EntityId{},
                                        gizmoMode_, extent, region, 90.0f, gizmoSpace_);
        if (boxSegments.empty() && gizmo.segments.empty())
            return overlay;

        constexpr OverlayColor kBoxColor{255, 200, 64, 255};
        constexpr OverlayColor kHighlightColor{255, 240, 100, 255};
        constexpr OverlayColor kTrackballViewColor{235, 240, 250, 240};
        const GizmoAxis highlightedAxis = gizmoDrag_.active ? gizmoDrag_.axis : hoveredGizmoAxis_;
        const auto axisDefaultColor = [](GizmoAxis axis) -> OverlayColor {
            switch (axis)
            {
                case GizmoAxis::X: return {230, 70, 70, 255};
                case GizmoAxis::Y: return {70, 210, 90, 255};
                case GizmoAxis::Z: return {70, 140, 245, 255};
                case GizmoAxis::View: return {185, 195, 210, 200};
                case GizmoAxis::Trackball:
                case GizmoAxis::None: break;
            }
            return {255, 255, 255, 255};
        };

        overlay.lines.reserve(boxSegments.size() + gizmo.segments.size());
        for (const auto& segment : boxSegments)
            overlay.lines.push_back({segment, kBoxColor, 2.0f});
        for (const bool drawHighlighted : {false, true})
        {
            for (const auto& gizmoSegment : gizmo.segments)
            {
                const bool highlighted =
                    gizmoSegment.axis != GizmoAxis::None && gizmoSegment.axis == highlightedAxis;
                if (highlighted != drawHighlighted)
                    continue;
                OverlayColor color = highlighted ? kHighlightColor : axisDefaultColor(gizmoSegment.axis);
                float thickness = highlighted ? 3.5f : 2.5f;
                if (!highlighted && gizmoSegment.axis == GizmoAxis::View && highlightedAxis == GizmoAxis::Trackball)
                {
                    color = kTrackballViewColor;
                    thickness = 3.0f;
                }
                overlay.lines.push_back({gizmoSegment.segment, color, thickness});
            }
        }
        return overlay;
    }

    ViewportOverlay EditorController::buildViewportOverlay(EditorApp& app) const
    {
        return buildViewportOverlay(app.scene(), app.sceneExtent(), app.viewportRegion());
    }

    void EditorController::cancelGizmoDrag(Scene::Scene& scene, std::array<float, 4>& clearColor)
    {
        hoveredGizmoAxis_ = GizmoAxis::None;
        if (!gizmoDrag_.active)
            return;
        gizmoDrag_ = {};
        operations_.cancelTransaction(scene, clearColor);
    }

    void EditorController::syncViewportExtent(Render::FrameExtent extent) noexcept
    {
        if (extent.width > 0 && extent.height > 0)
            extent_ = extent;
    }

}  // namespace Incubator::Editor
