// 编译期确认控制器、操作接口与 Gizmo 头文件独立于 ImGui 与 Vulkan。
#include "app/editor/editing/editor_controller.h"
#include "app/editor/editing/editor_operations.h"
#include "app/editor/viewport/gizmo.h"
#include "app/editor/viewport/viewport_debug_lines.h"
#include "app/editor/viewport/viewport_screenshot.h"
#include "runtime/resource/asset_importer.h"
#include "runtime/scene/scene_file.h"

#ifdef IMGUI_VERSION
#error "editor_controller.h and viewport_input.h must not include imgui.h"
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glm/ext/matrix_transform.hpp>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

#include "support/hdr_fixture.h"
#include "app/common/viewport_input.h"
#include "app/editor/viewport/selection_overlay.h"
#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/asset_source.h"
#include "runtime/resource/resource_manager.h"
#include "runtime/scene/scene.h"

namespace
{
    using namespace Incubator;
    namespace fs = std::filesystem;


    TEST(EditorControllerTest, OutlinerUsesVisibleOrderAndRetainsRangeAnchor)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{};
        Editor::EditorController controller;
        const auto first = scene.createEntity();
        const auto filteredOut = scene.createEntity();
        const auto last = scene.createEntity();
        const auto child = scene.createEntity();
        ASSERT_TRUE(scene.setParent(child, first));
        const std::array visible{first, child, last};

        controller.selectInOutliner(scene, clearColor, first, visible, false, false);
        controller.selectInOutliner(scene, clearColor, last, visible, false, true);
        EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), visible));
        EXPECT_EQ(controller.selected(), last);
        EXPECT_FALSE(controller.operations().isSelected(filteredOut));
        controller.selectInOutliner(scene, clearColor, child, visible, false, true);
        EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), std::array{first, child}));
        controller.selectInOutliner(scene, clearColor, child, visible, true, false);
        EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), std::array{first}));
        EXPECT_EQ(controller.selected(), first);
        controller.selectInOutliner(scene, clearColor, last, visible, true, false);
        EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), std::array{first, last}));
        EXPECT_EQ(controller.selected(), last);
        EXPECT_EQ(scene.entityCount(), 4u);
        EXPECT_FALSE(controller.isDirty());

        const std::array changedFilter{filteredOut, child};
        controller.selectInOutliner(scene, clearColor, child, changedFilter, false, true);
        EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), std::array{child}));
    }

    TEST(EditorControllerTest, UnsavedGuardTransitionsAndFileActionsWorkWithoutWindow)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;

        // 干净状态下直接进入 Open / Exit，不触发未保存挂起。
        EXPECT_FALSE(controller.requestOpen(scene, clearColor));
        EXPECT_EQ(controller.fileAction(), Editor::FileAction::Open);
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
        controller.cancelFileAction();
        EXPECT_EQ(controller.fileAction(), Editor::FileAction::None);

        EXPECT_TRUE(controller.requestExit(scene, clearColor));
        EXPECT_TRUE(controller.exitRequested());
        controller.clearExitRequested();

        // 产生脏状态后，requestOpen / requestClear / requestExit 均挂起 PendingAction。
        const auto entityId = scene.createEntity();
        controller.select(entityId);
        EXPECT_TRUE(controller.operations().rename(scene, clearColor, "ControllerNode"));
        ASSERT_TRUE(controller.isDirty());

        EXPECT_TRUE(controller.requestOpen(scene, clearColor));
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::Open);
        controller.cancelPendingAction();
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);

        // 未关联文件时点击 Save，转入 pendingSaveAs_ + FileAction::SaveAs。
        EXPECT_TRUE(controller.requestClear(scene, clearColor));
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::Clear);
        EXPECT_FALSE(controller.resolveUnsavedSave(scene, clearColor, nullptr));
        EXPECT_TRUE(controller.pendingSaveAs());
        EXPECT_EQ(controller.fileAction(), Editor::FileAction::SaveAs);

        // 取消文件对话框时同步清理挂起状态。
        controller.cancelFileAction();
        controller.cancelPendingAction();
        EXPECT_EQ(controller.fileAction(), Editor::FileAction::None);
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);

        // 保存到沙盒文件后完成挂起动作（Clear），并将工作目录切到临时目录隔离最近记录写入。
        const auto prevCwd = fs::current_path();
        const auto tempRoot = fs::temp_directory_path() / "incubator_editor_controller_guard_test";
        fs::remove_all(tempRoot);
        fs::create_directories(tempRoot);
        struct CwdGuard
        {
            fs::path prev;
            fs::path temp;
            ~CwdGuard()
            {
                std::error_code ec;
                fs::current_path(prev, ec);
                fs::remove_all(temp, ec);
            }
        } guard{prevCwd, tempRoot};
        fs::current_path(tempRoot);
        auto fileIO = FileIO::createPlatformFileIO();
        const auto savedPath = (tempRoot / "saved_scene.json").string();
        EXPECT_TRUE(controller.requestClear(scene, clearColor));
        EXPECT_FALSE(controller.resolveUnsavedSave(scene, clearColor, fileIO.get()));
        controller.operationPath(savedPath);
        EXPECT_TRUE(controller.confirmFileAction(scene, clearColor, fileIO.get()));
        EXPECT_EQ(controller.fileAction(), Editor::FileAction::None);
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
        EXPECT_TRUE(scene.entityCount() == 0);
        EXPECT_TRUE(controller.isDirty());

        // 脏状态下 Discard 立即执行 Exit。
        scene.createEntity();
        controller.operations().setClearColor(scene, clearColor, {0.3f, 0.2f, 0.1f, 1.0f});
        EXPECT_FALSE(controller.requestExit(scene, clearColor));
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::Exit);
        EXPECT_TRUE(controller.discardPendingAction(scene, clearColor));
        EXPECT_TRUE(controller.exitRequested());
    }

    TEST(EditorControllerTest, PanelTransactionsSwitchCleanlyAndCancelOnFocusLoss)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.2f, 0.3f, 1.0f};
        Editor::EditorController controller;
        const auto id = scene.createEntity(nullptr, Scene::Transform({1.0f, 0.0f, 0.0f}), true, "PanelTarget");
        controller.select(id);

        // Entity 通道连续修改并切换到 Lighting，自动提交前一条 Entity 历史。
        ASSERT_TRUE(controller.beginPanelTransaction(scene, clearColor, Editor::PanelTransactionKind::Entity));
        EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::Entity);
        controller.operations().rename(scene, clearColor, "RenamedA");
        controller.operations().rename(scene, clearColor, "RenamedB");

        ASSERT_TRUE(controller.beginPanelTransaction(scene, clearColor, Editor::PanelTransactionKind::Lighting));
        EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::Lighting);
        EXPECT_TRUE(controller.canUndo());
        EXPECT_EQ(scene.lookup(id)->name, "RenamedB");

        auto lighting = scene.lighting();
        lighting.intensity = 2.5f;
        controller.operations().setLighting(scene, clearColor, lighting);

        // 切换到 Background 通道，自动提交 Lighting 事务。
        ASSERT_TRUE(controller.beginPanelTransaction(scene, clearColor, Editor::PanelTransactionKind::Background));
        EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::Background);
        controller.operations().setClearColor(scene, clearColor, {0.8f, 0.7f, 0.6f, 1.0f});

        // 窗口失焦触发 cancelInteraction，应回滚未提交的 Background 事务并保留前两条已提交历史。
        controller.cancelInteraction(scene, clearColor, true, true);
        EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::None);
        EXPECT_FALSE(controller.operations().inTransaction());
        EXPECT_FLOAT_EQ(clearColor[0], 0.1f);
        EXPECT_FLOAT_EQ(scene.lighting().intensity, 2.5f);

        EXPECT_TRUE(controller.undo(scene, clearColor));
        EXPECT_NE(scene.lighting().intensity, 2.5f);
        EXPECT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(id)->name, "PanelTarget");

        // 外部事务激活期间（例如 Gizmo 拖拽），面板不得劫持或误提交该事务。
        controller.operations().beginTransaction(scene, clearColor);
        ASSERT_TRUE(controller.operations().inTransaction());
        EXPECT_FALSE(controller.beginPanelTransaction(scene, clearColor, Editor::PanelTransactionKind::Entity));
        EXPECT_EQ(controller.activePanelTransaction(), Editor::PanelTransactionKind::None);
        controller.commitPanelTransactions(scene, clearColor);
        EXPECT_TRUE(controller.operations().inTransaction());
        controller.operations().cancelTransaction(scene, clearColor);
    }

    TEST(EditorControllerTest, ViewportInputGizmoDragAndOverlayAssemblyWorkWithoutWindow)
    {
        Scene::Scene scene;
        scene.setCamera(Scene::Camera({0.0f, 0.0f, 6.0f}));
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;

        const auto id = scene.createEntity(nullptr, Scene::Transform({0.0f, 0.0f, 0.0f}), true, "GizmoNode");
        controller.select(id);

        const Render::FrameExtent extent{1280, 720};
        const App::ViewportRegion region{{100.0, 50.0}, {800.0, 600.0}, true, true};
        const auto projected = Editor::projectGizmo(scene, id, Editor::GizmoMode::Translate, extent, region);
        ASSERT_TRUE(projected.visible && !projected.segments.empty());

        // 找到 X 轴线段中点作为悬停和拖拽起点。
        auto xSegIt = std::find_if(projected.segments.begin(), projected.segments.end(),
                                   [](const auto& s) { return s.axis == Editor::GizmoAxis::X; });
        ASSERT_NE(xSegIt, projected.segments.end());
        const glm::vec2 xMidScreen = (xSegIt->segment.start + xSegIt->segment.end) * 0.5f;

        App::UiInput hoverInput{};
        hoverInput.position = {xMidScreen.x - region.origin.x, xMidScreen.y - region.origin.y};
        controller.input(scene, clearColor, extent, region, {1280.0, 720.0}, hoverInput);
        EXPECT_EQ(controller.hoveredGizmoAxis(), Editor::GizmoAxis::X);
        EXPECT_FALSE(controller.gizmoDragging());

        // 无模型实体仅生成 Gizmo 图元，且高亮 X 轴线段排在末尾并以 3.5px 高亮色输出。
        const auto overlay = controller.buildViewportOverlay(scene, extent, region);
        EXPECT_FLOAT_EQ(overlay.clipMin.x, 100.0f);
        EXPECT_FLOAT_EQ(overlay.clipMin.y, 50.0f);
        ASSERT_FALSE(overlay.lines.empty());
        EXPECT_FLOAT_EQ(overlay.lines.back().thickness, 3.5f);
        EXPECT_EQ(overlay.lines.back().color.r, 255);
        EXPECT_EQ(overlay.lines.back().color.g, 240);
        EXPECT_EQ(overlay.lines.back().color.b, 100);

        // 按下开始拖拽，拖拽期间锁定 GizmoMode 切换。
        App::UiInput pressInput = hoverInput;
        pressInput.select = {true, true, false};
        controller.input(scene, clearColor, extent, region, {1280.0, 720.0}, pressInput);
        EXPECT_TRUE(controller.gizmoDragging());
        EXPECT_EQ(controller.activeGizmoAxis(), Editor::GizmoAxis::X);
        controller.setGizmoMode(Editor::GizmoMode::Rotate);
        EXPECT_EQ(controller.gizmoMode(), Editor::GizmoMode::Translate);

        // 拖动并释放提交单步历史。
        App::UiInput dragInput = hoverInput;
        dragInput.position.x += 60.0;
        dragInput.select = {true, false, false};
        controller.input(scene, clearColor, extent, region, {1280.0, 720.0}, dragInput);
        EXPECT_GT(scene.lookup(id)->transform.position().x, 0.2f);
        const auto movedPosition = scene.lookup(id)->transform.position();

        App::UiInput releaseInput = dragInput;
        releaseInput.select = {false, false, true};
        controller.input(scene, clearColor, extent, region, {1280.0, 720.0}, releaseInput);
        EXPECT_FALSE(controller.gizmoDragging());
        EXPECT_TRUE(controller.canUndo());
        EXPECT_TRUE(controller.undo(scene, clearColor));
        EXPECT_FLOAT_EQ(scene.lookup(id)->transform.position().x, 0.0f);

        // 光标移动与松键合在一个输入批次时，仍提交相同变换和一步撤销。
        controller.input(scene, clearColor, extent, region, {1280.0, 720.0}, pressInput);
        ASSERT_TRUE(controller.gizmoDragging());
        controller.input(scene, clearColor, extent, region, {1280.0, 720.0}, releaseInput);
        EXPECT_FALSE(controller.gizmoDragging());
        EXPECT_EQ(scene.lookup(id)->transform.position(), movedPosition);
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_FLOAT_EQ(scene.lookup(id)->transform.position().x, 0.0f);
        EXPECT_FALSE(controller.canUndo());
    }

    TEST(EditorControllerTest, MultiEntityGizmoDragsRootsOnceAndRollsBackOnFocusLoss)
    {
        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{100, 50}, {800, 600}, true, true};
        for (const auto mode : {Editor::GizmoMode::Translate, Editor::GizmoMode::Rotate, Editor::GizmoMode::Scale})
        {
            SCOPED_TRACE(static_cast<int>(mode));
            Scene::Scene scene;
            scene.setCamera(Scene::Camera({0, 0, 6}));
            std::array<float, 4> color{};
            Editor::EditorController controller;
            const auto left = scene.createEntity({}, Scene::Transform({-1, 0, 0}));
            const auto right = scene.createEntity({}, Scene::Transform({1, 0, 0}));
            const auto child = scene.createEntity({}, Scene::Transform({0, 1, 0}));
            ASSERT_TRUE(scene.setParent(child, left));
            const std::array selection{child, right, left};
            controller.operations().selectMany(selection, child);
            controller.setGizmoMode(mode);
            const auto axis = mode == Editor::GizmoMode::Rotate ? Editor::GizmoAxis::Z : Editor::GizmoAxis::X;
            const auto gizmo = Editor::projectGizmo(scene, selection, child, mode, extent, region);
            ASSERT_TRUE(gizmo.visible);
            EXPECT_EQ(gizmo.origin, glm::vec3(0));
            const auto mid = [](const auto& item) { return (item.segment.start + item.segment.end) * 0.5f; };
            const auto handle = std::ranges::find_if(gizmo.segments, [&](const auto& segment) {
                return segment.axis == axis && Editor::pickGizmoAxis(mid(segment), gizmo) == axis;
            });
            ASSERT_NE(handle, gizmo.segments.end());
            const auto start = mid(*handle);
            const auto radial = start - gizmo.screenOrigin;
            const auto end = mode == Editor::GizmoMode::Rotate
                                 ? gizmo.screenOrigin + glm::vec2(radial.y, -radial.x)
                                 : start + glm::vec2(60, 0);
            const auto step = [&](glm::vec2 cursor, Input::ButtonState button) {
                App::UiInput input{};
                input.position = {cursor.x - region.origin.x, cursor.y - region.origin.y};
                input.select = button;
                controller.input(scene, color, extent, region, region.size, input, 6.0f);
            };
            const auto startChild = scene.lookup(child)->transform.matrix();
            const auto worldPosition = [&](Scene::EntityId id) { return glm::vec3((*scene.worldMatrix(id))[3]); };
            step(start, {true, true, false});
            ASSERT_TRUE(controller.gizmoDragging());
            step(end, {true, false, false});
            EXPECT_FALSE(controller.canUndo());
            EXPECT_EQ(scene.lookup(child)->transform.matrix(), startChild);
            const auto leftEdited = scene.lookup(left)->transform;
            const auto rightPos = worldPosition(right);
            const auto childPos = worldPosition(child);
            if (mode == Editor::GizmoMode::Translate)
            {
                EXPECT_GT(leftEdited.position().x, -0.8f);
                EXPECT_NEAR(rightPos.x - leftEdited.position().x, 2.0f, 1e-4f);
                EXPECT_NEAR(childPos.x, leftEdited.position().x, 1e-4f);
            }
            else if (mode == Editor::GizmoMode::Rotate)
            {
                EXPECT_NEAR(leftEdited.position().x, 0.0f, 1e-4f);
                EXPECT_NEAR(leftEdited.position().y, -1.0f, 1e-4f);
                EXPECT_NEAR(rightPos.y, 1.0f, 1e-4f);
                EXPECT_NEAR(childPos.x, -1.0f, 1e-4f);
                EXPECT_NEAR(childPos.y, -1.0f, 1e-4f);
            }
            else
            {
                EXPECT_GT(leftEdited.scale().x, 1.2f);
                EXPECT_NEAR(leftEdited.position().x, -leftEdited.scale().x, 1e-4f);
                EXPECT_NEAR(rightPos.x, leftEdited.scale().x, 1e-4f);
                EXPECT_NEAR(childPos.x, leftEdited.position().x, 1e-4f);
                EXPECT_NEAR(childPos.y, 1.0f, 1e-4f);
            }
            step(end, {false, false, true});
            ASSERT_TRUE(controller.undo(scene, color));
            EXPECT_FALSE(controller.canUndo());
            EXPECT_EQ(worldPosition(left), glm::vec3(-1, 0, 0));
            EXPECT_EQ(worldPosition(right), glm::vec3(1, 0, 0));
            EXPECT_EQ(worldPosition(child), glm::vec3(-1, 1, 0));
            ASSERT_TRUE(controller.redo(scene, color));
            EXPECT_EQ(scene.lookup(left)->transform.matrix(), leftEdited.matrix());
            ASSERT_TRUE(controller.undo(scene, color));

            step(start, {true, true, false});
            ASSERT_TRUE(controller.gizmoDragging());
            step(end, {true, false, false});
            EXPECT_EQ(worldPosition(right), rightPos);
            controller.cancelInteraction(scene, color, true, true);
            EXPECT_FALSE(controller.gizmoDragging());
            EXPECT_FALSE(controller.canUndo());
            EXPECT_EQ(worldPosition(left), glm::vec3(-1, 0, 0));
            EXPECT_EQ(worldPosition(right), glm::vec3(1, 0, 0));
            EXPECT_EQ(worldPosition(child), glm::vec3(-1, 1, 0));
            EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), selection));
        }
    }

    TEST(EditorControllerTest, CtrlInvertsSnapDuringSingleAndGroupDrags)
    {
        const Render::FrameExtent extent{800, 600};
        const App::ViewportRegion region{{100, 50}, {800, 600}, true, true};
        for (const bool group : {false, true})
        {
            SCOPED_TRACE(group);
            Scene::Scene scene;
            scene.setCamera(Scene::Camera({0, 0, 6}));
            std::array<float, 4> color{};
            Editor::EditorController controller;
            const auto left = scene.createEntity({}, Scene::Transform({-1, 0, 0}));
            const auto right = scene.createEntity({}, Scene::Transform({1, 0, 0}));
            if (group)
                controller.operations().selectMany(std::array{left, right}, left);
            else
                controller.select(left);
            const auto gizmo = Editor::projectGizmo(scene, controller.selectedEntities(), left,
                Editor::GizmoMode::Translate, extent, region);
            const auto handle = std::ranges::find_if(gizmo.segments, [](const auto& segment) {
                return segment.axis == Editor::GizmoAxis::X;
            });
            ASSERT_NE(handle, gizmo.segments.end());
            const auto start = 0.5f * (handle->segment.start + handle->segment.end);
            const auto step = [&](glm::vec2 cursor, Input::ButtonState button, bool ctrl) {
                App::UiInput input{};
                input.position = {cursor.x - region.origin.x, cursor.y - region.origin.y};
                input.select = button;
                input.keyCtrl = ctrl;
                controller.input(scene, color, extent, region, region.size, input, 6.0f);
            };
            step(start, {true, true, false}, false);
            ASSERT_TRUE(controller.gizmoDragging());
            const auto end = start + glm::vec2(80, 0);
            step(end, {true, false, false}, false);
            const float continuous = scene.lookup(left)->transform.position().x;
            EXPECT_GT(continuous, -0.4f);
            EXPECT_LT(continuous, -0.25f);
            step(end, {true, false, false}, true);
            EXPECT_FLOAT_EQ(scene.lookup(left)->transform.position().x, -0.5f);
            EXPECT_FLOAT_EQ(scene.lookup(right)->transform.position().x, group ? 1.5f : 1.0f);
            controller.setSnapSettings({true});
            step(end, {true, false, false}, true);
            EXPECT_FLOAT_EQ(scene.lookup(left)->transform.position().x, continuous);
            step(end, {true, false, false}, false);
            EXPECT_FLOAT_EQ(scene.lookup(left)->transform.position().x, -0.5f);
            EXPECT_FALSE(controller.canUndo());
            step(end, {false, false, true}, false);
            ASSERT_TRUE(controller.undo(scene, color));
            EXPECT_FALSE(controller.canUndo());
            EXPECT_FLOAT_EQ(scene.lookup(left)->transform.position().x, -1.0f);
            EXPECT_FLOAT_EQ(scene.lookup(right)->transform.position().x, 1.0f);
            EXPECT_TRUE(controller.snapSettings().enabled);
        }
    }

    TEST(EditorControllerTest, SnapSettingsClampWithoutChangingSceneJsonOrHistory)
    {
        Scene::Scene scene;
        scene.createEntity();
        std::array<float, 4> color{};
        Editor::EditorController controller;
        auto io = FileIO::createPlatformFileIO();
        const std::string path = "cpu-gizmo-snap-session.json";
        const auto contents = [&] {
            std::ifstream stream(path, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(stream), {});
        };
        ASSERT_TRUE(controller.operations().save(*io, scene, color, path));
        const auto original = contents();
        ASSERT_FALSE(original.empty());
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        controller.setSnapSettings({true, -1.0f, 0.0f, nan});
        EXPECT_TRUE(controller.snapSettings().enabled);
        EXPECT_FLOAT_EQ(controller.snapSettings().translateStep, 0.01f);
        EXPECT_FLOAT_EQ(controller.snapSettings().rotateStepDegrees, 1.0f);
        EXPECT_FLOAT_EQ(controller.snapSettings().scaleStep, 0.1f);
        controller.setSnapSettings({false, inf, nan, 0.001f});
        EXPECT_FALSE(controller.snapSettings().enabled);
        EXPECT_FLOAT_EQ(controller.snapSettings().translateStep, 0.5f);
        EXPECT_FLOAT_EQ(controller.snapSettings().rotateStepDegrees, 15.0f);
        EXPECT_FLOAT_EQ(controller.snapSettings().scaleStep, 0.01f);
        EXPECT_FALSE(controller.isDirty());
        EXPECT_FALSE(controller.canUndo());
        EXPECT_FALSE(controller.canRedo());
        ASSERT_TRUE(controller.operations().save(*io, scene, color, path));
        EXPECT_EQ(contents(), original);
        fs::remove(path);
    }

    TEST(EditorControllerTest, SelectionFocusMergesVisibleWorldBoundsAndShortcutsEditTheGroup)
    {
        Scene::Scene scene;
        scene.setCamera(Scene::Camera({0, 0, 6}));
        std::array<float, 4> color{};
        Editor::EditorController controller;
        const auto left = scene.createEntity({}, Scene::Transform({-4, -1, 0}));
        const auto right = scene.createEntity({}, Scene::Transform({6, 4, -2}));
        ASSERT_TRUE(scene.setParent(right, left));
        const auto hidden = scene.createEntity({}, Scene::Transform({900, 0, 0}), false);
        controller.operations().selectMany(std::array{left, right, hidden}, right);
        const auto bounds = controller.selectionFocusBounds(scene);
        ASSERT_TRUE(bounds);
        EXPECT_EQ(bounds->min, glm::vec3(-4, -1, -2));
        EXPECT_EQ(bounds->max, glm::vec3(2, 3, 0));
        const Render::FrameExtent extent{800, 600};
        ASSERT_TRUE(controller.focusSelected(scene, extent));
        EXPECT_FLOAT_EQ(scene.camera().position().x, -1.0f);
        EXPECT_FLOAT_EQ(scene.camera().position().y, 1.0f);
        const auto matrices = scene.camera().matrices(extent);
        for (const auto id : {left, right})
        {
            const auto clip = matrices.projection * matrices.view * (*scene.worldMatrix(id))[3];
            EXPECT_LT(std::abs(clip.x), clip.w);
            EXPECT_LT(std::abs(clip.y), clip.w);
        }

        Editor::ShortcutInput shortcut{};
        shortcut.focused = true;
        shortcut.keyCtrl = shortcut.dPressed = true;
        controller.handleShortcuts(scene, color, shortcut);
        ASSERT_EQ(scene.entityCount(), 6u);
        ASSERT_EQ(controller.selectedEntities().size(), 3u);
        EXPECT_NE(controller.selected(), right);
        shortcut.keyCtrl = shortcut.dPressed = false;
        shortcut.deletePressed = true;
        controller.handleShortcuts(scene, color, shortcut);
        EXPECT_EQ(scene.entityCount(), 3u);
        EXPECT_TRUE(controller.selectedEntities().empty());
        EXPECT_EQ(scene.lookup(right)->parent, left);
    }

    TEST(EditorControllerTest, RefreshSceneFilesDiscoversSortedJsonAndFailsSilently)
    {
        const auto prevCwd = fs::current_path();
        const auto tempRoot = fs::temp_directory_path() / "incubator_editor_scene_files_test";
        fs::remove_all(tempRoot);
        fs::create_directories(tempRoot);

        struct CwdGuard
        {
            fs::path prev;
            fs::path temp;
            ~CwdGuard()
            {
                std::error_code ec;
                fs::current_path(prev, ec);
                fs::remove_all(temp, ec);
            }
        } guard{prevCwd, tempRoot};

        fs::current_path(tempRoot);
        auto fileIO = FileIO::createPlatformFileIO();
        Editor::EditorController controller;

        // 预设一条非错误消息，确认目录缺失时 refreshSceneFiles 静默返回空且不污染消息或错误标记。
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        scene.createEntity();
        ASSERT_TRUE(controller.operations().clear(scene, clearColor));
        const std::string beforeMsg = controller.message();
        ASSERT_FALSE(controller.messageError());

        controller.refreshSceneFiles(*fileIO);
        EXPECT_TRUE(controller.sceneFiles().empty());
        EXPECT_EQ(controller.message(), beforeMsg);
        EXPECT_FALSE(controller.messageError());

        // 创建 assets/scenes/ 下的混合文件（含 UTF-8 中文路径）与子目录，验证仅收集 .json 且按字典序排序。
        fs::create_directories(tempRoot / "assets" / "scenes" / "nested_dir");
        for (const char* rel : {"assets/scenes/z_last.json", "assets/scenes/a_first.json",
                                "assets/scenes/ignore.txt", "assets/scenes/UPPER.JSON",
                                "assets/scenes/中文场景.json"})
        {
            auto handle = fileIO->open(Utils::Utf8::toFsPath(rel),
                                       FileIO::OpenMode::ReadWrite | FileIO::OpenMode::Create |
                                           FileIO::OpenMode::Truncate);
            ASSERT_NE(handle, nullptr);
        }

        controller.refreshSceneFiles(*fileIO);
        const std::vector<std::string> expected = {
            "assets/scenes/UPPER.JSON",
            "assets/scenes/a_first.json",
            "assets/scenes/z_last.json",
            "assets/scenes/中文场景.json",
        };
        EXPECT_EQ(controller.sceneFiles(), expected);
        EXPECT_EQ(controller.message(), beforeMsg);
        EXPECT_FALSE(controller.messageError());
    }

    TEST(EditorControllerTest, SetVisibleByEntityIdDoesNotStealSelectionAndSupportsUndoRedo)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;
        const auto first = scene.createEntity(nullptr, Scene::Transform{}, true, "First");
        const auto second = scene.createEntity(nullptr, Scene::Transform{}, true, "Second");
        controller.select(first);

        ASSERT_TRUE(controller.setVisible(scene, clearColor, second, false));
        EXPECT_EQ(controller.selected(), first);
        EXPECT_FALSE(scene.lookup(second)->visible);
        EXPECT_TRUE(controller.canUndo());
        EXPECT_TRUE(controller.isDirty());

        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(controller.selected(), first);
        EXPECT_TRUE(scene.lookup(second)->visible);

        ASSERT_TRUE(controller.redo(scene, clearColor));
        EXPECT_EQ(controller.selected(), first);
        EXPECT_FALSE(scene.lookup(second)->visible);
    }

    TEST(EditorControllerTest, AssetBrowserTracksDirectoriesParentEmptyAndErrorsWithoutWindow)
    {
        const auto tempRoot = fs::temp_directory_path() / "incubator_editor_asset_browser_test";
        fs::remove_all(tempRoot);
        fs::create_directories(tempRoot / "assets" / "browser" / "empty");
        auto fileIO = FileIO::createPlatformFileIO();
        struct CleanupGuard
        {
            fs::path temp;
            ~CleanupGuard()
            {
                Resource::ResourceManager::instance().bindAssetSource(nullptr);
                std::error_code ec;
                fs::remove_all(temp, ec);
            }
        } guard{tempRoot};
        ASSERT_NE(fileIO->open(tempRoot / "assets" / "browser" / "sample.obj",
                               FileIO::OpenMode::ReadWrite | FileIO::OpenMode::Create | FileIO::OpenMode::Truncate),
                  nullptr);
        Resource::AssetSource source(*fileIO, tempRoot / "assets");
        Resource::ResourceManager::instance().bindAssetSource(&source);

        Editor::EditorController controller;
        ASSERT_TRUE(controller.browseDirectory("browser"));
        EXPECT_EQ(controller.assetDirectory(), "browser");
        EXPECT_TRUE(controller.assetError().empty());
        ASSERT_EQ(controller.assetEntries().size(), 2u);

        ASSERT_TRUE(controller.browseDirectory("browser/empty"));
        EXPECT_EQ(controller.assetDirectory(), "browser/empty");
        EXPECT_TRUE(controller.assetEntries().empty());
        EXPECT_TRUE(controller.assetError().empty());

        ASSERT_TRUE(controller.parentDirectory());
        EXPECT_EQ(controller.assetDirectory(), "browser");
        EXPECT_TRUE(controller.assetError().empty());

        ASSERT_FALSE(controller.browseDirectory("browser/missing"));
        EXPECT_NE(controller.assetError().find("browser/missing"), std::string::npos);
        EXPECT_TRUE(controller.assetEntries().empty());

        ASSERT_TRUE(controller.parentDirectory());
        EXPECT_TRUE(controller.assetDirectory().empty());
        EXPECT_TRUE(controller.assetError().empty());
        EXPECT_FALSE(controller.assetEntries().empty());

        ASSERT_TRUE(controller.locateAsset(source, "BROWSER\\empty\\..\\Sample.OBJ"));
        EXPECT_EQ(controller.assetDirectory(), "browser");
        EXPECT_EQ(controller.focusedAssetPath(), "browser/sample.obj");
        for (const char* invalid : {"", "browser/missing.obj", "/browser/sample.obj", "../outside.obj", "C:sample.obj"})
        {
            EXPECT_FALSE(controller.canLocateAsset(source, invalid));
            EXPECT_FALSE(controller.locateAsset(source, invalid));
            EXPECT_EQ(controller.focusedAssetPath(), "browser/sample.obj");
        }
        std::ofstream(tempRoot / "assets" / "Root.OBJ");
        ASSERT_TRUE(controller.locateAsset(source, "ROOT.OBJ"));
        EXPECT_TRUE(controller.assetDirectory().empty());
        EXPECT_EQ(controller.focusedAssetPath(), "root.obj");
    }

    TEST(EditorControllerTest, HdriEnumerationIsRecursiveSortedAndRefreshedExplicitly)
    {
        const auto root = fs::temp_directory_path() / "incubator_editor_hdri_picker_test";
        struct Cleanup
        {
            fs::path root;
            ~Cleanup()
            {
                std::error_code error;
                fs::remove_all(root, error);
            }
        } cleanup{root};
        fs::create_directories(root / "Skies" / "Night");
        auto io = FileIO::createPlatformFileIO();
        Resource::AssetSource source(*io, root);
        Editor::EditorController controller;
        EXPECT_TRUE(controller.hdriAssets(source).empty());
        const auto bytes = Incubator::Test::makeHdrFixture({192, 0, 0, 128}, {0, 0, 192, 128});
        for (const auto* file : {"Skies/Night/Stars.HDR", "Day.hdr"})
        {
            std::ofstream stream(root / file, std::ios::binary);
            stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            ASSERT_TRUE(stream.good());
        }
        EXPECT_TRUE(controller.hdriAssets(source).empty());
        controller.refreshHdriAssets(source);
        EXPECT_EQ(controller.hdriAssets(source), (std::vector<std::string>{"day.hdr", "skies/night/stars.hdr"}));
        EXPECT_TRUE(controller.assetDirectory().empty());
        EXPECT_TRUE(controller.assetEntries().empty());
        EXPECT_FALSE(controller.isDirty());
    }

    TEST(EditorControllerTest, ImportRefreshesAndLocatesModelWithoutChangingDocument)
    {
        const auto tempRoot = fs::temp_directory_path() / "incubator_editor_asset_import_test";
        fs::create_directories(tempRoot / "assets");
        fs::create_directories(tempRoot / "external");
        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource source(*fileIO, tempRoot / "assets");
        struct CleanupGuard
        {
            fs::path path;
            ~CleanupGuard()
            {
                Resource::ResourceManager::instance().bindAssetSource(nullptr);
                std::error_code error;
                fs::remove_all(path, error);
            }
        } guard{tempRoot};
        Resource::ResourceManager::instance().bindAssetSource(&source);
        const auto external = tempRoot / "external" / "Triangle.OBJ";
        std::ofstream(external) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";

        Editor::EditorController controller;
        const auto first = controller.importExternalModel(source, external);
        ASSERT_TRUE(first) << controller.message();
        EXPECT_EQ(*first, "models/triangle/triangle.obj");
        EXPECT_EQ(controller.assetDirectory(), "models/triangle");
        EXPECT_EQ(controller.focusedAssetPath(), *first);
        ASSERT_EQ(controller.assetEntries().size(), 1u);
        EXPECT_EQ(controller.assetEntries()[0].path, *first);
        EXPECT_EQ(controller.assetEntries()[0].kind, Resource::AssetKind::Model);
        EXPECT_FALSE(controller.messageError());

        ASSERT_TRUE(controller.browseDirectory("models"));
        EXPECT_TRUE(controller.focusedAssetPath().empty());
        const auto second = controller.importExternalModel(source, external);
        ASSERT_TRUE(second);
        EXPECT_EQ(*second, "models/triangle_1/triangle.obj");
        EXPECT_EQ(controller.assetDirectory(), "models/triangle_1");
        EXPECT_EQ(controller.focusedAssetPath(), *second);
        EXPECT_FALSE(controller.importExternalModel(source, tempRoot / "missing.obj"));
        EXPECT_TRUE(controller.messageError());
        EXPECT_NE(controller.message().find("missing.obj"), std::string::npos);
        EXPECT_EQ(controller.assetDirectory(), "models/triangle_1");
        EXPECT_EQ(controller.focusedAssetPath(), *second);
        ASSERT_EQ(controller.assetEntries().size(), 1u);
        EXPECT_EQ(controller.assetEntries()[0].path, *second);
        EXPECT_FALSE(controller.isDirty());
        EXPECT_FALSE(controller.canUndo());
    }

    TEST(EditorControllerTest, ReparentUnparentUndoRedoAndDeleteChildGuardWorkWithoutWindow)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;

        const auto parent = scene.createEntity({}, Scene::Transform({2.0f, 0.0f, 0.0f}), true, "Parent");
        const auto child = scene.createEntity({}, Scene::Transform({0.0f, 1.0f, 0.0f}), true, "Child");
        const auto beforeLocal = scene.lookup(child)->transform.position();

        // 挂接成功记 1 步历史并保持局部变换。
        ASSERT_TRUE(controller.setParent(scene, clearColor, child, parent));
        EXPECT_EQ(scene.lookup(child)->parent, parent);
        EXPECT_EQ(scene.lookup(child)->transform.position(), beforeLocal);
        EXPECT_TRUE(controller.canUndo());
        EXPECT_TRUE(controller.isDirty());

        // 重复挂接或循环挂接返回 false，不新增历史。
        EXPECT_FALSE(controller.setParent(scene, clearColor, child, parent));
        EXPECT_FALSE(controller.setParent(scene, clearColor, parent, child));

        // 删除有子级的实体被拒绝，设置错误提示且不新增历史。
        controller.select(parent);
        controller.deleteSelected(scene, clearColor);
        EXPECT_TRUE(scene.lookup(parent));
        EXPECT_TRUE(controller.messageError());
        EXPECT_NE(controller.message().find("children"), std::string::npos);

        // Undo 恢复为根，Redo 恢复挂接。
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_FALSE(scene.lookup(child)->parent.valid());
        EXPECT_FALSE(controller.canUndo());
        ASSERT_TRUE(controller.redo(scene, clearColor));
        EXPECT_EQ(scene.lookup(child)->parent, parent);

        // 解除挂接同样可撤销重做。
        ASSERT_TRUE(controller.setParent(scene, clearColor, child, {}));
        EXPECT_FALSE(scene.lookup(child)->parent.valid());
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(child)->parent, parent);
    }

    TEST(EditorControllerTest, ChildWorldAxisTranslateGizmoSolvesUnderRotatedNonUniformParent)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;
        scene.setCamera(Scene::Camera({0.0f, 0.0f, 10.0f}));

        const auto parentTx = Scene::Transform(
            {1.0f, 0.0f, 0.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 1, 0)), {2.0f, 0.5f, 3.0f});
        const auto parent = scene.createEntity({}, parentTx, true, "Parent");
        const auto child = scene.createEntity({}, Scene::Transform({1.0f, 0.0f, 0.0f}), true, "Child");
        ASSERT_TRUE(scene.setParent(child, parent));
        controller.select(child);

        const Render::FrameExtent extent{1280, 800};
        const App::ViewportRegion region{{0.0f, 0.0f}, {1280.0f, 800.0f}};

        // Translate 模式下子实体 Gizmo 锚点在世界位置。
        const auto translateGizmo = Editor::projectGizmo(scene, child, Editor::GizmoMode::Translate, extent, region);
        ASSERT_TRUE(translateGizmo.visible);
        const glm::vec3 initialWorld((*scene.worldMatrix(child))[3]);
        EXPECT_NEAR(glm::length(translateGizmo.origin - initialWorld), 0.0f, 1e-4f);

        // Rotate / Scale 模式下子实体同样显示 Gizmo（并保留 GizmoMode 状态）。
        controller.setGizmoMode(Editor::GizmoMode::Rotate);
        EXPECT_EQ(controller.gizmoMode(), Editor::GizmoMode::Rotate);
        const auto childRotateGizmo = Editor::projectGizmo(scene, child, controller.gizmoMode(), extent, region);
        EXPECT_TRUE(childRotateGizmo.visible && childRotateGizmo.hasTrackball);
        controller.setGizmoMode(Editor::GizmoMode::Scale);
        EXPECT_TRUE(Editor::projectGizmo(scene, child, controller.gizmoMode(), extent, region).visible);

        // 父级变换奇异时，Translate / Rotate / Scale 均隐藏 Gizmo。
        controller.setGizmoMode(Editor::GizmoMode::Translate);
        ASSERT_TRUE(scene.setTransform(parent, Scene::Transform({1.0f, 0.0f, 0.0f}, {1, 0, 0, 0}, {0.0f, 1.0f, 1.0f})));
        EXPECT_FALSE(Editor::projectGizmo(scene, child, Editor::GizmoMode::Translate, extent, region).visible);
        EXPECT_FALSE(Editor::projectGizmo(scene, child, Editor::GizmoMode::Rotate, extent, region).visible);
        EXPECT_FALSE(Editor::projectGizmo(scene, child, Editor::GizmoMode::Scale, extent, region).visible);

        // 恢复可逆父级并执行真实世界 X 轴平移拖拽，验证世界姿态沿 X 轴移动且局部位移正确反算。
        ASSERT_TRUE(scene.setTransform(parent, parentTx));
        const auto gizmo = Editor::projectGizmo(scene, child, Editor::GizmoMode::Translate, extent, region);
        ASSERT_TRUE(gizmo.visible);
        const auto& xSeg = gizmo.segments[0].segment;
        const glm::vec2 xMid = (xSeg.start + xSeg.end) * 0.5f;

        App::UiInput hover{};
        hover.position = {xMid.x, xMid.y};
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, hover);
        EXPECT_EQ(controller.hoveredGizmoAxis(), Editor::GizmoAxis::X);

        App::UiInput press = hover;
        press.select.down = true;
        press.select.pressed = true;
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, press);
        ASSERT_TRUE(controller.gizmoDragging());

        App::UiInput drag = hover;
        drag.position = {xMid.x + 60.0, xMid.y};
        drag.select.down = true;
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, drag);

        const glm::vec3 movedWorld((*scene.worldMatrix(child))[3]);
        EXPECT_GT(movedWorld.x, initialWorld.x + 0.1f);
        EXPECT_NEAR(movedWorld.y, initialWorld.y, 1e-4f);
        EXPECT_NEAR(movedWorld.z, initialWorld.z, 1e-4f);

        // 失焦取消应回滚到拖拽前局部位置；正常释放则提交 1 步撤销。
        controller.cancelInteraction(scene, clearColor, true, true);
        EXPECT_FALSE(controller.gizmoDragging());
        EXPECT_EQ(scene.lookup(child)->transform.position(), glm::vec3(1.0f, 0.0f, 0.0f));
        EXPECT_FALSE(controller.canUndo());

        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, hover);
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, press);
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, drag);
        App::UiInput release = drag;
        release.select.down = false;
        release.select.released = true;
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, release);
        EXPECT_TRUE(controller.canUndo());
        EXPECT_GT(glm::vec3((*scene.worldMatrix(child))[3]).x, initialWorld.x + 0.1f);
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(child)->transform.position(), glm::vec3(1.0f, 0.0f, 0.0f));
    }

    TEST(EditorControllerTest, EnvironmentSsaoAndSpotShadowChangesRoundTripThroughHistory)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;
        const auto spotEntity = scene.createEntity({}, Scene::Transform{}, true, "Spot");
        Scene::LightComponent spotLight;
        spotLight.type = Render::LocalLightType::Spot;
        ASSERT_TRUE(scene.setLight(spotEntity, spotLight));
        auto io = FileIO::createPlatformFileIO();
        const auto saved = "cpu-scene14-history.json";
        ASSERT_TRUE(controller.operations().save(*io, scene, clearColor, saved));
        ASSERT_TRUE(controller.setEnvironmentPath(scene, clearColor, "Sky/./STUDIO.HDR"));
        EXPECT_TRUE(controller.isDirty());
        EXPECT_EQ(scene.environmentPath(), "sky/studio.hdr");
        auto display = scene.display();
        display.ssaoEnabled = true;
        display.ssaoRadius = 1.0f;
        display.ssaoBias = 0.05f;
        display.ssaoIntensity = 2.0f;
        ASSERT_TRUE(controller.setDisplay(scene, clearColor, display));
        spotLight.castShadow = true;
        ASSERT_TRUE(controller.operations().setEntityLight(scene, clearColor, spotEntity, spotLight));
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_FALSE(scene.lookup(spotEntity)->light->castShadow);
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(scene.display(), Render::DisplaySettings{});
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_FALSE(controller.isDirty());
        EXPECT_TRUE(scene.environmentPath().empty());
        ASSERT_TRUE(controller.redo(scene, clearColor));
        ASSERT_TRUE(controller.redo(scene, clearColor));
        ASSERT_TRUE(controller.redo(scene, clearColor));
        EXPECT_TRUE(controller.isDirty());
        EXPECT_EQ(scene.lookup(spotEntity)->light, spotLight);
        EXPECT_EQ(scene.display(), display);
        EXPECT_EQ(scene.environmentPath(), "sky/studio.hdr");
        std::filesystem::remove(saved);
    }

    TEST(EditorControllerTest, LocalLightsAddEditRemoveUndoRedoAndPngWriteValidation)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;
        auto io = FileIO::createPlatformFileIO();
        const std::string savedPath = "cpu-local-light-undo-test.json";
        std::filesystem::remove(savedPath);
        ASSERT_TRUE(controller.operations().save(*io, scene, clearColor, savedPath));
        EXPECT_FALSE(controller.isDirty());

        ASSERT_TRUE(controller.addLocalLight(scene, clearColor, Render::LocalLightType::Point));
        const auto pointId = controller.selected();
        ASSERT_TRUE(controller.addLocalLight(scene, clearColor, Render::LocalLightType::Spot));
        const auto spotId = controller.selected();
        EXPECT_EQ(scene.lightCount(), 2u);
        EXPECT_EQ(scene.lookup(pointId)->light->type, Render::LocalLightType::Point);
        EXPECT_EQ(scene.lookup(spotId)->light->type, Render::LocalLightType::Spot);
        EXPECT_TRUE(controller.isDirty());

        // 连续面板滑块事务编辑折叠为 1 步撤销。
        ASSERT_TRUE(controller.beginPanelTransaction(scene, clearColor, Editor::PanelTransactionKind::Lighting));
        auto edited = *scene.lookup(pointId)->light;
        edited.intensity = 14.0f;
        ASSERT_TRUE(controller.operations().setEntityLight(scene, clearColor, pointId, edited));
        edited.intensity = 22.0f;
        ASSERT_TRUE(controller.operations().setEntityLight(scene, clearColor, pointId, edited));
        controller.commitPanelTransactions(scene, clearColor);
        EXPECT_FLOAT_EQ(scene.lookup(pointId)->light->intensity, 22.0f);

        ASSERT_TRUE(controller.removeLightEntity(scene, clearColor, pointId));
        EXPECT_EQ(scene.lightCount(), 1u);
        EXPECT_FALSE(scene.lookup(pointId)->light);
        EXPECT_EQ(scene.lookup(spotId)->light->type, Render::LocalLightType::Spot);

        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(scene.lightCount(), 2u);
        EXPECT_FLOAT_EQ(scene.lookup(pointId)->light->intensity, 22.0f);
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_FLOAT_EQ(scene.lookup(pointId)->light->intensity, 5.0f);
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(scene.lightCount(), 1u);
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(scene.lightCount(), 0u);
        EXPECT_FALSE(controller.isDirty());

        ASSERT_TRUE(controller.redo(scene, clearColor));
        EXPECT_EQ(scene.lightCount(), 1u);
        EXPECT_TRUE(controller.isDirty());

        // 达到 MAX_LOCAL_LIGHTS = 16 上限后继续添加返回 false。
        for (size_t i = 1; i < Render::MAX_LOCAL_LIGHTS; ++i)
            ASSERT_TRUE(controller.addLocalLight(scene, clearColor, Render::LocalLightType::Point));
        EXPECT_EQ(scene.lightCount(), Render::MAX_LOCAL_LIGHTS);
        EXPECT_FALSE(controller.addLocalLight(scene, clearColor, Render::LocalLightType::Point));
        std::filesystem::remove(savedPath);

        // PNG 编码写出基础校验（签名、IHDR/IDAT/IEND 与非法尺寸拦截）。
        const std::filesystem::path pngPath = std::filesystem::temp_directory_path() / "incubator-png-unit-test.png";
        std::filesystem::remove(pngPath);
        const std::array<uint8_t, 16> pixels{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
        Editor::writeRgba8Png(*io, pngPath, 2u, 2u, pixels);
        ASSERT_TRUE(std::filesystem::exists(pngPath));
        std::ifstream pngFile(pngPath, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(pngFile)), std::istreambuf_iterator<char>());
        pngFile.close();
        EXPECT_GT(bytes.size(), 40u);
        EXPECT_EQ(static_cast<uint8_t>(bytes[0]), 137u);
        EXPECT_EQ(bytes.substr(1, 3), "PNG");
        EXPECT_NE(bytes.find("IHDR"), std::string::npos);
        EXPECT_NE(bytes.find("IDAT"), std::string::npos);
        EXPECT_NE(bytes.find("IEND"), std::string::npos);
        EXPECT_THROW(Editor::writeRgba8Png(*io, pngPath, 0u, 2u, pixels), Error::Exception);
        EXPECT_THROW(Editor::writeRgba8Png(*io, pngPath, 3u, 2u, pixels), Error::Exception);
        std::filesystem::remove(pngPath);
    }

    TEST(EditorControllerTest, ViewportMarqueeReplacesAddsTogglesAndCancelsSelection)
    {
        Scene::Scene scene;
        constexpr Render::FrameExtent extent{800, 800};
        const App::ViewportRegion region{{100, 50}, {400, 400}, true, true};
        scene.setCamera(Scene::Camera({}, {1, 0, 0, 0}, {glm::half_pi<float>(), 0.1f, 20}));
        const auto first = scene.createEntity({}, Scene::Transform({-2, 0, -5}));
        const auto second = scene.createEntity({}, Scene::Transform({2, 0, -5}));
        scene.createEntity({}, Scene::Transform({-2, 0, -5}), false);
        scene.createEntity({}, Scene::Transform({-2, 0, 5}));
        Editor::EditorController controller;
        std::array<float, 4> clearColor{};
        const auto input = [&](Input::PointerValue position, Input::ButtonState select, bool shift = false,
                               bool ctrl = false, bool captured = false) {
            App::UiInput state{};
            state.position = position;
            state.select = select;
            state.keyShift = shift;
            state.keyCtrl = ctrl;
            state.captureMouse = captured;
            controller.input(scene, clearColor, extent, region, region.size, state, 6.0f);
        };
        const auto rectangle = [&] { return controller.buildViewportOverlay(scene, extent, region).marqueeRect; };
        const Input::ButtonState press{true, true, false}, hold{true, false, false}, release{false, false, true};

        controller.select(second);
        input({10, 10}, press);
        input({13, 12}, hold);
        EXPECT_FALSE(rectangle());
        input({190, 390}, hold);
        const auto replaceRect = rectangle();
        ASSERT_TRUE(replaceRect);
        EXPECT_EQ(replaceRect->min, glm::vec2(110, 60));
        EXPECT_EQ(replaceRect->max, glm::vec2(290, 440));
        EXPECT_EQ(controller.selected(), second);
        input({190, 390}, release);
        EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), std::array{first}));
        EXPECT_FALSE(rectangle());

        input({380, 100}, press, true);
        input({230, 500}, hold, false, false, true);
        const auto clippedRect = rectangle();
        ASSERT_TRUE(clippedRect);
        EXPECT_EQ(clippedRect->min, glm::vec2(330, 150));
        EXPECT_EQ(clippedRect->max, glm::vec2(480, 450));
        input({230, 500}, release, false, false, true);
        EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), std::array{first, second}));
        EXPECT_EQ(controller.selected(), second);

        input({190, 390}, press, false, true);
        input({10, 10}, release);
        EXPECT_TRUE(std::ranges::equal(controller.selectedEntities(), std::array{second}));

        input({10, 10}, press);
        input({190, 390}, hold);
        ASSERT_TRUE(rectangle());
        controller.cancelInteraction(scene, clearColor, true, true);
        EXPECT_FALSE(rectangle());
        input({190, 390}, release);
        EXPECT_EQ(controller.selected(), second);

        input({10, 10}, press);
        input({190, 390}, hold);
        ASSERT_TRUE(rectangle());
        controller.cancelInteraction(scene, clearColor, false, false);
        EXPECT_FALSE(rectangle());
        input({190, 390}, release);
        EXPECT_EQ(controller.selected(), second);

        input({10, 10}, press, true);
        input({10, 10}, release);
        input({10, 10}, press, false, true);
        input({10, 10}, release);
        EXPECT_EQ(controller.selected(), second);
        input({10, 10}, press);
        input({10, 10}, release);
        EXPECT_TRUE(controller.selectedEntities().empty());
        EXPECT_FALSE(controller.isDirty());
        EXPECT_FALSE(controller.canUndo());
    }

    TEST(EditorControllerTest, FileAndUnsavedDialogsBlockViewportInputAndShortcutsWithoutImGui)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;
        const auto camPos = glm::vec3(0.0f, 0.0f, 6.0f);
        scene.setCamera(Scene::Camera(camPos));
        const auto entityId = scene.createEntity(nullptr, Scene::Transform{}, true, "BlockedTarget");
        controller.select(entityId);

        const Render::FrameExtent extent{1280, 800};
        const App::ViewportRegion region{{0.0, 0.0}, {1280.0, 800.0}, true, true};
        const auto gizmo = Editor::projectGizmo(scene, entityId, Editor::GizmoMode::Translate, extent, region);
        ASSERT_TRUE(gizmo.visible);
        const glm::vec2 xMid = (gizmo.segments[0].segment.start + gizmo.segments[0].segment.end) * 0.5f;

        // 1. Open / SaveAs 弹窗打开期间应阻断视口 hover/Gizmo/相机/聚焦与快捷键。
        controller.beginOpen();
        EXPECT_EQ(controller.fileAction(), Editor::FileAction::Open);

        App::UiInput press{};
        press.position = {xMid.x, xMid.y};
        press.select.down = true;
        press.select.pressed = true;
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, press);
        EXPECT_EQ(controller.hoveredGizmoAxis(), Editor::GizmoAxis::None);
        EXPECT_FALSE(controller.gizmoDragging());

        App::UiInput orbit{};
        orbit.position = {320.0, 240.0};
        orbit.rotate = {true, true, false};
        orbit.delta = {50.0, 25.0};
        orbit.scroll = {0.0, 2.0};
        orbit.focusPressed = true;
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, orbit);
        EXPECT_EQ(scene.camera().position(), camPos);

        Editor::ShortcutInput shortcuts{};
        shortcuts.focused = true;
        shortcuts.ePressed = true;
        controller.handleShortcuts(scene, clearColor, shortcuts);
        EXPECT_EQ(controller.gizmoMode(), Editor::GizmoMode::Translate);

        controller.cancelFileAction();

        // 2. 进行中的 Gizmo 拖拽一旦打开文件对话框，下一帧 input 应立即取消拖拽并回滚变换。
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, press);
        ASSERT_TRUE(controller.gizmoDragging());
        App::UiInput drag = press;
        drag.select.pressed = false;
        drag.position = {xMid.x + 80.0, xMid.y};
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, drag);
        EXPECT_NE(scene.lookup(entityId)->transform.position(), glm::vec3(0.0f));
        EXPECT_FALSE(controller.buildViewportOverlay(scene, extent, region).marqueeRect);

        controller.beginSaveAs();
        EXPECT_EQ(controller.fileAction(), Editor::FileAction::SaveAs);

        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, drag);
        EXPECT_FALSE(controller.gizmoDragging());
        EXPECT_EQ(scene.lookup(entityId)->transform.position(), glm::vec3(0.0f));
        controller.cancelFileAction();

        // 3. 脏状态下 requestOpen 返回 true 并进入 PendingAction::Open，期间同样阻断视口输入与快捷键。
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, press);
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, drag);
        App::UiInput release = drag;
        release.select.down = false;
        release.select.released = true;
        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, release);
        const glm::vec3 committedPos = scene.lookup(entityId)->transform.position();
        EXPECT_NE(committedPos, glm::vec3(0.0f));
        ASSERT_TRUE(controller.requestOpen(scene, clearColor));
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::Open);

        controller.input(scene, clearColor, extent, region, {1280.0, 800.0}, orbit);
        EXPECT_EQ(scene.camera().position(), camPos);
        controller.handleShortcuts(scene, clearColor, shortcuts);
        EXPECT_EQ(controller.gizmoMode(), Editor::GizmoMode::Translate);
        EXPECT_EQ(scene.lookup(entityId)->transform.position(), committedPos);
    }

    TEST(EditorControllerTest, ShortcutsToggleGizmoSpaceSaveDuplicateAndDeleteWithoutImGui)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;
        const auto id = scene.createEntity({}, Scene::Transform({1.0f, 0.0f, 0.0f}), true, "Box");
        controller.select(id);

        Editor::ShortcutInput toggleSpace{};
        toggleSpace.focused = true;
        toggleSpace.xPressed = true;
        EXPECT_EQ(controller.gizmoSpace(), Editor::GizmoSpace::World);
        controller.handleShortcuts(scene, clearColor, toggleSpace);
        EXPECT_EQ(controller.gizmoSpace(), Editor::GizmoSpace::Local);
        controller.handleShortcuts(scene, clearColor, toggleSpace);
        EXPECT_EQ(controller.gizmoSpace(), Editor::GizmoSpace::World);

        // 文本输入期间应屏蔽快捷键。
        Editor::ShortcutInput textGuard = toggleSpace;
        textGuard.wantTextInput = true;
        controller.handleShortcuts(scene, clearColor, textGuard);
        EXPECT_EQ(controller.gizmoSpace(), Editor::GizmoSpace::World);

        // Ctrl+S 置位保存请求。
        Editor::ShortcutInput ctrlS{};
        ctrlS.focused = true;
        ctrlS.keyCtrl = true;
        ctrlS.sPressed = true;
        controller.handleShortcuts(scene, clearColor, ctrlS);
        EXPECT_TRUE(controller.consumeSaveRequested());
        EXPECT_FALSE(controller.consumeSaveRequested());

        // Ctrl+D 复制选中实体，Delete 删除当前选中实体。
        Editor::ShortcutInput ctrlD{};
        ctrlD.focused = true;
        ctrlD.keyCtrl = true;
        ctrlD.dPressed = true;
        controller.handleShortcuts(scene, clearColor, ctrlD);
        EXPECT_EQ(scene.entityCount(), 2u);
        EXPECT_NE(controller.selected(), id);

        Editor::ShortcutInput delKey{};
        delKey.focused = true;
        delKey.deletePressed = true;
        controller.handleShortcuts(scene, clearColor, delKey);
        EXPECT_EQ(scene.entityCount(), 1u);
        EXPECT_TRUE(scene.lookup(id));
    }

    TEST(EditorControllerTest, RecentScenesDeduplicateCapAndPersistThroughFileIO)
    {
        Editor::EditorController controller;
        for (int i = 1; i <= 10; ++i)
            controller.recordRecentScene("assets\\scenes\\scene_" + std::to_string(i) + ".json");
        ASSERT_EQ(controller.recentScenes().size(), 8u);
        EXPECT_EQ(controller.recentScenes().front(), "assets/scenes/scene_10.json");
        EXPECT_EQ(controller.recentScenes().back(), "assets/scenes/scene_3.json");

        controller.recordRecentScene("assets/scenes/scene_5.json");
        ASSERT_EQ(controller.recentScenes().size(), 8u);
        EXPECT_EQ(controller.recentScenes().front(), "assets/scenes/scene_5.json");

        auto fileIO = FileIO::createPlatformFileIO();
        const fs::path tempFile = fs::temp_directory_path() / "incubator_editor_recent_test.txt";
        std::error_code ec;
        fs::remove(tempFile, ec);
        const std::string tempPathUtf8 = Utils::Utf8::toUtf8String(tempFile);
        controller.saveRecentScenes(fileIO.get(), tempPathUtf8);

        Editor::EditorController reloaded;
        reloaded.loadRecentScenes(fileIO.get(), tempPathUtf8);
        EXPECT_EQ(reloaded.recentScenes(), controller.recentScenes());
        fs::remove(tempFile, ec);
    }

    TEST(EditorControllerTest, ProjectScopeResolvesPathsScansScenesAndBlocksCrossProjectAccess)
    {
        const fs::path root =
            fs::temp_directory_path() /
            ("incubator_proj_scope_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const fs::path projA = root / Utils::Utf8::toFsPath("项目 A");
        const fs::path projB = root / Utils::Utf8::toFsPath("项目 B");
        struct Cleanup
        {
            fs::path path;
            ~Cleanup()
            {
                std::error_code ec;
                fs::remove_all(path, ec);
            }
        } cleanup{root};

        fs::create_directories(projA / "scenes" / "sub");
        fs::create_directories(projA / "assets");
        fs::create_directories(projB / "scenes");
        fs::create_directories(projB / "assets");

        auto fileIO = FileIO::createPlatformFileIO();
        const Scene::Scene emptyScene;
        const std::array<float, 4> clearColor{0.1f, 0.2f, 0.3f, 1.0f};
        Scene::writeScene(*fileIO, Utils::Utf8::toUtf8String(projA / "scenes" / "alpha.json"),
                          Scene::captureScene(emptyScene, clearColor));
        Scene::writeScene(*fileIO, Utils::Utf8::toUtf8String(projA / "scenes" / "sub" / Utils::Utf8::toFsPath("关卡.json")),
                          Scene::captureScene(emptyScene, clearColor));
        Scene::writeScene(*fileIO, Utils::Utf8::toUtf8String(projB / "scenes" / "other.json"),
                          Scene::captureScene(emptyScene, clearColor));

        Editor::EditorController controller;
        controller.setProjectRoot(projA);
        controller.refreshSceneFiles(*fileIO);

        const std::vector<std::string> expectedScenes = {"scenes/alpha.json", "scenes/sub/关卡.json"};
        EXPECT_EQ(controller.sceneFiles(), expectedScenes);

        // 从项目内加载相对场景路径，currentFile 记录物理路径，displayScenePath 展示项目内相对路径。
        std::unique_ptr<Scene::Scene> loadedScene;
        std::array<float, 4> loadedColor{};
        ASSERT_TRUE(controller.load(loadedScene, loadedColor, fileIO.get(), "scenes/alpha.json"));
        ASSERT_NE(loadedScene, nullptr);
        EXPECT_EQ(Utils::Utf8::toFsPath(controller.scenePath()), (projA / "scenes" / "alpha.json").lexically_normal());
        EXPECT_EQ(controller.displayScenePath(controller.scenePath()), "scenes/alpha.json");
        EXPECT_EQ(std::string(controller.pathBufferData().data()), "scenes/alpha.json");

        // 另存仅输入文件名或子路径时落入当前项目 scenes/ 下，不写入外部。
        ASSERT_TRUE(controller.save(*loadedScene, loadedColor, fileIO.get(), "sub/关卡副本.JSON"));
        ASSERT_TRUE(controller.save(*loadedScene, loadedColor, fileIO.get(), "saved_short"));
        EXPECT_TRUE(fs::is_regular_file(projA / "scenes" / "saved_short.json"));
        EXPECT_EQ(controller.displayScenePath(controller.scenePath()), "scenes/saved_short.json");
        controller.refreshSceneFiles(*fileIO);
        const auto& files = controller.sceneFiles();
        EXPECT_NE(std::ranges::find(files, "scenes/saved_short.json"), files.end());
        EXPECT_NE(std::ranges::find(files, "scenes/sub/关卡副本.JSON"), files.end());

        // 制造脏状态后验证跨项目 Open/SaveAs 均被拒绝且不破坏当前文档和脏状态。
        controller.select(loadedScene->createEntity(nullptr, Scene::Transform{}, true, "Origin"));
        ASSERT_TRUE(controller.operations().rename(*loadedScene, loadedColor, "Prop"));
        EXPECT_TRUE(controller.isDirty());
        const std::string activeFileBefore = std::string(controller.scenePath());

        EXPECT_FALSE(controller.save(*loadedScene, loadedColor, fileIO.get(), "notes.txt"));
        EXPECT_NE(controller.message().find(".json"), std::string::npos);
        EXPECT_FALSE(fs::exists(projA / "scenes" / "notes.txt"));
        EXPECT_EQ(controller.scenePath(), activeFileBefore);
        EXPECT_TRUE(controller.isDirty());

        const std::string otherAbs = Utils::Utf8::toUtf8String(projB / "scenes" / "other.json");
        EXPECT_FALSE(controller.load(loadedScene, loadedColor, fileIO.get(), otherAbs));
        EXPECT_TRUE(controller.messageError());
        EXPECT_NE(controller.message().find("restart"), std::string::npos);
        EXPECT_EQ(controller.scenePath(), activeFileBefore);
        EXPECT_TRUE(controller.isDirty());

        EXPECT_FALSE(controller.load(loadedScene, loadedColor, fileIO.get(), "../项目 B/scenes/other.json"));
        EXPECT_TRUE(controller.messageError());
        EXPECT_EQ(controller.scenePath(), activeFileBefore);

        EXPECT_FALSE(controller.save(*loadedScene, loadedColor, fileIO.get(), otherAbs));
        EXPECT_TRUE(controller.messageError());
        EXPECT_EQ(controller.scenePath(), activeFileBefore);

        EXPECT_FALSE(controller.save(*loadedScene, loadedColor, fileIO.get(), "assets/escaped.json"));
        EXPECT_TRUE(controller.messageError());
        EXPECT_FALSE(fs::exists(projA / "assets" / "escaped.json"));

        // scenes/../escaped.json 折叠后位于项目根目录而非 scenes/ 下，保存时必须拒绝而不是静默落入 scenes/。
        EXPECT_FALSE(controller.save(*loadedScene, loadedColor, fileIO.get(), "scenes/../escaped.json"));
        EXPECT_TRUE(controller.messageError());
        EXPECT_FALSE(fs::exists(projA / "escaped.json"));
        EXPECT_FALSE(fs::exists(projA / "scenes" / "escaped.json"));

        // 通过弹窗 Open 流程尝试打开跨项目场景：拒绝且不触发 Unsaved changes，保留 Open 弹窗错误提示。
        controller.beginOpen();
        controller.operationPath(otherAbs);
        EXPECT_FALSE(controller.confirmFileAction(loadedScene, loadedColor, fileIO.get()));
        EXPECT_EQ(controller.fileAction(), Editor::FileAction::Open);
        EXPECT_EQ(controller.pendingAction(), Editor::PendingAction::None);
        EXPECT_TRUE(controller.messageError());
    }

    TEST(EditorControllerTest, OutlinerReparentValidationShowAllAndShortcuts)
    {
        Scene::Scene scene;
        std::array<float, 4> clearColor{0.1f, 0.1f, 0.1f, 1.0f};
        Editor::EditorController controller;

        const auto root = controller.createEmptyObject(scene, clearColor, "Root");
        const auto child = controller.createEmptyObject(scene, clearColor, "Child");
        const auto grandChild = controller.createEmptyObject(scene, clearColor, "GrandChild");
        ASSERT_TRUE(controller.setParent(scene, clearColor, child, root));
        ASSERT_TRUE(controller.setParent(scene, clearColor, grandChild, child));

        // 1. 拖拽防循环校验。
        EXPECT_FALSE(Editor::EditorController::canReparentEntity(scene, root, root));        // 自身
        EXPECT_FALSE(Editor::EditorController::canReparentEntity(scene, root, child));       // 子代
        EXPECT_FALSE(Editor::EditorController::canReparentEntity(scene, root, grandChild));  // 孙代
        EXPECT_FALSE(Editor::EditorController::canReparentEntity(scene, child, root));       // 已是当前父级
        EXPECT_FALSE(Editor::EditorController::canReparentEntity(scene, root, {}));          // 已是根节点
        EXPECT_TRUE(Editor::EditorController::canReparentEntity(scene, child, {}));          // 可解绑为根
        EXPECT_TRUE(Editor::EditorController::canReparentEntity(scene, grandChild, root));   // 可提升挂接到祖父

        // 2. showAll 单步撤销与无隐藏实体时零脏标记保护。
        ASSERT_TRUE(controller.operations().save(*FileIO::createPlatformFileIO(), scene, clearColor,
                                                 Utils::Utf8::toUtf8String(fs::temp_directory_path() /
                                                                           "outliner_show_all_tmp.json")));
        std::error_code ec;
        fs::remove(fs::temp_directory_path() / "outliner_show_all_tmp.json", ec);
        ASSERT_FALSE(controller.isDirty());
        EXPECT_FALSE(controller.showAll(scene, clearColor));
        EXPECT_FALSE(controller.isDirty());

        // 3. 快捷键：H 隐藏选中、Alt+H 全部显示、F2 触发重命名；文本输入与弹窗下屏蔽。
        controller.select(scene, clearColor, child);
        Editor::ShortcutInput textState;
        textState.focused = true;
        textState.wantTextInput = true;
        textState.hPressed = true;
        textState.f2Pressed = true;
        controller.handleShortcuts(scene, clearColor, textState);
        EXPECT_TRUE(scene.lookup(child)->visible);
        EXPECT_FALSE(controller.consumeRenameRequested());

        Editor::ShortcutInput popupState;
        popupState.focused = true;
        popupState.popupOpen = true;
        popupState.hPressed = true;
        popupState.f2Pressed = true;
        controller.handleShortcuts(scene, clearColor, popupState);
        EXPECT_TRUE(scene.lookup(child)->visible);
        EXPECT_FALSE(controller.consumeRenameRequested());

        // 正常按下 H 隐藏 child。
        Editor::ShortcutInput hideState;
        hideState.focused = true;
        hideState.hPressed = true;
        controller.handleShortcuts(scene, clearColor, hideState);
        EXPECT_FALSE(scene.lookup(child)->visible);

        // 正常按下 F2 请求行内重命名。
        Editor::ShortcutInput renameState;
        renameState.focused = true;
        renameState.f2Pressed = true;
        controller.handleShortcuts(scene, clearColor, renameState);
        EXPECT_TRUE(controller.consumeRenameRequested());
        EXPECT_FALSE(controller.consumeRenameRequested());

        // 名称未改变时 renameEntity 不入 Undo 栈。
        EXPECT_FALSE(controller.renameEntity(scene, clearColor, child, "Child"));
        EXPECT_TRUE(controller.renameEntity(scene, clearColor, child, "ChildRenamed"));
        EXPECT_EQ(scene.lookup(child)->name, "ChildRenamed");
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_EQ(scene.lookup(child)->name, "Child");

        // 隐藏多个实体后 Alt+H 单步恢复全部可见。
        ASSERT_TRUE(controller.setVisible(scene, clearColor, grandChild, false));
        Editor::ShortcutInput showAllState;
        showAllState.focused = true;
        showAllState.keyAlt = true;
        showAllState.hPressed = true;
        controller.handleShortcuts(scene, clearColor, showAllState);
        EXPECT_TRUE(scene.lookup(child)->visible);
        EXPECT_TRUE(scene.lookup(grandChild)->visible);
        ASSERT_TRUE(controller.undo(scene, clearColor));
        EXPECT_FALSE(scene.lookup(child)->visible);
        EXPECT_FALSE(scene.lookup(grandChild)->visible);
    }
}  // namespace
