#include "editor_scene.h"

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
#include "app/common/viewport.h"
#include "editor_resources.h"
#include "editor_theme.h"
#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/model/prepared_model.h"
#include "runtime/scene/scene_frame.h"
#include "viewport_screenshot.h"

namespace Incubator::Editor
{
    EditorScene::EditorScene(ExternalModelPicker picker, ScreenshotPathPicker screenshotPicker)
        : pickExternalModel_(std::move(picker)), pickScreenshotPath_(std::move(screenshotPicker))
    {}

    void EditorScene::initialize(Editor::EditorApp& app, std::string_view path)
    {
        logBuffer_.attach();
        applyEditorWindowIcon(app.fileIO(), app.window());
        app.renderer().setUiStyleCallback(EditorTheme::applyEditorTheme);
        controller_.initialize(app, path);
        app.setDebugLineBuilder([this, &app](const Scene::SceneFrame& frame, std::vector<Render::DebugLine>& out) {
            out = buildViewportDebugLinesForSelection(app.scene(), controller_.selectedEntities(), debugOptions_,
                                                      frame.shadow);
        });
        app.setSelectedEntitiesProvider([this]() -> std::span<const Scene::EntityId> {
            return debugOptions_.showSelectionOutline ? controller_.selectedEntities() : std::span<const Scene::EntityId>{};
        });
    }

    bool EditorScene::exportScreenshot(Editor::EditorApp& app, const std::filesystem::path& path)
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
                fmt::format("Exported viewport PNG to '{}'", Utils::Utf8::toUtf8String(path.filename())));
            return true;
        }
        catch (const Error::Exception& e)
        {
            controller_.operations().setStatus(fmt::format("Screenshot export failed: {}", e.message()), true);
            return false;
        }
    }

    bool EditorScene::requestExportScreenshot(Editor::EditorApp& app)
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

    void EditorScene::layout(Editor::EditorApp& app)
    {
        menu(app);
        toolbar(app);
        statusBar(app);
        workspace_.begin();
        app.sceneViewport("Scene", &viewportOpen_, [&] { viewportToolbar(app); });
        controller_.syncViewportExtent(app.sceneExtent());
    }

    void EditorScene::restoreLayout()
    {
        viewportOpen_ = objectsOpen_ = propertiesOpen_ = assetsOpen_ = consoleOpen_ = true;
        workspace_.reset();
    }

    void EditorScene::input(Editor::EditorApp& app, Render::FrameExtent extent, const App::UiInput& input)
    {
        const auto& io = ImGui::GetIO();
        auto viewportInput = input;
        viewportInput.keyShift = io.KeyShift;
        viewportInput.keyCtrl = io.KeyCtrl;
        controller_.input(app, extent, viewportInput, io.MouseDragThreshold);
    }

    void EditorScene::ui(Editor::EditorApp& app)
    {
        controller_.operations().pruneMissing(app.scene());
        objects(app);
        assets(app);
        properties(app);
        consolePanel();
        if (workspace_.consumeJustBuilt())
        {
            ImGui::SetWindowFocus("Objects");
            ImGui::SetWindowFocus("Assets");
            ImGui::SetWindowFocus("Properties");
        }
        if (controller_.pendingAction() != PendingAction::None && !controller_.pendingSaveAs())
        {
            bool open = true;
            ImGui::SetNextWindowSize({ImGui::GetFontSize() * 26, 0}, ImGuiCond_Appearing);
            if (ImGui::Begin("Unsaved changes", &open,
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking))
            {
                const auto file = controller_.scenePath();
                ImGui::TextUnformatted("Save changes before continuing?");
                ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::accentColor());
                ImGui::TextWrapped("%s", file.empty() ? "(unsaved)" : std::string(file).c_str());
                ImGui::PopStyleColor();
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                if (ImGui::Button("Save"))
                    controller_.resolveUnsavedSave(app);
                ImGui::SameLine();
                if (ImGui::Button("Discard"))
                    controller_.discardPendingAction(app);
                ImGui::SameLine();
                if (ImGui::Button("Cancel"))
                    open = false;
            }
            ImGui::End();
            if (!open)
                controller_.cancelPendingAction();
        }
        bool confirm = false;
        const FileAction currentFileAction = controller_.fileAction();
        if (currentFileAction != FileAction::None && currentFileAction != lastFileAction_)
            controller_.refreshSceneFiles(app.fileIO());
        lastFileAction_ = currentFileAction;
        if (currentFileAction != FileAction::None)
        {
            bool open = true;
            ImGui::SetNextWindowSize({ImGui::GetFontSize() * 30, 0}, ImGuiCond_Appearing);
            ImGui::Begin(currentFileAction == FileAction::Open ? "Open scene" : "Save scene as", &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking);
            const auto file = controller_.scenePath();
            ImGui::TextWrapped("Current file: %s", file.empty() ? "(unsaved)" : std::string(file).c_str());
            ImGui::Spacing();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Scene files");
            ImGui::SameLine();
            if (ImGui::SmallButton("Refresh##scene-files"))
                controller_.refreshSceneFiles(app.fileIO());
            if (ImGui::BeginListBox("##scene-files", {-1, ImGui::GetFontSize() * 7.0f}))
            {
                const auto& files = controller_.sceneFiles();
                if (files.empty())
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::mutedTextColor());
                    ImGui::TextUnformatted("No .json scenes found.");
                    ImGui::PopStyleColor();
                }
                else
                {
                    for (const auto& entry : files)
                    {
                        const bool isSelected = std::string_view(controller_.pathBufferData().data()) == entry;
                        if (ImGui::Selectable(entry.c_str(), isSelected, ImGuiSelectableFlags_AllowDoubleClick))
                        {
                            controller_.operationPath(entry);
                            if (currentFileAction == FileAction::Open &&
                                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                                confirm = true;
                        }
                    }
                }
                ImGui::EndListBox();
            }
            ImGui::TextUnformatted("Target path");
            ImGui::SetNextItemWidth(-1);
            auto& pathBuf = controller_.pathBufferData();
            ImGui::InputText("##path", pathBuf.data(), pathBuf.size());
            if (ImGui::Button(currentFileAction == FileAction::Open ? "Open" : "Save"))
                confirm = true;
            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
                open = false;
            ImGui::TextWrapped(
                "Saving a deployed copy does not update source assets. Build cleanup deletes it; "
                "asset redeployment may overwrite it.");
            if (controller_.messageError())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::errorColor());
                ImGui::TextWrapped("%s", controller_.message().c_str());
                ImGui::PopStyleColor();
            }
            ImGui::End();
            if (!open)
            {
                controller_.cancelFileAction();
                controller_.cancelPendingAction();
                lastFileAction_ = FileAction::None;
                confirm = false;
            }
        }
        if (controller_.consumeSaveRequested())
            controller_.save(app);
        if (confirm)
            controller_.confirmFileAction(app);
        updateSmoothedFrameStats(app.lastFrameTime().deltaSeconds());
        handleShortcuts(app);
        drawSelectionOverlay(app);
        drawStatsOverlay(app);
    }

    void EditorScene::handleShortcuts(Editor::EditorApp& app)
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
        state.wPressed = ImGui::IsKeyPressed(ImGuiKey_W, false);
        state.ePressed = ImGui::IsKeyPressed(ImGuiKey_E, false);
        state.rPressed = ImGui::IsKeyPressed(ImGuiKey_R, false);
        state.xPressed = ImGui::IsKeyPressed(ImGuiKey_X, false);
        state.zPressed = ImGui::IsKeyPressed(ImGuiKey_Z, false);
        state.yPressed = ImGui::IsKeyPressed(ImGuiKey_Y, false);
        state.sPressed = ImGui::IsKeyPressed(ImGuiKey_S, false);
        state.dPressed = ImGui::IsKeyPressed(ImGuiKey_D, false);
        state.deletePressed = ImGui::IsKeyPressed(ImGuiKey_Delete, false);
        controller_.handleShortcuts(app, state);
    }

    void EditorScene::drawSelectionOverlay(Editor::EditorApp& app) const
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

    namespace
    {
        double bytesToMb(uint64_t bytes) noexcept
        {
            return static_cast<double>(bytes) / (1024.0 * 1024.0);
        }

        std::string formatMemorySize(uint64_t bytes)
        {
            if (bytes < 1024u * 1024u)
                return fmt::format("{:.1f} KB", static_cast<double>(bytes) / 1024.0);
            return fmt::format("{:.2f} MB", bytesToMb(bytes));
        }
    }  // namespace

    void EditorScene::updateSmoothedFrameStats(double deltaSeconds) noexcept
    {
        if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0 || deltaSeconds > 1.0)
            return;
        if (displayedCpuMs_ <= 0.0)
        {
            displayedCpuMs_ = deltaSeconds * 1000.0;
            displayedFps_ = 1.0 / deltaSeconds;
        }
        statsAccumSeconds_ += deltaSeconds;
        ++statsAccumFrames_;
        if (statsAccumSeconds_ >= 0.25 && statsAccumFrames_ > 0)
        {
            displayedCpuMs_ = (statsAccumSeconds_ / static_cast<double>(statsAccumFrames_)) * 1000.0;
            displayedFps_ = static_cast<double>(statsAccumFrames_) / statsAccumSeconds_;
            statsAccumSeconds_ = 0.0;
            statsAccumFrames_ = 0;
        }
    }

    void EditorScene::drawStatsOverlay(Editor::EditorApp& app) const
    {
        if (!showStatsOverlay_ || !viewportOpen_)
            return;
        const auto& region = app.viewportRegion();
        if (!app.sceneDrawList() || !std::isfinite(region.origin.x) || !std::isfinite(region.origin.y) ||
            !std::isfinite(region.size.x) || !std::isfinite(region.size.y) || region.size.x <= 1.0 ||
            region.size.y <= 1.0)
            return;

        const float rawScale = app.window().getContentScale();
        const float scale = (std::isfinite(rawScale) && rawScale > 0.0f) ? rawScale : 1.0f;
        const float padding = 8.0f * scale;
        const float maxWidth = std::max(1.0f, static_cast<float>(region.size.x) - 2.0f * padding);
        const float maxHeight = std::max(1.0f, static_cast<float>(region.size.y) - 2.0f * padding);
        const ImVec2 anchor(static_cast<float>(region.origin.x + region.size.x) - padding,
                            static_cast<float>(region.origin.y) + padding);

        ImGui::SetNextWindowPos(anchor, ImGuiCond_Always, ImVec2(1.0f, 0.0f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(maxWidth, maxHeight));
        ImGui::SetNextWindowBgAlpha(0.72f);
        constexpr ImGuiWindowFlags kOverlayFlags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoScrollbar;
        if (!ImGui::Begin("##viewport-stats-overlay", nullptr, kOverlayFlags))
        {
            ImGui::End();
            return;
        }

        const auto stats = app.viewportStats();
        const auto memStats = app.gpuMemoryStats();
        const double dt = app.lastFrameTime().deltaSeconds();
        const double cpuMs = displayedCpuMs_ > 0.0 ? displayedCpuMs_ : dt * 1000.0;
        const double fps = displayedFps_ > 0.0 ? displayedFps_ : (dt > 0.0 ? 1.0 / dt : 0.0);
        ImGui::Text("CPU: %.2f ms (%.0f FPS)", cpuMs, fps);
        if (!stats.gpuTimestampAvailable)
            ImGui::TextUnformatted("GPU: Unavailable");
        else if (!stats.gpuTimeMs)
            ImGui::TextUnformatted("GPU: --");
        else
            ImGui::Text("GPU: %.2f ms", *stats.gpuTimeMs);

        if (stats.hasCompletedSample)
            ImGui::Text("Draws: %u (%u) scene / %u (%u) shadow", stats.sceneDrawCount, stats.sceneDrawCallCount,
                        stats.shadowDrawCount, stats.shadowDrawCallCount);
        else
            ImGui::TextUnformatted("Draws: --");

        ImGui::Text("VRAM: %.1f MB", bytesToMb(memStats.totalAllocatedBytes));

        // 按实际行高动态判断视口高度是否足以展开 Pass 细分与显存分类；小视口仅保留核心 4 行。
        const float detailMinHeight =
            ImGui::GetTextLineHeightWithSpacing() * 19.0f + ImGui::GetStyle().WindowPadding.y * 2.0f;
        if (maxHeight >= detailMinHeight && maxWidth >= 200.0f * scale)
        {
            ImGui::Separator();
            if (!stats.gpuTimestampAvailable)
            {
                ImGui::TextColored(EditorTheme::mutedTextColor(), "Pass timings: Unavailable");
            }
            else
            {
                const auto drawPass = [&](const char* label, const std::optional<double>& ms) {
                    if (!stats.hasCompletedSample)
                        ImGui::TextColored(EditorTheme::mutedTextColor(), "%s: --", label);
                    else if (ms.has_value())
                        ImGui::Text("%s: %.2f ms", label, *ms);
                    else
                        ImGui::TextColored(EditorTheme::mutedTextColor(), "%s: Off", label);
                };
                drawPass("Dir shadow", stats.passTimings.directionalShadowMs);
                drawPass("Spot shadow", stats.passTimings.spotShadowMs);
                drawPass("Scene main", stats.passTimings.sceneMainMs);
                drawPass("Outline", stats.passTimings.outlineMs);
                drawPass("SSAO", stats.passTimings.ssaoMs);
                drawPass("Bloom", stats.passTimings.bloomMs);
                drawPass("Display", stats.passTimings.displayMs);
                drawPass("FXAA", stats.passTimings.fxaaMs);
            }

            ImGui::Separator();
            ImGui::Text("Meshes (%u): %s", memStats.meshCount, formatMemorySize(memStats.meshBytes).c_str());
            ImGui::Text("Textures (%u): %s", memStats.textureCount, formatMemorySize(memStats.textureBytes).c_str());
            ImGui::Text("Targets: %s", formatMemorySize(memStats.renderTargetBytes).c_str());
            ImGui::Text("Uniform/Misc: %s", formatMemorySize(memStats.uniformAndMiscBytes).c_str());
            if (memStats.deviceUsageBytes.has_value() && memStats.deviceBudgetBytes.has_value())
            {
                ImGui::Text("Device heap: %.1f / %.1f MB", bytesToMb(*memStats.deviceUsageBytes),
                            bytesToMb(*memStats.deviceBudgetBytes));
            }
        }
        ImGui::End();
    }

    void EditorScene::menu(Editor::EditorApp& app)
    {
        if (!ImGui::BeginMainMenuBar())
            return;
        if (ImGui::BeginMenu("File"))
        {
            if (ImGui::MenuItem("Open..."))
                controller_.requestOpen(app);
            if (ImGui::BeginMenu("Recent Scenes", !controller_.recentScenes().empty()))
            {
                const auto recents = controller_.recentScenes();
                for (const auto& recentPath : recents)
                {
                    if (ImGui::MenuItem(recentPath.c_str()))
                        controller_.requestOpenRecent(app, recentPath);
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Save", "Ctrl+S"))
                controller_.requestSave();
            if (ImGui::MenuItem("Save As..."))
                controller_.beginSaveAs();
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
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View"))
        {
            ImGui::MenuItem("Scene viewport", nullptr, &viewportOpen_);
            ImGui::MenuItem("Objects", nullptr, &objectsOpen_);
            ImGui::MenuItem("Properties", nullptr, &propertiesOpen_);
            ImGui::MenuItem("Assets", nullptr, &assetsOpen_);
            ImGui::MenuItem("Console", nullptr, &consoleOpen_);
            ImGui::Separator();
            ImGui::MenuItem("Wireframe", nullptr, &app.wireframeEnabled(), app.renderer().wireframeSupported());
            ImGui::MenuItem("Shadow bounds", nullptr, &debugOptions_.showShadowBounds);
            if (ImGui::MenuItem("Restore default layout"))
                restoreLayout();
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }

    void EditorScene::toolbar(Editor::EditorApp& app)
    {
        const auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;
        const auto& style = ImGui::GetStyle();
        const float barHeight = ImGui::GetFrameHeight() + style.FramePadding.y * 2.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.FramePadding);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, EditorTheme::rgba(0x19, 0x1C, 0x20));
        if (ImGui::BeginViewportSideBar("##toolbar", ImGui::GetMainViewport(), ImGuiDir_Up, barHeight, flags))
        {
            const auto verticalSeparator = []() {
                ImGui::SameLine();
                ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
                ImGui::SameLine();
            };

            // 文件操作组（动态保存标签使用固定 ID 防止脏状态切换时吞掉点击）
            if (ImGui::Button("Open..."))
                controller_.requestOpen(app);
            ImGui::SameLine();
            if (ImGui::Button(controller_.isDirty() ? "Save *###toolbar-save" : "Save###toolbar-save"))
                controller_.requestSave();
            ImGui::SameLine();
            if (ImGui::Button("Save As..."))
                controller_.beginSaveAs();

            verticalSeparator();

            // 历史操作组
            ImGui::BeginDisabled(!controller_.canUndo());
            if (ImGui::Button("Undo"))
                controller_.undo(app);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Undo (Ctrl+Z)");
            ImGui::SameLine();
            ImGui::BeginDisabled(!controller_.canRedo());
            if (ImGui::Button("Redo"))
                controller_.redo(app);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Redo (Ctrl+Y)");
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }

    void EditorScene::viewportToolbar(Editor::EditorApp& app)
    {
        struct ModeButton
        {
            const char* label;
            const char* fullButton;
            const char* compactButton;
            GizmoMode mode;
        };
        constexpr std::array modes{
            ModeButton{"Translate (W)", "Translate (W)###viewport-translate", "Move###viewport-translate",
                       GizmoMode::Translate},
            ModeButton{"Rotate (E)", "Rotate (E)###viewport-rotate", "Rotate###viewport-rotate", GizmoMode::Rotate},
            ModeButton{"Scale (R)", "Scale (R)###viewport-scale", "Scale###viewport-scale", GizmoMode::Scale},
        };
        const bool isLocal = controller_.gizmoSpace() == GizmoSpace::Local;
        const char* spaceLabel = isLocal ? "Local (X)###gizmo-space" : "World (X)###gizmo-space";
        const bool snapEnabled = controller_.snapSettings().enabled;
        const char* snapLabel = snapEnabled ? "Snap on###toolbar-snap" : "Snap off###toolbar-snap";
        constexpr auto stepsLabel = "Steps...###toolbar-snap-steps";
        constexpr auto displayLabel = "Display###viewport-display";
        constexpr auto focusLabel = "Focus (F)";
        constexpr auto resetLabel = "Reset view";
        const auto& style = ImGui::GetStyle();
        const auto buttonWidth = [&](const char* label) {
            return ImGui::CalcTextSize(label, nullptr, true).x + 2.0f * style.FramePadding.x;
        };
        const float available = ImGui::GetContentRegionAvail().x;
        const float gap = style.ItemSpacing.x;
        float fullModeWidth = 0.0f;
        float compactModeWidth = 0.0f;
        for (const auto& mode : modes)
        {
            fullModeWidth += buttonWidth(mode.fullButton) + gap;
            compactModeWidth += buttonWidth(mode.compactButton) + gap;
        }
        const bool compactModes = available < fullModeWidth + buttonWidth(displayLabel);
        const float modeWidth = compactModes ? compactModeWidth : fullModeWidth;
        const auto spaceWidth = buttonWidth(spaceLabel) + gap;
        const auto snapWidth = buttonWidth(snapLabel) + gap;
        const auto stepsWidth = buttonWidth(stepsLabel) + gap;
        const auto cameraWidth = buttonWidth(focusLabel) + buttonWidth(resetLabel) + 2.0f * gap;
        const auto baseWidth = modeWidth + buttonWidth(displayLabel);
        const bool showModes = available >= baseWidth;
        const bool showSpace = available >= baseWidth + spaceWidth;
        const bool showSnap = available >= baseWidth + spaceWidth + snapWidth;
        const bool showSteps = available >= baseWidth + spaceWidth + snapWidth + stepsWidth;
        const bool showCamera = available >= baseWidth + spaceWidth + snapWidth + stepsWidth + cameraWidth;

        const bool canFocus = controller_.selectionFocusBounds(app.scene()).has_value();
        const auto focus = [&] { controller_.focusSelected(app, controller_.lastExtent()); };
        const auto toggleSnap = [&] {
            auto settings = controller_.snapSettings();
            settings.enabled = !settings.enabled;
            controller_.setSnapSettings(settings);
        };

        if (showModes)
        {
            for (const auto& button : modes)
            {
                const bool active = controller_.gizmoMode() == button.mode;
                if (active)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::accentColor());
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, EditorTheme::accentColor());
                }
                if (ImGui::Button(compactModes ? button.compactButton : button.fullButton))
                    controller_.setGizmoMode(button.mode);
                if (compactModes && ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", button.label);
                if (active)
                    ImGui::PopStyleColor(2);
                ImGui::SameLine();
            }
        }
        if (showSpace)
        {
            if (ImGui::Button(spaceLabel))
                controller_.toggleGizmoSpace();
            ImGui::SameLine();
        }
        if (showSnap)
        {
            if (ImGui::Button(snapLabel))
                toggleSnap();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Hold Ctrl during a Gizmo drag to invert Snap.");
            ImGui::SameLine();
        }
        if (showSteps)
        {
            if (ImGui::Button(stepsLabel))
                ImGui::OpenPopup("Snap steps");
            ImGui::SameLine();
        }
        if (showCamera)
        {
            ImGui::BeginDisabled(!canFocus);
            if (ImGui::Button(focusLabel))
                focus();
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(resetLabel))
                controller_.resetCamera(app);
            ImGui::SameLine();
        }

        const bool compact = available < buttonWidth(displayLabel);
        const auto displayWidth = compact ? std::clamp(available, 1.0f, buttonWidth("...")) : 0.0f;
        if (ImGui::Button(compact ? "...###viewport-display" : displayLabel, {displayWidth, 0.0f}))
            ImGui::OpenPopup("Viewport display");
        if (compact && ImGui::IsItemHovered())
            ImGui::SetTooltip("Display");

        if (showSteps && ImGui::BeginPopup("Snap steps"))
        {
            snapStepControls();
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("Viewport display"))
        {
            if (!showModes)
            {
                for (const auto& button : modes)
                    if (ImGui::MenuItem(button.label, nullptr, controller_.gizmoMode() == button.mode))
                        controller_.setGizmoMode(button.mode);
            }
            if (!showSpace && ImGui::MenuItem(spaceLabel))
                controller_.toggleGizmoSpace();
            if (!showSnap && ImGui::MenuItem(snapLabel, nullptr, snapEnabled))
                toggleSnap();
            if (!showSteps && ImGui::BeginMenu(stepsLabel))
            {
                snapStepControls();
                ImGui::EndMenu();
            }
            if (!showCamera)
            {
                if (ImGui::MenuItem(focusLabel, nullptr, false, canFocus))
                    focus();
                if (ImGui::MenuItem(resetLabel))
                    controller_.resetCamera(app);
                ImGui::Separator();
            }

            ImGui::MenuItem("Grid", nullptr, &debugOptions_.showGrid);
            ImGui::MenuItem("Selection bounds", nullptr, &debugOptions_.showSelectionBounds);
            ImGui::MenuItem("Light gizmos", nullptr, &debugOptions_.showLightGizmos);
            ImGui::MenuItem("Shadow bounds", nullptr, &debugOptions_.showShadowBounds);
            ImGui::MenuItem("Wireframe", nullptr, &app.wireframeEnabled(), app.renderer().wireframeSupported());
            ImGui::MenuItem("Stats overlay", nullptr, &showStatsOverlay_);
            ImGui::Separator();
            const auto stats = app.viewportStats();
            const auto memStats = app.gpuMemoryStats();
            ImGui::Text("CPU frame: %.2f ms", app.lastFrameTime().deltaSeconds() * 1000.0);
            if (!stats.gpuTimestampAvailable)
                ImGui::TextUnformatted("GPU viewport: Unavailable");
            else if (!stats.gpuTimeMs)
                ImGui::TextUnformatted("GPU viewport: --");
            else
                ImGui::Text("GPU viewport: %.2f ms", *stats.gpuTimeMs);
            if (stats.hasCompletedSample)
            {
                ImGui::Text("Scene draws: %u (%u calls)", stats.sceneDrawCount, stats.sceneDrawCallCount);
                ImGui::Text("Shadow draws: %u (%u calls)", stats.shadowDrawCount, stats.shadowDrawCallCount);
            }
            else
            {
                ImGui::TextUnformatted("Scene draws: --");
                ImGui::TextUnformatted("Shadow draws: --");
            }
            ImGui::Text("GPU memory: %.1f MB", bytesToMb(memStats.totalAllocatedBytes));
            if (ImGui::BeginMenu("Pass timings"))
            {
                if (!stats.gpuTimestampAvailable)
                {
                    ImGui::TextUnformatted("GPU timestamps: Unavailable");
                }
                else
                {
                    const auto drawPassTiming = [&](const char* name, const std::optional<double>& ms) {
                        if (!stats.hasCompletedSample)
                            ImGui::Text("%s: --", name);
                        else if (ms.has_value())
                            ImGui::Text("%s: %.2f ms", name, *ms);
                        else
                            ImGui::Text("%s: Off", name);
                    };
                    drawPassTiming("Directional shadow", stats.passTimings.directionalShadowMs);
                    drawPassTiming("Spot shadow", stats.passTimings.spotShadowMs);
                    drawPassTiming("Scene main", stats.passTimings.sceneMainMs);
                    drawPassTiming("Selection outline", stats.passTimings.outlineMs);
                    drawPassTiming("SSAO", stats.passTimings.ssaoMs);
                    drawPassTiming("Bloom", stats.passTimings.bloomMs);
                    drawPassTiming("Display", stats.passTimings.displayMs);
                    drawPassTiming("FXAA", stats.passTimings.fxaaMs);
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("GPU memory"))
            {
                ImGui::Text("Meshes (%u): %s", memStats.meshCount, formatMemorySize(memStats.meshBytes).c_str());
                ImGui::Text("Textures (%u): %s", memStats.textureCount,
                            formatMemorySize(memStats.textureBytes).c_str());
                ImGui::Text("Render targets: %s", formatMemorySize(memStats.renderTargetBytes).c_str());
                ImGui::Text("Uniform/Misc: %s", formatMemorySize(memStats.uniformAndMiscBytes).c_str());
                ImGui::Separator();
                ImGui::Text("Total: %s", formatMemorySize(memStats.totalAllocatedBytes).c_str());
                if (memStats.deviceUsageBytes.has_value() && memStats.deviceBudgetBytes.has_value())
                {
                    ImGui::Text("Device heap: %.1f / %.1f MB", bytesToMb(*memStats.deviceUsageBytes),
                                bytesToMb(*memStats.deviceBudgetBytes));
                }
                else
                {
                    ImGui::TextUnformatted("Device heap: Unavailable");
                }
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }
    }

    void EditorScene::snapStepControls()
    {
        auto settings = controller_.snapSettings();
        const auto editStep = [](const char* label, float& step, const std::array<float, 3>& presets) {
            ImGui::PushID(label);
            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(100.0f);
            bool changed = ImGui::InputFloat("##step", &step, 0.0f, 0.0f, "%.6g");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100.0f);
            if (ImGui::BeginCombo("##presets", "Presets"))
            {
                for (const auto preset : presets)
                {
                    const auto name = fmt::format("{:g}", preset);
                    if (ImGui::Selectable(name.c_str(), step == preset))
                    {
                        step = preset;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
            return changed;
        };
        bool changed = editStep("Translate", settings.translateStep, {0.1f, 0.5f, 1.0f});
        changed |= editStep("Rotate (degrees)", settings.rotateStepDegrees, {5.0f, 15.0f, 45.0f});
        changed |= editStep("Scale", settings.scaleStep, {0.05f, 0.1f, 0.25f});
        if (changed)
            controller_.setSnapSettings(settings);
    }

    void EditorScene::statusBar(Editor::EditorApp& app)
    {
        const auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;
        const auto& style = ImGui::GetStyle();
        const float barHeight = ImGui::GetFrameHeight() + style.FramePadding.y * 2.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.FramePadding);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, EditorTheme::rgba(0x19, 0x1C, 0x20));
        if (ImGui::BeginViewportSideBar("##status", ImGui::GetMainViewport(), ImGuiDir_Down, barHeight, flags))
        {
            if (controller_.messageError())
                ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::errorColor());
            const auto text = controller_.statusText();
            ImGui::TextUnformatted(text.c_str());
            if (controller_.messageError())
                ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
            {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35);
                ImGui::TextWrapped("%s\n%s", std::string(controller_.scenePath()).c_str(),
                                   controller_.message().c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }

            char statsBuffer[96]{};
            std::snprintf(statsBuffer, sizeof(statsBuffer), "Entities: %zu | Cached: %zu",
                          app.scene().entities().size(), controller_.cachedModels());
            const float statsWidth = ImGui::CalcTextSize(statsBuffer).x;
            const float itemRightLocal = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
            const float rightEdge = ImGui::GetWindowContentRegionMax().x;
            if (rightEdge - itemRightLocal > statsWidth + ImGui::GetStyle().ItemSpacing.x * 2.0f)
            {
                ImGui::SameLine(rightEdge - statsWidth);
                ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::mutedTextColor());
                ImGui::TextUnformatted(statsBuffer);
                ImGui::PopStyleColor();
            }
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }

    Editor::Callbacks makeCallbacks(std::string startupScene)
    {
        auto demo = std::make_shared<EditorScene>();
        return {[demo, startupScene = std::move(startupScene)](auto& app) {
                    demo->initialize(app, startupScene);
                    app.shadowSettings().enabled = true;
                },
                {},
                [demo](auto& app) { demo->ui(app); },
                [demo](auto& app) { demo->controller().cancelInteraction(app); },
                [demo](auto& app, auto extent, const auto& input) { demo->input(app, extent, input); },
                [demo](auto& app) { demo->layout(app); },
                [demo](auto& app) { demo->controller().requestClose(app); }};
    }
}  // namespace Incubator::Editor
