#include "app/editor/ui/editor_view.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <glm/matrix.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "app/common/lighting_controls.h"
#include "app/common/startup_config.h"
#include "app/common/viewport.h"
#include "app/editor/assets/editor_asset_drag.h"
#include "app/editor/editor_resources.h"
#include "app/editor/editor_user_data.h"
#include "app/editor/ui/editor_theme.h"
#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/model/prepared_model.h"
#include "runtime/scene/scene_frame.h"
#include "app/editor/viewport/viewport_screenshot.h"

namespace Incubator::Editor
{
    EditorView::EditorView(ExternalModelPicker picker, ScreenshotPathPicker screenshotPicker,
                           DirectoryPicker directoryPicker)
        : pickExternalModel_(std::move(picker)),
          pickScreenshotPath_(std::move(screenshotPicker)),
          pickDirectory_(std::move(directoryPicker))
    {}

    void EditorView::initialize(Editor::EditorApp& app, std::string_view path)
    {
        EditorLaunchConfig launch;
        launch.startupScene = std::string(path);
        initialize(app, launch);
    }

    void EditorView::initialize(Editor::EditorApp& app, const EditorLaunchConfig& launch)
    {
        logBuffer_.attach();
        applyEditorWindowIcon(app.fileIO(), app.window());
        app.renderer().setUiStyleCallback(EditorTheme::applyEditorTheme);
        workspace_.setIniPath(app.layoutIniFilename(), app.readableLayoutIniPath());
        controller_.setRecentStoragePath(app.userConfig().recentFilePath, app.userConfig().recentWritable);
        const auto templateRoot = app.engineAssetSource().root() / "templates";
        controller_.setTemplateRoot(templateRoot);
        const auto studioTemplateRoot =
            !launch.studioTemplateRoot.empty()
                ? launch.studioTemplateRoot
                : resolveStudioTemplateRoot(launch.startupScene, templateRoot);
        const auto configuredProjectsRoot = readProjectsRootDirectory(
            app.fileIO(), Utils::Utf8::toFsPath(app.userConfig().projectsRootFilePath));
        controller_.setProjectsRootConfig(Utils::Utf8::toFsPath(app.userConfig().projectsRootFilePath),
                                          app.userConfig().projectsRootWritable, configuredProjectsRoot);
        controller_.setBeforeProjectSwitchCallback([this](EditorApp& currentApp) {
            clearMaterialPreviews(currentApp);
            resetNewScriptDialog();
            resetLuaDefinitionsDialog();
            clearScriptDiagnostic();
        });
        const auto defaultStudioRoot = !launch.defaultStudioRoot.empty()
                                           ? launch.defaultStudioRoot
                                           : defaultStudioProjectDirectory(configuredProjectsRoot);
        controller_.setStudioPaths(defaultStudioRoot, studioTemplateRoot);
        if (launch.projectRoot)
            controller_.setProjectRoot(*launch.projectRoot);
        controller_.operations().setNoticeSink([this](NoticeLevel level, std::string_view message) {
            toasts_.push(level, std::string(message));
        });
        controller_.initialize(app, launch.startupScene);
        if (!app.userConfig().warning.empty())
            controller_.operations().setStatus(app.userConfig().warning, NoticeLevel::Warning);
        if (!launch.startupNotice.empty())
            controller_.operations().setStatus(launch.startupNotice,
                                               launch.startupNoticeError ? NoticeLevel::Error : NoticeLevel::Info);
        if (launch.startupScene.empty() && launch.offerStudioRestorePrompt)
            controller_.beginCreateStudioCopy(launch.startupNotice, launch.startupNoticeError);
        else if (launch.startupScene.empty() && launch.openScenePrompt)
            controller_.beginOpen();
        registerCommands(app);
        app.setDebugLineBuilder([this, &app](const Scene::SceneFrame& frame, std::vector<Render::DebugLine>& out) {
            out = buildViewportDebugLinesForSelection(app.scene(), controller_.selectedEntities(), debugOptions_,
                                                      frame.shadow);
        });
        app.setSelectedEntitiesProvider([this]() -> std::span<const Scene::EntityId> {
            return debugOptions_.showSelectionOutline ? controller_.selectedEntities() : std::span<const Scene::EntityId>{};
        });
    }

    bool EditorView::exportScreenshot(Editor::EditorApp& app, const std::filesystem::path& path)
    {
        try
        {
            const auto captured = app.renderer().captureLastSceneViewport();
            if (!captured)
            {
                controller_.operations().setStatus("No rendered viewport image available to export", true);
                return false;
            }
            writeRgba8Png(app.fileIO(), path, captured->extent.width, captured->extent.height, captured->rgba8);
            controller_.operations().setStatus(
                fmt::format("Exported viewport PNG to '{}'", Utils::Utf8::toUtf8String(path.filename())),
                NoticeLevel::Success);
            return true;
        }
        catch (const Error::Exception& e)
        {
            controller_.operations().setStatus(fmt::format("Screenshot export failed: {}", e.message()), true);
            return false;
        }
    }

    bool EditorView::requestExportScreenshot(Editor::EditorApp& app)
    {
        if (!pickScreenshotPath_)
            return false;
        try
        {
            const auto path = pickScreenshotPath_(app);
            if (!path)
                return false;
            return exportScreenshot(app, *path);
        }
        catch (const Error::Exception& e)
        {
            controller_.operations().setStatus(fmt::format("Screenshot export failed: {}", e.message()), true);
            return false;
        }
    }

    void EditorView::layout(Editor::EditorApp& app)
    {
        if (game_)
        {
            playLayout(app);
            return;
        }
        controller_.setLightGizmoEnabled(debugOptions_.showLightGizmos);
        menu(app);
        toolbar(app);
        statusBar(app);
        workspace_.begin();
        viewportAssetDropped_ = false;
        app.sceneViewport("Scene", &viewportOpen_, [&] { viewportToolbar(app); },
                          [&] { viewportAssetTarget(app); });
        controller_.syncViewportExtent(app.sceneExtent());
    }

    void EditorView::viewportAssetTarget(EditorApp& app)
    {
        if (!ImGui::BeginDragDropTarget())
            return;
        if (const auto* payload = ImGui::AcceptDragDropPayload(MODEL_ASSET_PAYLOAD,
                ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
        {
            if (payload->IsPreview())
                ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                    ImGui::GetColorU32(EditorTheme::accentHoverColor()),
                                                    0.0f, 0, 2.0f);
            if (payload->IsDelivery())
            {
                viewportAssetDropped_ = true;
                const auto path = assetPayloadPath(*payload);
                const auto cursor = ImGui::GetMousePos();
                const auto position = modelDropPosition(app.scene().camera(), app.sceneExtent(),
                                                         app.viewportRegion(), {cursor.x, cursor.y});
                if (position && !path.empty())
                {
                    controller_.commitPanelTransactions(app);
                    controller_.addModel(app, path, Scene::Transform(*position));
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    void EditorView::toggleFocusViewport() noexcept
    {
        viewportOpen_ = true;
        focusViewport_.toggle(objectsOpen_, propertiesOpen_, assetsOpen_, consoleOpen_);
    }

    void EditorView::revealLocatedAsset() noexcept
    {
        focusViewport_.clearOnManualPanelChange();
        assetsOpen_ = true;
        revealLocatedAsset_ = true;
    }

    void EditorView::restoreLayout()
    {
        focusViewport_.clearOnManualPanelChange();
        viewportOpen_ = objectsOpen_ = propertiesOpen_ = assetsOpen_ = consoleOpen_ = true;
        workspace_.reset();
    }

    void EditorView::input(Editor::EditorApp& app, Render::FrameExtent extent, const App::UiInput& input)
    {
        if (game_)
            return;
        controller_.setLightGizmoEnabled(debugOptions_.showLightGizmos);
        const auto& io = ImGui::GetIO();
        auto viewportInput = input;
        viewportInput.captureMouse |= viewportAssetDropped_ || ImGui::GetDragDropPayload() != nullptr;
        controller_.input(app, extent, viewportInput, io.MouseDragThreshold);
    }

    void EditorView::ui(Editor::EditorApp& app)
    {
        if (game_)
            return;
        syncScriptDiagnosticDocument();
        controller_.operations().pruneMissing(app.scene());
        objects(app);
        assets(app);
        properties(app);
        consolePanel(app);
        if (workspace_.consumeJustBuilt())
        {
            ImGui::SetWindowFocus("Objects");
            ImGui::SetWindowFocus("Assets");
            ImGui::SetWindowFocus("Properties");
        }
        if (requestedPanelFocus_)
            ImGui::SetWindowFocus(std::exchange(requestedPanelFocus_, nullptr));
        toasts_.advance(app.lastFrameTime().deltaSeconds());
        commandPalette(app);
        documentDialogs(app);
        createStudioCopyDialog(app);
        newProjectDialog(app);
        newScriptDialog(app);
        luaDefinitionsOverwriteDialog(app);
        projectsDialog(app);
        saveCameraBookmarkDialog(app);
        aboutDialog(app);
        controller_.updateCameraFlight(app, app.lastFrameTime().deltaSeconds());
        if (controller_.consumeSaveRequested())
            controller_.save(app);
        drawToasts(app);
        updateSmoothedFrameStats(app.lastFrameTime().deltaSeconds());
        handleShortcuts(app);
        drawSelectionOverlay(app);
        drawStatsOverlay(app);
        drawOrientationGizmo(app);
        viewportContextMenu(app);
    }

    void EditorView::handleShortcuts(Editor::EditorApp& app)
    {
        const auto& raw = app.window().input();
        const ImGuiIO& io = ImGui::GetIO();
        ShortcutInput state;
        state.focused = raw.focused();
        state.focusLost = raw.focusLost();
        state.inputQueueEmpty = ImGui::GetCurrentContext()->InputEventsQueue.empty();
        state.wantTextInput = io.WantTextInput;
        state.popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        state.keyAlt = io.KeyAlt;
        state.keySuper = io.KeySuper;
        state.keyCtrl = io.KeyCtrl;
        state.keyShift = io.KeyShift;
        state.mouseRightDown = ImGui::IsMouseDown(ImGuiMouseButton_Right);
        state.mouseMiddleDown = ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        state.wDown = raw.key(Input::KeyCode::W).down || ImGui::IsKeyDown(ImGuiKey_W);
        state.eDown = raw.key(Input::KeyCode::E).down || ImGui::IsKeyDown(ImGuiKey_E);
        state.rDown = raw.key(Input::KeyCode::R).down || ImGui::IsKeyDown(ImGuiKey_R);
        state.xDown = raw.key(Input::KeyCode::X).down || ImGui::IsKeyDown(ImGuiKey_X);
        state.zDown = raw.key(Input::KeyCode::Z).down || ImGui::IsKeyDown(ImGuiKey_Z);
        state.yDown = raw.key(Input::KeyCode::Y).down || ImGui::IsKeyDown(ImGuiKey_Y);
        state.sDown = raw.key(Input::KeyCode::S).down || ImGui::IsKeyDown(ImGuiKey_S);
        state.dDown = raw.key(Input::KeyCode::D).down || ImGui::IsKeyDown(ImGuiKey_D);
        state.deleteDown = raw.key(Input::KeyCode::Delete).down || ImGui::IsKeyDown(ImGuiKey_Delete);
        state.endDown = raw.key(Input::KeyCode::End).down || ImGui::IsKeyDown(ImGuiKey_End);
        state.hDown = raw.key(Input::KeyCode::H).down || ImGui::IsKeyDown(ImGuiKey_H);
        state.f2Down = raw.key(Input::KeyCode::F2).down || ImGui::IsKeyDown(ImGuiKey_F2);
        state.wPressed = ImGui::IsKeyPressed(ImGuiKey_W, false);
        state.ePressed = ImGui::IsKeyPressed(ImGuiKey_E, false);
        state.rPressed = ImGui::IsKeyPressed(ImGuiKey_R, false);
        state.xPressed = ImGui::IsKeyPressed(ImGuiKey_X, false);
        state.zPressed = ImGui::IsKeyPressed(ImGuiKey_Z, false);
        state.yPressed = ImGui::IsKeyPressed(ImGuiKey_Y, false);
        state.sPressed = ImGui::IsKeyPressed(ImGuiKey_S, false);
        state.dPressed = ImGui::IsKeyPressed(ImGuiKey_D, false);
        state.deletePressed = ImGui::IsKeyPressed(ImGuiKey_Delete, false);
        state.endPressed = ImGui::IsKeyPressed(ImGuiKey_End, false);
        state.hPressed = ImGui::IsKeyPressed(ImGuiKey_H, false);
        state.f2Pressed = ImGui::IsKeyPressed(ImGuiKey_F2, false);
        state.escapePressed = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        controller_.handleShortcuts(app, state);
        if (state.focused && !state.focusLost && !state.wantTextInput && !state.popupOpen && !state.keySuper &&
            state.keyShift && !state.keyCtrl && !state.keyAlt && ImGui::IsKeyPressed(ImGuiKey_Space, false))
        {
            toggleFocusViewport();
        }
        if (state.focused && !state.focusLost && !state.wantTextInput && !state.popupOpen && !state.keySuper &&
            !state.keyShift && state.keyCtrl != state.keyAlt)
        {
            for (size_t i = 0; i < CameraBookmarkManager::MAX_SLOTS; ++i)
            {
                const ImGuiKey key = static_cast<ImGuiKey>(ImGuiKey_1 + static_cast<int>(i));
                if (ImGui::IsKeyPressed(key, false))
                {
                    if (state.keyCtrl)
                        controller_.saveCameraBookmarkSlot(app, i);
                    else
                        controller_.flyToCameraBookmarkSlot(app, i);
                    break;
                }
            }
        }
    }

    void EditorView::drawSelectionOverlay(Editor::EditorApp& app) const
    {
        auto* drawList = app.sceneDrawList();
        if (!drawList)
            return;
        const auto overlay = controller_.buildViewportOverlay(app);
        if (overlay.lines.empty() && !overlay.marqueeRect)
            return;
        drawList->PushClipRect({overlay.clipMin.x, overlay.clipMin.y}, {overlay.clipMax.x, overlay.clipMax.y}, true);
        for (const auto& line : overlay.lines)
        {
            const ImU32 color = IM_COL32(line.color.r, line.color.g, line.color.b, line.color.a);
            drawList->AddLine({line.segment.start.x, line.segment.start.y}, {line.segment.end.x, line.segment.end.y},
                              color, line.thickness);
        }
        if (const auto& rect = overlay.marqueeRect)
        {
            const ImVec2 min(rect->min.x, rect->min.y);
            const ImVec2 max(rect->max.x, rect->max.y);
            const auto fill = rect->fillColor;
            const auto border = rect->borderColor;
            drawList->AddRectFilled(min, max, IM_COL32(fill.r, fill.g, fill.b, fill.a));
            drawList->AddRect(min, max, IM_COL32(border.r, border.g, border.b, border.a), 0.0f, 0,
                              rect->borderThickness);
        }
        drawList->PopClipRect();
    }

    void EditorView::drawOrientationGizmo(Editor::EditorApp& app) const
    {
        if (!viewportOpen_ || !app.sceneDrawList())
            return;
        const auto& region = app.viewportRegion();
        const float rawScale = app.window().getContentScale();
        const float dpiScale = (std::isfinite(rawScale) && rawScale > 0.0f) ? rawScale : 1.0f;
        const auto layout = controller_.orientationGizmoLayout(app.scene(), region, dpiScale);
        if (!layout)
            return;
        const float scale = layout->radius / 36.0f;

        const float pad = 4.0f * scale;
        const ImVec2 winPos(layout->center.x - layout->radius - pad, layout->center.y - layout->radius - pad);
        const ImVec2 winSize((layout->radius + pad) * 2.0f, (layout->radius + pad) * 2.0f);
        ImGui::SetNextWindowPos(winPos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(winSize, ImGuiCond_Always);
        constexpr ImGuiWindowFlags kGizmoFlags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoScrollbar;
        if (!ImGui::Begin("##orientation-gizmo-overlay", nullptr, kGizmoFlags))
        {
            ImGui::End();
            return;
        }
        auto* drawList = ImGui::GetWindowDrawList();
        const ImVec2 clipMin(static_cast<float>(region.origin.x), static_cast<float>(region.origin.y));
        const ImVec2 clipMax(static_cast<float>(region.origin.x + region.size.x),
                             static_cast<float>(region.origin.y + region.size.y));
        const auto hovered = controller_.hoveredOrientationAxis();

        const auto axisColor = [](OrientationAxis axis) -> ImU32 {
            switch (axis)
            {
                case OrientationAxis::PosX:
                case OrientationAxis::NegX: return IM_COL32(230, 70, 70, 255);
                case OrientationAxis::PosY:
                case OrientationAxis::NegY: return IM_COL32(70, 210, 90, 255);
                case OrientationAxis::PosZ:
                case OrientationAxis::NegZ: return IM_COL32(70, 140, 245, 255);
            }
            return IM_COL32(220, 220, 220, 255);
        };

        drawList->PushClipRect(clipMin, clipMax, true);
        const ImVec2 center(layout->center.x, layout->center.y);
        drawList->AddCircleFilled(center, layout->radius, IM_COL32(18, 20, 26, hovered ? 120 : 72), 32);
        if (hovered)
            drawList->AddCircle(center, layout->radius, IM_COL32(180, 195, 215, 70), 32, 1.0f * scale);

        for (const auto& node : layout->nodes)
        {
            const ImVec2 pos(node.screenPos.x, node.screenPos.y);
            const ImU32 color = axisColor(node.axis);
            const bool isHovered = hovered && *hovered == node.axis;
            if (node.positive)
            {
                drawList->AddLine(center, pos, color, (isHovered ? 2.6f : 1.8f) * scale);
                drawList->AddCircleFilled(pos, node.radius, isHovered ? IM_COL32(255, 240, 100, 255) : color, 16);
                const auto label = orientationAxisLabel(node.axis);
                const ImVec2 textSize = ImGui::CalcTextSize(label.data(), label.data() + label.size());
                drawList->AddText({pos.x - textSize.x * 0.5f, pos.y - textSize.y * 0.5f},
                                  isHovered ? IM_COL32(15, 18, 22, 255) : IM_COL32(248, 250, 252, 255),
                                  label.data(), label.data() + label.size());
            }
            else
            {
                const ImU32 fill = isHovered ? IM_COL32(255, 240, 100, 220) : IM_COL32(28, 32, 40, 185);
                drawList->AddCircleFilled(pos, node.radius, fill, 14);
                drawList->AddCircle(pos, node.radius, color, 14, (isHovered ? 1.8f : 1.2f) * scale);
                if (isHovered)
                {
                    const auto label = orientationAxisLabel(node.axis);
                    const ImVec2 textSize = ImGui::CalcTextSize(label.data(), label.data() + label.size());
                    drawList->AddText({pos.x - textSize.x * 0.5f, pos.y - textSize.y * 0.5f},
                                      IM_COL32(15, 18, 22, 255), label.data(), label.data() + label.size());
                }
            }
        }
        drawList->PopClipRect();
        ImGui::End();
    }

    void EditorView::viewportContextMenu(Editor::EditorApp& app)
    {
        constexpr auto kPopupName = "Viewport context menu";
        if (const auto request = controller_.consumeViewportContextRequest())
        {
            activeViewportContext_ = request;
            ImGui::SetNextWindowPos({request->screenPos.x, request->screenPos.y}, ImGuiCond_Appearing);
            ImGui::OpenPopup(kPopupName);
        }
        if (!ImGui::IsPopupOpen(kPopupName))
        {
            activeViewportContext_.reset();
            return;
        }
        if (!ImGui::BeginPopup(kPopupName))
            return;

        const Scene::EntityId hitId = activeViewportContext_ ? activeViewportContext_->hitEntity : Scene::EntityId{};
        const auto hitEntity = hitId.valid() ? app.scene().lookup(hitId) : std::nullopt;
        if (hitEntity)
        {
            if (ImGui::MenuItem("Focus", "F", false, hitEntity->visible))
                controller_.focusSelected(app, controller_.lastExtent());
            if (ImGui::MenuItem("Snap to Ground", "End"))
                controller_.snapSelectedToGround(app);
            if (ImGui::MenuItem("Duplicate", "Ctrl+D"))
            {
                ImGui::EndPopup();
                controller_.duplicateSelected(app);
                return;
            }
            const bool canLocate = hitEntity->model &&
                                   controller_.canLocateAsset(app.assetSource(), hitEntity->model->source().path());
            if (ImGui::MenuItem("Locate in Assets", nullptr, false, canLocate))
            {
                if (controller_.locateAsset(app.assetSource(), hitEntity->model->source().path()))
                {
                    revealLocatedAsset();
                }
            }
            if (ImGui::MenuItem("Hide", "H", false, hitEntity->visible))
                controller_.setSelectedVisible(app, false);
            ImGui::Separator();
            if (ImGui::MenuItem("Delete", "Del"))
                controller_.deleteSelected(app);
        }
        else
        {
            if (ImGui::BeginMenu("Create Primitive"))
            {
                for (const auto& spec : builtinPrimitives())
                {
                    if (ImGui::MenuItem(spec.displayName.data()))
                        controller_.createPrimitive(app, spec.kind);
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Show All Hidden", "Alt+H"))
                controller_.showAll(app);
            if (ImGui::MenuItem("Reset View"))
                controller_.resetCamera(app);
            if (ImGui::MenuItem("Save Camera Bookmark"))
            {
                const auto emptySlot = controller_.cameraBookmarks().findFirstEmptySlot();
                cameraBookmarkTargetSlot_ = emptySlot.value_or(0u);
                const std::string suggested = "Camera " + std::to_string(cameraBookmarkTargetSlot_ + 1);
                cameraBookmarkName_.fill('\0');
                std::copy_n(suggested.begin(), std::min(suggested.size(), cameraBookmarkName_.size() - 1),
                            cameraBookmarkName_.begin());
                saveCameraBookmarkRequested_ = true;
            }
        }
        ImGui::EndPopup();
    }

    void EditorView::menu(Editor::EditorApp& app)
    {
        if (!ImGui::BeginMainMenuBar())
            return;
        if (ImGui::BeginMenu("File"))
        {
            if (ImGui::MenuItem("Projects..."))
                projectsModalRequested_ = true;
            if (ImGui::MenuItem("New Project..."))
                controller_.requestNewProject(app);
            if (ImGui::MenuItem("Open Project...", nullptr, false, static_cast<bool>(pickDirectory_)))
                openProjectWithPicker(app);
            if (ImGui::MenuItem("Open Project in VS Code", nullptr, false, controller_.projectRoot().has_value()))
                controller_.openProjectInVsCode();
            if (ImGui::BeginMenu("Open Recent", !controller_.recentScenes().empty()))
            {
                const auto recents = controller_.recentScenes();
                for (const auto& recentPath : recents)
                {
                    std::string label = recentPath;
                    try
                    {
                        const auto fsPath = Utils::Utf8::toFsPath(recentPath);
                        const auto projRoot = App::deriveProjectRootFromSceneFile(fsPath);
                        const auto rel = fsPath.lexically_relative(projRoot);
                        std::string relStr = Utils::Utf8::toUtf8String(rel);
                        std::replace(relStr.begin(), relStr.end(), '\\', '/');
                        label = fmt::format("{} - {}###recent-{}", Utils::Utf8::toUtf8String(projRoot.filename()),
                                            relStr, recentPath);
                    }
                    catch (const Error::Exception&)
                    {
                    }
                    if (ImGui::MenuItem(label.c_str()))
                        controller_.requestOpenRecent(app, recentPath);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", recentPath.c_str());
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Clear Recent"))
                    controller_.clearRecentScenes(&app.fileIO());
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("New Scene"))
                controller_.requestNew(app);
            if (ImGui::MenuItem("Open Scene..."))
                controller_.requestOpen(app);
            if (ImGui::MenuItem("Save", "Ctrl+S"))
                controller_.requestSave();
            if (ImGui::MenuItem("Save As..."))
                controller_.beginSaveAs();
            if (ImGui::MenuItem("Create Studio Copy from Template..."))
                controller_.beginCreateStudioCopy();
            if (ImGui::MenuItem("Export Screenshot..."))
                requestExportScreenshot(app);
            ImGui::Separator();
            if (ImGui::BeginMenu("About saved files"))
            {
                ImGui::TextUnformatted("Saving a deployed copy does not update source assets.");
                ImGui::TextUnformatted("Build cleanup deletes it; asset redeployment may overwrite it.");
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Exit"))
                controller_.requestExit(app);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit"))
        {
            if (ImGui::MenuItem("Command Palette...", "Ctrl+K"))
                paletteRequested_ = true;
            ImGui::Separator();
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, controller_.canUndo()))
                controller_.undo(app);
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, controller_.canRedo()))
                controller_.redo(app);
            ImGui::Separator();
            const bool hasSelection = !controller_.selectedEntities().empty();
            if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, hasSelection))
                controller_.duplicateSelected(app);
            if (ImGui::MenuItem("Delete", "Del", false, hasSelection))
                controller_.deleteSelected(app);
            ImGui::Separator();
            const size_t topLevelCount = filterTopLevelSelectedEntities(app.scene(), controller_.selectedEntities()).size();
            if (ImGui::MenuItem("Snap to Ground", "End", false, topLevelCount >= 1u))
                controller_.snapSelectedToGround(app);
            if (ImGui::BeginMenu("Align", topLevelCount >= 2u))
            {
                const auto alignItem = [&](const char* label, AlignAxis axis, AlignMode mode) {
                    if (ImGui::MenuItem(label))
                        controller_.alignSelected(app, axis, mode);
                };
                alignItem("X Min", AlignAxis::X, AlignMode::Min);
                alignItem("X Center", AlignAxis::X, AlignMode::Center);
                alignItem("X Max", AlignAxis::X, AlignMode::Max);
                ImGui::Separator();
                alignItem("Y Min", AlignAxis::Y, AlignMode::Min);
                alignItem("Y Center", AlignAxis::Y, AlignMode::Center);
                alignItem("Y Max", AlignAxis::Y, AlignMode::Max);
                ImGui::Separator();
                alignItem("Z Min", AlignAxis::Z, AlignMode::Min);
                alignItem("Z Center", AlignAxis::Z, AlignMode::Center);
                alignItem("Z Max", AlignAxis::Z, AlignMode::Max);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Distribute", topLevelCount >= 3u))
            {
                if (ImGui::MenuItem("Along X"))
                    controller_.distributeSelected(app, AlignAxis::X);
                if (ImGui::MenuItem("Along Y"))
                    controller_.distributeSelected(app, AlignAxis::Y);
                if (ImGui::MenuItem("Along Z"))
                    controller_.distributeSelected(app, AlignAxis::Z);
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Create"))
        {
            for (const auto& spec : builtinPrimitives())
            {
                if (ImGui::MenuItem(spec.displayName.data()))
                    controller_.createPrimitive(app, spec.kind);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View"))
        {
            ImGui::MenuItem("Scene viewport", nullptr, &viewportOpen_);
            if (ImGui::MenuItem("Objects", nullptr, &objectsOpen_) && objectsOpen_)
                focusViewport_.clearOnManualPanelChange();
            if (ImGui::MenuItem("Properties", nullptr, &propertiesOpen_) && propertiesOpen_)
                focusViewport_.clearOnManualPanelChange();
            if (ImGui::MenuItem("Assets", nullptr, &assetsOpen_) && assetsOpen_)
                focusViewport_.clearOnManualPanelChange();
            if (ImGui::MenuItem("Console", nullptr, &consoleOpen_) && consoleOpen_)
                focusViewport_.clearOnManualPanelChange();
            ImGui::Separator();
            bool focused = focusViewport_.active;
            if (ImGui::MenuItem("Focus viewport", "Shift+Space", &focused))
                toggleFocusViewport();
            ImGui::MenuItem("Wireframe", nullptr, &app.wireframeEnabled(), app.renderer().wireframeSupported());
            ImGui::MenuItem("Shadow bounds", nullptr, &debugOptions_.showShadowBounds);
            if (ImGui::MenuItem("Restore default layout"))
                restoreLayout();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Tools"))
        {
            if (ImGui::MenuItem("Generate Lua API Definitions", nullptr, false, controller_.projectRoot().has_value()))
                requestGenerateLuaDefinitions(app);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help"))
        {
            if (ImGui::MenuItem("About Incubator"))
                aboutRequested_ = true;
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }

    Editor::Callbacks makeCallbacks(std::string startupScene)
    {
        EditorLaunchConfig launch;
        launch.startupScene = std::move(startupScene);
        return makeCallbacks(std::move(launch));
    }

    Editor::Callbacks makeCallbacks(EditorLaunchConfig launch)
    {
        auto editor = std::make_shared<EditorView>();
        return {[editor, launch = std::move(launch)](auto& app) {
                    editor->initialize(app, launch);
                },
                {},
                [editor](auto& app) { editor->ui(app); },
                [editor](auto& app) { editor->cancelInteraction(app); },
                [editor](auto& app, auto extent, const auto& input) { editor->input(app, extent, input); },
                [editor](auto& app) { editor->layout(app); },
                [editor](auto& app) { editor->requestClose(app); },
                [editor](auto& app) { return editor->beginFrame(app); }};
    }
}  // namespace Incubator::Editor
