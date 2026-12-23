#include "app/editor/ui/editor_view.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fmt/format.h>
#include <string>

#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"
#include "runtime/core/error/error.h"

namespace Incubator::Editor
{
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

    void EditorView::updateSmoothedFrameStats(double deltaSeconds) noexcept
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

    void EditorView::drawStatsOverlay(Editor::EditorApp& app)
    {
        if (!showStatsOverlay_ || !viewportOpen_)
        {
            controller_.setStatsOverlaySize(std::nullopt);
            return;
        }
        const auto& region = app.viewportRegion();
        if (!app.sceneDrawList() || !std::isfinite(region.origin.x) || !std::isfinite(region.origin.y) ||
            !std::isfinite(region.size.x) || !std::isfinite(region.size.y) || region.size.x <= 1.0 ||
            region.size.y <= 1.0)
        {
            controller_.setStatsOverlaySize(std::nullopt);
            return;
        }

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
        ImGui::PushStyleColor(ImGuiCol_WindowBg, EditorTheme::surfaceOverlayColor());
        const bool overlayVisible = ImGui::Begin("##viewport-stats-overlay", nullptr, kOverlayFlags);
        ImGui::PopStyleColor();
        if (!overlayVisible)
        {
            controller_.setStatsOverlaySize(std::nullopt);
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
        const ImVec2 winSize = ImGui::GetWindowSize();
        controller_.setStatsOverlaySize(glm::vec2(winSize.x, winSize.y));
        ImGui::End();
    }

    bool EditorView::importModel(EditorApp& app)
    {
        if (!pickExternalModel_)
            return false;
        try
        {
            if (const auto path = pickExternalModel_(app))
                return controller_.importExternalModel(app, *path).has_value();
        }
        catch (const Error::Exception& error)
        {
            controller_.operations().setStatus(error.message(), true);
        }
        return false;
    }

    void EditorView::toolbar(EditorApp& app)
    {
        const auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;
        const auto& style = ImGui::GetStyle();
        const float barHeight = ImGui::GetFrameHeight() + style.FramePadding.y * 2.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.FramePadding);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, EditorTheme::surfacePanelColor());
        if (ImGui::BeginViewportSideBar("##toolbar", ImGui::GetMainViewport(), ImGuiDir_Up, barHeight, flags))
        {
            ImGui::BeginDisabled(!canPlay());
            if (ImGui::Button("Play"))
                playAction_ = PlayAction::Play;
            ImGui::SetItemTooltip("Run a copy of the current scene");
            ImGui::SameLine();
            bool hasScript = false;
            for (size_t i = 0; i < app.scene().entityCount(); ++i)
            {
                if (app.scene().entityAt(i).script.has_value())
                {
                    hasScript = true;
                    break;
                }
            }
            ImGui::BeginDisabled(hasScript || !selectedRoot(app.scene()));
            if (ImGui::Button("Move selected (WASD)"))
                playAction_ = PlayAction::MoveSelected;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(hasScript
                                      ? "Disabled when the scene contains Lua scripts; use Play instead"
                                      : "Play movement example: select one root object, then move it with WASD");
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
            ImGui::SameLine();
            if (EditorWidgets::iconButton("toolbar-new", EditorIcons::FILE, "New", "New scene"))
                controller_.requestNew(app);
            ImGui::SameLine();
            if (EditorWidgets::iconButton("toolbar-open", EditorIcons::FOLDER, "Open", "Open scene"))
                controller_.requestOpen(app);
            ImGui::SameLine();
            const bool dirty = controller_.isDirty();
            const std::string saveLabel = std::string(EditorIcons::iconLabel(EditorIcons::SAVE, "Save")) +
                                          (dirty ? " *###toolbar-save" : "###toolbar-save");
            if (ImGui::Button(saveLabel.c_str()))
                controller_.requestSave();
            ImGui::SetItemTooltip("Save scene (Ctrl+S)");
            ImGui::SameLine();
            if (EditorWidgets::iconButton("toolbar-save-as", EditorIcons::COPY, "Save As", "Save scene as..."))
                controller_.beginSaveAs();
            ImGui::SameLine();
            if (EditorWidgets::iconButton("toolbar-import", EditorIcons::ADD, "Import", "Import external model") &&
                importModel(app))
            {
                revealLocatedAsset();
            }
            ImGui::SameLine();
            ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
            ImGui::SameLine();

            const auto undoName = controller_.undoLabel();
            const std::string undoTooltip =
                undoName.empty() ? "Undo (Ctrl+Z)" : fmt::format("Undo: {} (Ctrl+Z)", undoName);
            ImGui::BeginDisabled(!controller_.canUndo());
            if (EditorWidgets::iconButton("toolbar-undo", EditorIcons::RESET, "Undo", undoTooltip.c_str()))
                controller_.undo(app);
            ImGui::EndDisabled();
            ImGui::SameLine();
            const auto redoName = controller_.redoLabel();
            const std::string redoTooltip =
                redoName.empty() ? "Redo (Ctrl+Y)" : fmt::format("Redo: {} (Ctrl+Y)", redoName);
            ImGui::BeginDisabled(!controller_.canRedo());
            if (EditorWidgets::iconButton("toolbar-redo", EditorIcons::ROTATE, "Redo", redoTooltip.c_str()))
                controller_.redo(app);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::ArrowButton("##toolbar-history", ImGuiDir_Down))
                ImGui::OpenPopup("Edit history");
            ImGui::SetItemTooltip("Edit history");
            if (ImGui::BeginPopup("Edit history"))
            {
                const auto entries = controller_.operations().historyEntries();
                std::optional<size_t> jumpTarget;
                for (auto it = entries.rbegin(); it != entries.rend(); ++it)
                {
                    const auto& entry = *it;
                    const std::string rowLabel =
                        fmt::format("{}{} {}###history-{}", entry.isSaved ? "* " : "  ",
                                    entry.isCurrent ? ">" : " ", entry.label, entry.stepIndex);
                    if (ImGui::Selectable(rowLabel.c_str(), entry.isCurrent))
                        jumpTarget = entry.stepIndex;
                    if (entry.isSaved && ImGui::IsItemHovered())
                        ImGui::SetTooltip("Saved revision");
                }
                if (jumpTarget.has_value())
                    controller_.jumpToHistory(app, *jumpTarget);
                ImGui::EndPopup();
            }
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }

    void EditorView::viewportToolbar(Editor::EditorApp& app)
    {
        constexpr std::array modes{
            EditorWidgets::Segment{"Move", &EditorIcons::MOVE, "Translate (W)", "###viewport-translate"},
            EditorWidgets::Segment{"Rotate", &EditorIcons::ROTATE, "Rotate (E)", "###viewport-rotate"},
            EditorWidgets::Segment{"Scale", &EditorIcons::SCALE, "Scale (R)", "###viewport-scale"},
        };
        constexpr std::array spaces{
            EditorWidgets::Segment{"World", &EditorIcons::WORLD, "World (X)"},
            EditorWidgets::Segment{"Local", &EditorIcons::BOX, "Local (X)"},
        };
        constexpr std::array modeValues{GizmoMode::Translate, GizmoMode::Rotate, GizmoMode::Scale};
        auto mode = static_cast<size_t>(controller_.gizmoMode());
        const bool isLocal = controller_.gizmoSpace() == GizmoSpace::Local;
        size_t space = isLocal ? 1u : 0u;
        const char* spaceLabel = isLocal ? "Local (X)###gizmo-space" : "World (X)###gizmo-space";
        const auto snap = controller_.snapSettings();
        bool snapEnabled = snap.enabled;
        const char* snapLabel = snapEnabled ? "Snap on###toolbar-snap" : "Snap off###toolbar-snap";
        constexpr auto stepsLabel = "Steps...###toolbar-snap-steps";
        const std::string stepButton = modeValues[mode] == GizmoMode::Rotate
            ? fmt::format("{:g} deg###toolbar-snap-steps", snap.rotateStepDegrees)
            : modeValues[mode] == GizmoMode::Scale
                ? fmt::format("{:g}%###toolbar-snap-steps", snap.scaleStep * 100.0f)
                : fmt::format("{:g}###toolbar-snap-steps", snap.translateStep);
        constexpr auto focusLabel = "Focus (F)";
        constexpr auto resetLabel = "Reset view";
        const auto& style = ImGui::GetStyle();
        const auto buttonWidth = [&](const char* label) {
            return ImGui::CalcTextSize(label, nullptr, true).x + 2.0f * style.FramePadding.x;
        };
        const float available = ImGui::GetContentRegionAvail().x;
        const float gap = style.ItemSpacing.x;
        const float displayWidth = EditorWidgets::iconButtonWidth(EditorIcons::SETTINGS, "Display");
        const float modeWidth = EditorWidgets::segmentedWidth(modes) + gap;
        const float spaceWidth = EditorWidgets::segmentedWidth(spaces) + gap;
        const float snapWidth = EditorWidgets::iconButtonWidth(EditorIcons::SNAP, "Snap") + gap;
        const float stepsWidth = buttonWidth(stepButton.c_str()) + gap;
        const float cameraWidth = buttonWidth(focusLabel) + buttonWidth(resetLabel) +
                                  EditorWidgets::iconButtonWidth(EditorIcons::CAMERA, "Cameras") + 3.0f * gap;
        const float screenshotWidth = EditorWidgets::iconButtonWidth(EditorIcons::CAMERA, "Screenshot") + gap;
        const float focusModeWidth = EditorWidgets::iconButtonWidth(EditorIcons::PANEL, "Focus") + gap;
        const float primary = displayWidth + modeWidth;
        constexpr float MIN_INLINE_MODE_WIDTH = 224.0f;
        const bool showModes = available >= std::max(primary, MIN_INLINE_MODE_WIDTH);
        const bool showSpace = showModes && available >= primary + spaceWidth;
        const bool showSnap = showSpace && available >= primary + spaceWidth + snapWidth;
        const float throughSteps = primary + spaceWidth + snapWidth + stepsWidth;
        const bool showSteps = showSnap && available >= throughSteps;
        const bool showCamera = showSteps && available >= throughSteps + cameraWidth;
        const bool showScreenshot = showSteps && available >= throughSteps + (showCamera ? cameraWidth : 0.0f) +
                                                              screenshotWidth;
        const bool showFocusMode = showModes && available >= primary + focusModeWidth;

        const bool canFocus = controller_.selectionFocusBounds(app.scene()).has_value();
        const auto focus = [&] { controller_.focusSelected(app, controller_.lastExtent()); };
        const auto toggleSnap = [&] {
            auto settings = controller_.snapSettings();
            settings.enabled = !settings.enabled;
            controller_.setSnapSettings(settings);
        };

        if (showModes)
        {
            if (EditorWidgets::segmentedControl("gizmo-mode", modes, mode))
                controller_.setGizmoMode(modeValues[mode]);
            ImGui::SameLine();
        }
        if (showSpace)
        {
            if (EditorWidgets::segmentedControl("gizmo-space", spaces, space))
                controller_.toggleGizmoSpace();
            ImGui::SameLine();
        }
        if (showSnap)
        {
            if (EditorWidgets::iconToggleButton("toolbar-snap", EditorIcons::SNAP, "Snap", snapEnabled,
                                                "Snap: hold Ctrl during a drag to invert"))
                toggleSnap();
            ImGui::SameLine();
        }
        if (showSteps)
        {
            if (ImGui::Button(stepButton.c_str()))
                ImGui::OpenPopup("Snap steps");
            ImGui::SetItemTooltip("Snap steps");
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
            if (EditorWidgets::iconButton("viewport-cameras", EditorIcons::CAMERA, "Cameras",
                                          "Camera bookmarks (Ctrl+1..9 save, Alt+1..9 recall)"))
                ImGui::OpenPopup("Camera bookmarks");
            ImGui::SameLine();
        }
        if (ImGui::BeginPopup("Camera bookmarks"))
        {
            if (ImGui::MenuItem("Save Current View..."))
            {
                const auto emptySlot = controller_.cameraBookmarks().findFirstEmptySlot();
                cameraBookmarkTargetSlot_ = emptySlot.value_or(0u);
                const std::string suggested = fmt::format("Camera {}", cameraBookmarkTargetSlot_ + 1);
                cameraBookmarkName_.fill('\0');
                std::copy_n(suggested.begin(), std::min(suggested.size(), cameraBookmarkName_.size() - 1),
                            cameraBookmarkName_.begin());
                saveCameraBookmarkRequested_ = true;
            }
            ImGui::Separator();
            bool anyBookmark = false;
            for (size_t i = 0; i < CameraBookmarkManager::MAX_SLOTS; ++i)
            {
                const auto* bm = controller_.cameraBookmarks().slot(i);
                if (!bm)
                    continue;
                anyBookmark = true;
                ImGui::PushID(static_cast<int>(i));
                const std::string label = fmt::format("{}  {} (Alt+{})", i + 1, bm->name, i + 1);
                if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_DontClosePopups,
                                      {ImGui::GetFontSize() * 11.0f, 0.0f}))
                {
                    controller_.flyToCameraBookmarkSlot(app, i);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (EditorWidgets::iconButton("update", EditorIcons::RESET, "Upd", "Update to current view"))
                    controller_.saveCameraBookmarkSlot(app, i, bm->name);
                ImGui::SameLine();
                if (EditorWidgets::iconButton("del", EditorIcons::DELETE, "Del", "Delete camera bookmark"))
                    controller_.removeCameraBookmarkSlot(app, i);
                ImGui::PopID();
            }
            if (!anyBookmark)
                ImGui::TextDisabled("No saved camera views yet.");
            ImGui::EndPopup();
        }
        if (showScreenshot)
        {
            if (EditorWidgets::iconButton("viewport-screenshot", EditorIcons::CAMERA, "Screenshot",
                                          "Export viewport screenshot"))
                requestExportScreenshot(app);
            ImGui::SameLine();
        }

        const bool compact = available < displayWidth;
        const bool openDisplay = compact
            ? ImGui::Button("...###viewport-display", {std::max(1.0f, available), 0.0f})
            : EditorWidgets::iconButton("viewport-display", EditorIcons::SETTINGS, "Display", "Display settings");
        if (openDisplay)
            ImGui::OpenPopup("Viewport display");
        if (showFocusMode)
        {
            ImGui::SameLine();
            bool focusActive = focusViewport_.active;
            if (EditorWidgets::iconToggleButton(
                    "toolbar-focus-viewport", EditorIcons::PANEL, focusActive ? "Restore" : "Focus", focusActive,
                    focusActive ? "Exit focus viewport (Shift+Space)" : "Focus viewport (Shift+Space)"))
            {
                toggleFocusViewport();
            }
        }

        if (showSteps && ImGui::BeginPopup("Snap steps"))
        {
            snapStepControls();
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("Viewport display"))
        {
            if (!showModes)
            {
                for (size_t i = 0; i < modes.size(); ++i)
                    if (ImGui::MenuItem(modes[i].tooltip, nullptr, controller_.gizmoMode() == modeValues[i]))
                        controller_.setGizmoMode(modeValues[i]);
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
                if (ImGui::MenuItem("Save Camera View..."))
                {
                    const auto emptySlot = controller_.cameraBookmarks().findFirstEmptySlot();
                    cameraBookmarkTargetSlot_ = emptySlot.value_or(0u);
                    const std::string suggested = fmt::format("Camera {}", cameraBookmarkTargetSlot_ + 1);
                    cameraBookmarkName_.fill('\0');
                    std::copy_n(suggested.begin(), std::min(suggested.size(), cameraBookmarkName_.size() - 1),
                                cameraBookmarkName_.begin());
                    saveCameraBookmarkRequested_ = true;
                }
                ImGui::Separator();
            }

            if (!showScreenshot && ImGui::MenuItem("Export Screenshot..."))
                requestExportScreenshot(app);
            if (!showFocusMode && ImGui::MenuItem("Focus viewport", "Shift+Space", focusViewport_.active))
                toggleFocusViewport();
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

    void EditorView::snapStepControls()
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
}  // namespace Incubator::Editor
