#include "app/editor/ui/editor_view.h"

#include <algorithm>
#include <exception>
#include <imgui.h>
#include <imgui_internal.h>
#include <utility>

#include "app/editor/assets/editor_script_creation.h"
#include "app/editor/editor_resources.h"
#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"
#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/resource/loader/texture_resource.h"

namespace Incubator::Editor
{
    namespace
    {
        bool beginCenteredModal(const char* title, float widthInFonts, bool* open = nullptr)
        {
            const auto* viewport = ImGui::GetMainViewport();
            const float width = std::min(ImGui::GetFontSize() * widthInFonts,
                                         std::max(1.0f, viewport->WorkSize.x - ImGui::GetFontSize()));
            ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, {0.5f, 0.5f});
            ImGui::SetNextWindowSize({width, 0.0f}, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {ImGui::GetFontSize() * 0.7f, ImGui::GetFontSize() * 0.6f});
            const auto flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                               ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking;
            const bool visible = ImGui::BeginPopupModal(title, open, flags);
            ImGui::PopStyleVar();
            return visible;
        }

        bool confirmButton(const char* label)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::accentMutedColor());
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, EditorTheme::accentColor());
            const bool confirmed = ImGui::Button(label);
            ImGui::PopStyleColor(2);
            return confirmed;
        }
    }  // namespace

    void EditorView::registerCommands(EditorApp& app)
    {
        commands_ = {};
        const auto add = [&](const char* category, const char* title, const EditorIcons::Icon& icon, const char* shortcut,
                             std::function<void()> execute, std::function<bool()> available = {}) {
            commands_.add({category, title, shortcut, icon.codepoint, std::move(execute), std::move(available)});
        };
        const auto selected = [this] { return !controller_.selectedEntities().empty(); };
        add("File", "Projects...", EditorIcons::FOLDER, "", [this] { projectsModalRequested_ = true; });
        add("File", "New Project...", EditorIcons::FOLDER, "", [this, &app] { controller_.requestNewProject(app); });
        add("File", "Open Project...", EditorIcons::FOLDER, "", [this, &app] { openProjectWithPicker(app); },
            [this] { return static_cast<bool>(pickDirectory_); });
        add("File", "Open Project in VS Code", EditorIcons::FILE, "",
            [this] { controller_.openProjectInVsCode(); },
            [this] { return controller_.projectRoot().has_value(); });
        add("File", "New Scene", EditorIcons::FILE, "", [this, &app] { controller_.requestNew(app); });
        add("File", "Open Scene", EditorIcons::FOLDER, "", [this, &app] { controller_.requestOpen(app); });
        add("File", "Save Scene", EditorIcons::SAVE, "Ctrl+S", [this] { controller_.requestSave(); });
        add("File", "Save Scene As", EditorIcons::COPY, "", [this] { controller_.beginSaveAs(); });
        add("File", "Create Studio Copy from Template", EditorIcons::FOLDER, "",
            [this] { controller_.beginCreateStudioCopy(); });
        add("File", "Import External Model", EditorIcons::ADD, "", [this, &app] {
            if (importModel(app))
            {
                revealLocatedAsset();
            }
        }, [this] { return static_cast<bool>(pickExternalModel_); });
        add("File", "Export Viewport Screenshot", EditorIcons::CAMERA, "",
            [this, &app] { requestExportScreenshot(app); },
            [this, &app] { return pickScreenshotPath_ && app.sceneOutput().valid(); });
        add("Edit", "Undo", EditorIcons::RESET, "Ctrl+Z", [this, &app] { controller_.undo(app); },
            [this] { return controller_.canUndo(); });
        add("Edit", "Redo", EditorIcons::ROTATE, "Ctrl+Y", [this, &app] { controller_.redo(app); },
            [this] { return controller_.canRedo(); });
        add("Edit", "Duplicate Selected", EditorIcons::COPY, "Ctrl+D",
            [this, &app] { controller_.duplicateSelected(app); }, selected);
        add("Edit", "Delete Selected", EditorIcons::DELETE, "Del",
            [this, &app] { controller_.deleteSelected(app); }, selected);
        add("Edit", "Hide Selected", EditorIcons::EYE_OFF, "H",
            [this, &app] { controller_.setSelectedVisible(app, false); }, selected);
        add("Edit", "Show All Hidden", EditorIcons::EYE, "Alt+H",
            [this, &app] { controller_.showAll(app); });
        const auto canAlign = [this, &app] {
            return filterTopLevelSelectedEntities(app.scene(), controller_.selectedEntities()).size() >= 2u;
        };
        const auto canDistribute = [this, &app] {
            return filterTopLevelSelectedEntities(app.scene(), controller_.selectedEntities()).size() >= 3u;
        };
        add("Edit", "Snap to Ground", EditorIcons::SNAP, "End",
            [this, &app] { controller_.snapSelectedToGround(app); },
            [this, &app] { return !filterTopLevelSelectedEntities(app.scene(), controller_.selectedEntities()).empty(); });
        add("Edit", "Align X Center", EditorIcons::MOVE, "",
            [this, &app] { controller_.alignSelected(app, AlignAxis::X, AlignMode::Center); }, canAlign);
        add("Edit", "Align Y Min", EditorIcons::MOVE, "",
            [this, &app] { controller_.alignSelected(app, AlignAxis::Y, AlignMode::Min); }, canAlign);
        add("Edit", "Align Z Center", EditorIcons::MOVE, "",
            [this, &app] { controller_.alignSelected(app, AlignAxis::Z, AlignMode::Center); }, canAlign);
        add("Edit", "Distribute Along X", EditorIcons::MOVE, "",
            [this, &app] { controller_.distributeSelected(app, AlignAxis::X); }, canDistribute);
        add("Edit", "Distribute Along Y", EditorIcons::MOVE, "",
            [this, &app] { controller_.distributeSelected(app, AlignAxis::Y); }, canDistribute);
        add("Edit", "Distribute Along Z", EditorIcons::MOVE, "",
            [this, &app] { controller_.distributeSelected(app, AlignAxis::Z); }, canDistribute);
        add("Create", "Create Empty Object", EditorIcons::PANEL, "",
            [this, &app] { controller_.createEmptyObject(app); });
        add("Create", "Create Cube", EditorIcons::BOX, "",
            [this, &app] { controller_.createPrimitive(app, PrimitiveKind::Cube); });
        add("Create", "Create Sphere", EditorIcons::BOX, "",
            [this, &app] { controller_.createPrimitive(app, PrimitiveKind::Sphere); });
        add("Create", "Create Plane", EditorIcons::BOX, "",
            [this, &app] { controller_.createPrimitive(app, PrimitiveKind::Plane); });
        add("Create", "Create Cylinder", EditorIcons::BOX, "",
            [this, &app] { controller_.createPrimitive(app, PrimitiveKind::Cylinder); });
        add("Create", "Create Torus", EditorIcons::BOX, "",
            [this, &app] { controller_.createPrimitive(app, PrimitiveKind::Torus); });
        add("Viewport", "Focus Selected", EditorIcons::CAMERA, "F",
            [this, &app] { controller_.focusSelected(app, controller_.lastExtent()); },
            [this, &app] { return controller_.selectionFocusBounds(app.scene()).has_value(); });
        add("Viewport", "Save Camera View...", EditorIcons::CAMERA, "Ctrl+1..9", [this] {
            const auto emptySlot = controller_.cameraBookmarks().findFirstEmptySlot();
            cameraBookmarkTargetSlot_ = emptySlot.value_or(0u);
            const std::string suggested = "Camera " + std::to_string(cameraBookmarkTargetSlot_ + 1);
            cameraBookmarkName_.fill('\0');
            std::copy_n(suggested.begin(), std::min(suggested.size(), cameraBookmarkName_.size() - 1),
                        cameraBookmarkName_.begin());
            saveCameraBookmarkRequested_ = true;
        });
        add("Viewport", "Toggle Wireframe", EditorIcons::BOX, "",
            [&app] { app.wireframeEnabled() = !app.wireframeEnabled(); },
            [&app] { return app.renderer().wireframeSupported(); });
        add("Viewport", "Toggle Grid", EditorIcons::PANEL, "", [this] { debugOptions_.showGrid = !debugOptions_.showGrid; });
        add("Viewport", "Toggle Selection Bounds", EditorIcons::BOX, "",
            [this] { debugOptions_.showSelectionBounds = !debugOptions_.showSelectionBounds; });
        add("Viewport", "Toggle Light Gizmos", EditorIcons::SUN, "",
            [this] { debugOptions_.showLightGizmos = !debugOptions_.showLightGizmos; });
        add("Viewport", "Toggle Shadow Bounds", EditorIcons::BOX, "",
            [this] { debugOptions_.showShadowBounds = !debugOptions_.showShadowBounds; });
        add("Viewport", "Toggle Focus Viewport", EditorIcons::PANEL, "Shift+Space",
            [this] { toggleFocusViewport(); });
        add("Viewport", "Toggle Performance Overlay", EditorIcons::PANEL, "",
            [this] { showStatsOverlay_ = !showStatsOverlay_; });
        add("Workspace", "Restore Default Layout", EditorIcons::RESET, "", [this] { restoreLayout(); });
        const auto panel = [&](const char* title, const char* window, const EditorIcons::Icon& icon, bool& open) {
            add("Workspace", title, icon, "", [this, window, &open] {
                if (window != std::string_view("Scene"))
                    focusViewport_.clearOnManualPanelChange();
                open = true;
                requestedPanelFocus_ = window;
            });
        };
        panel("Show Scene Viewport", "Scene", EditorIcons::PANEL, viewportOpen_);
        panel("Show Objects", "Objects", EditorIcons::BOX, objectsOpen_);
        panel("Show Properties", "Properties", EditorIcons::SETTINGS, propertiesOpen_);
        panel("Show Assets", "Assets", EditorIcons::FOLDER, assetsOpen_);
        panel("Show Console", "Console", EditorIcons::TERMINAL, consoleOpen_);
        add("Tools", "Generate Lua API Definitions", EditorIcons::FILE, "",
            [this, &app] { requestGenerateLuaDefinitions(app); },
            [this] { return controller_.projectRoot().has_value(); });
    }

    void EditorView::commandPalette(EditorApp&)
    {
        constexpr auto TITLE = "Command Palette";
        auto& io = ImGui::GetIO();
        const bool shortcut = io.KeyCtrl && !io.KeyAlt && !io.KeySuper && ImGui::IsKeyPressed(ImGuiKey_K, false);
        if ((std::exchange(paletteRequested_, false) || shortcut) && requestedDocumentDialog() == DocumentDialog::None &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        {
            commandSearch_.front() = '\0';
            commandSelection_ = 0;
            ImGui::OpenPopup(TITLE);
        }
        if (!ImGui::IsPopupOpen(TITLE) || !beginCenteredModal(TITLE, 26.0f))
            return;
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        if (EditorWidgets::searchInput("command-search", "Search commands...", commandSearch_))
            commandSelection_ = 0;
        const auto results = commands_.search(commandSearch_.data());
        std::optional<size_t> execute;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        else if (results.empty())
            EditorWidgets::emptyState(EditorIcons::SEARCH, "No matching commands", "Try a different command name.");
        else
        {
            commandSelection_ = std::min(commandSelection_, results.size() - 1);
            const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
            const bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
            if (up && commandSelection_ > 0)
                --commandSelection_;
            if (down && commandSelection_ + 1 < results.size())
                ++commandSelection_;
            if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
                execute = results[commandSelection_];

            const float rowHeight = ImGui::GetFrameHeightWithSpacing();
            const float maxHeight = ImGui::GetMainViewport()->WorkSize.y * 0.55f;
            const float height = std::min({maxHeight, rowHeight * 7.0f, rowHeight * results.size()});
            if (ImGui::BeginChild("##commands", {0, height}, ImGuiChildFlags_Borders))
            {
                for (size_t i = 0; i < results.size(); ++i)
                {
                    const size_t index = results[i];
                    const auto& command = commands_.commands()[index];
                    ImGui::PushID(static_cast<int>(index));
                    if (ImGui::Selectable("##command", i == commandSelection_, 0, {0, ImGui::GetFrameHeight()}))
                        execute = index;
                    if ((up || down) && i == commandSelection_)
                        ImGui::SetScrollHereY();
                    const auto min = ImGui::GetItemRectMin();
                    const auto max = ImGui::GetItemRectMax();
                    const float pad = ImGui::GetStyle().FramePadding.x;
                    const float y = min.y + (max.y - min.y - ImGui::GetFontSize()) * 0.5f;
                    const float shortcutWidth = command.shortcut.empty() ? 0.0f :
                        ImGui::CalcTextSize(command.shortcut.data()).x + 2.0f * pad;
                    auto* draw = ImGui::GetWindowDrawList();
                    const auto textColor = ImGui::GetColorU32(ImGuiCol_Text);
                    float x = min.x + pad;
                    if (const auto* icon = EditorIcons::iconLabel(EditorIcons::Icon(command.icon), nullptr))
                    {
                        draw->AddText({x, y}, ImGui::GetColorU32(EditorTheme::accentHoverColor()), icon);
                        x += ImGui::CalcTextSize(icon).x + pad;
                    }
                    const float right = max.x - shortcutWidth - 2.0f * pad;
                    if (right > x)
                        ImGui::RenderTextEllipsis(draw, {x, y}, {right, max.y}, right, right,
                                                  command.title.data(), command.title.data() + command.title.size(), nullptr);
                    if (shortcutWidth > 0.0f)
                    {
                        draw->AddRectFilled({max.x - shortcutWidth - pad, y}, {max.x - pad, y + ImGui::GetFontSize()},
                                            ImGui::GetColorU32(EditorTheme::surfaceOverlayColor()), 4.0f);
                        draw->AddText({max.x - shortcutWidth, y}, textColor, command.shortcut.data());
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            if (execute)
                ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        if (execute)
            commands_.execute(*execute);
    }

    EditorView::DocumentDialog EditorView::requestedDocumentDialog() const
    {
        if (controller_.pendingAction() != PendingAction::None && !controller_.pendingSaveAs())
            return DocumentDialog::Unsaved;
        switch (controller_.fileAction())
        {
            case FileAction::Open: return DocumentDialog::Open;
            case FileAction::SaveAs: return DocumentDialog::SaveAs;
            case FileAction::None: return DocumentDialog::None;
        }
        return DocumentDialog::None;
    }

    void EditorView::documentDialogs(EditorApp& app)
    {
        const auto title = [](DocumentDialog dialog) -> const char* {
            switch (dialog)
            {
                case DocumentDialog::Unsaved: return "Unsaved changes";
                case DocumentDialog::Open: return "Open scene";
                case DocumentDialog::SaveAs: return "Save scene as";
                case DocumentDialog::None: return nullptr;
            }
            return nullptr;
        };
        const auto requested = requestedDocumentDialog();
        if (requested != documentDialog_)
        {
            if (requested != DocumentDialog::None)
            {
                if (requested != DocumentDialog::Unsaved)
                    controller_.refreshSceneFiles(app.fileIO());
                ImGui::OpenPopup(title(requested));
            }
            else if (const auto* previous = title(documentDialog_);
                     previous && ImGui::IsPopupOpen(previous) && beginCenteredModal(previous, 26.0f))
            {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            documentDialog_ = requested;
        }
        if (requested == DocumentDialog::None)
            return;

        bool open = true;
        const bool guard = requested == DocumentDialog::Unsaved;
        if (beginCenteredModal(title(requested), guard ? 24.0f : 29.0f, &open))
        {
            const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            const auto file = controller_.scenePath();
            const std::string displayFile = controller_.displayScenePath(file);
            if (guard)
            {
                ImGui::TextUnformatted("Save changes before continuing?");
                ImGui::TextWrapped("%s", displayFile.empty() ? "(unsaved)" : displayFile.c_str());
                ImGui::Separator();
                if (ImGui::Button("Cancel") || escape)
                    open = false;
                ImGui::SameLine();
                if (ImGui::Button("Discard"))
                    controller_.discardPendingAction(app);
                ImGui::SameLine();
                if (confirmButton("Save"))
                    controller_.resolveUnsavedSave(app);
            }
            else
            {
                const bool opening = requested == DocumentDialog::Open;
                ImGui::TextWrapped("Current file: %s", displayFile.empty() ? "(unsaved)" : displayFile.c_str());
                ImGui::Spacing();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Scene files");
                ImGui::SameLine();
                if (ImGui::SmallButton("Refresh##scene-files"))
                    controller_.refreshSceneFiles(app.fileIO());
                bool confirm = false;
                const float listHeight = std::min(ImGui::GetFontSize() * 7.0f,
                                                   ImGui::GetMainViewport()->WorkSize.y * 0.3f);
                if (ImGui::BeginListBox("##scene-files", {-1, listHeight}))
                {
                    const auto& files = controller_.sceneFiles();
                    if (files.empty())
                        ImGui::TextDisabled("No .json scenes found.");
                    for (const auto& entry : files)
                    {
                        const bool selected = std::string_view(controller_.pathBufferData().data()) == entry;
                        if (ImGui::Selectable(entry.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick))
                        {
                            controller_.operationPath(entry);
                            confirm = opening && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                        }
                    }
                    ImGui::EndListBox();
                }
                ImGui::TextUnformatted("Target path");
                ImGui::SetNextItemWidth(-1);
                auto& path = controller_.pathBufferData();
                ImGui::InputText("##path", path.data(), path.size());
                if (controller_.messageError())
                {
                    ImGui::PushTextWrapPos();
                    ImGui::TextColored(EditorTheme::errorColor(), "%s", controller_.message().c_str());
                    ImGui::PopTextWrapPos();
                }
                if (ImGui::Button("Cancel") || escape)
                    open = false;
                ImGui::SameLine();
                if (confirmButton(opening ? "Open" : "Save") || confirm)
                    controller_.confirmFileAction(app);
            }
            if (!open || requested != requestedDocumentDialog())
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (!open)
        {
            if (!guard)
                controller_.cancelFileAction();
            controller_.cancelPendingAction();
        }
        if (!open || requested != requestedDocumentDialog())
            documentDialog_ = DocumentDialog::None;
    }

    void EditorView::createStudioCopyDialog(EditorApp& app)
    {
        constexpr auto TITLE = "Create Studio Copy";
        const bool requested = controller_.isCreateStudioCopyOpen();
        if (requested != studioCopyModalOpen_)
        {
            if (requested)
            {
                ImGui::OpenPopup(TITLE);
            }
            else if (ImGui::IsPopupOpen(TITLE) && beginCenteredModal(TITLE, 30.0f))
            {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            studioCopyModalOpen_ = requested;
        }
        if (!requested)
            return;

        bool open = true;
        if (beginCenteredModal(TITLE, 30.0f, &open))
        {
            const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            ImGui::TextWrapped(
                "Create a fresh Studio project copy from the built-in template without modifying or deleting existing user files.");
            ImGui::Spacing();
            ImGui::TextUnformatted("Destination folder");
            ImGui::SetNextItemWidth(-1);
            auto& path = controller_.studioCopyPathBuffer();
            ImGui::InputText("##studio-copy-path", path.data(), path.size());
            if (!controller_.message().empty())
            {
                ImGui::PushTextWrapPos();
                if (controller_.messageError())
                    ImGui::TextColored(EditorTheme::errorColor(), "%s", controller_.message().c_str());
                else
                    ImGui::TextUnformatted(controller_.message().c_str());
                ImGui::PopTextWrapPos();
            }
            ImGui::Separator();
            if (ImGui::Button("Cancel") || escape)
                open = false;
            ImGui::SameLine();
            if (confirmButton("Create Copy"))
                controller_.confirmCreateStudioCopy(app);
            if (!open || !controller_.isCreateStudioCopyOpen())
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (!open)
            controller_.cancelCreateStudioCopy();
        if (!open || !controller_.isCreateStudioCopyOpen())
            studioCopyModalOpen_ = false;
    }

    void EditorView::openProjectWithPicker(EditorApp& app)
    {
        if (!pickDirectory_)
            return;
        try
        {
            if (const auto dir = pickDirectory_(app, "Open Project Folder"))
                controller_.requestSwitchProject(app, *dir);
        }
        catch (const Error::Exception& error)
        {
            controller_.operations().setStatus(error.message(), true);
        }
    }

    void EditorView::newProjectDialog(EditorApp& app)
    {
        constexpr auto TITLE = "New Project";
        const bool requested = controller_.isNewProjectOpen();
        if (requested != newProjectModalOpen_)
        {
            if (requested)
            {
                ImGui::OpenPopup(TITLE);
            }
            else if (ImGui::IsPopupOpen(TITLE) && beginCenteredModal(TITLE, 30.0f))
            {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            newProjectModalOpen_ = requested;
        }
        if (!requested)
            return;

        bool open = true;
        if (beginCenteredModal(TITLE, 30.0f, &open))
        {
            const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            ImGui::TextUnformatted("Template");
            int templateIndex = controller_.newProjectTemplate() == ProjectTemplate::Studio ? 0 : 1;
            if (ImGui::RadioButton("Studio", &templateIndex, 0))
                controller_.setNewProjectTemplate(ProjectTemplate::Studio);
            ImGui::SameLine();
            if (ImGui::RadioButton("Blank", &templateIndex, 1))
                controller_.setNewProjectTemplate(ProjectTemplate::Blank);

            ImGui::Spacing();
            ImGui::TextUnformatted("Project name");
            ImGui::SetNextItemWidth(-1);
            auto& nameBuf = controller_.newProjectNameBuffer();
            ImGui::InputText("##new-project-name", nameBuf.data(), nameBuf.size());

            ImGui::Spacing();
            ImGui::TextUnformatted("Projects folder");
            const float browseWidth = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2.0f +
                                      ImGui::GetStyle().ItemSpacing.x;
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - browseWidth));
            auto& parentBuf = controller_.newProjectParentDirBuffer();
            ImGui::InputText("##new-project-parent", parentBuf.data(), parentBuf.size());
            ImGui::SameLine();
            ImGui::BeginDisabled(!pickDirectory_);
            if (ImGui::Button("Browse...##new-project-browse"))
            {
                try
                {
                    if (const auto picked = pickDirectory_(app, "Select Default Projects Folder"))
                    {
                        std::string pickedUtf8 = Utils::Utf8::toUtf8String(*picked);
                        std::replace(pickedUtf8.begin(), pickedUtf8.end(), '\\', '/');
                        controller_.setNewProjectParentDir(pickedUtf8);
                    }
                }
                catch (const Error::Exception& error)
                {
                    controller_.operations().setStatus(error.message(), true);
                }
            }
            ImGui::EndDisabled();

            bool setAsDefault = controller_.newProjectSetAsDefaultRoot();
            if (ImGui::Checkbox("Set as default projects folder", &setAsDefault))
                controller_.setNewProjectSetAsDefaultRoot(setAsDefault);

            const auto previewPath = controller_.resolvedNewProjectPath();
            if (!previewPath.empty())
            {
                std::string previewUtf8 = Utils::Utf8::toUtf8String(previewPath);
                std::replace(previewUtf8.begin(), previewUtf8.end(), '\\', '/');
                ImGui::TextDisabled("Location: %s", previewUtf8.c_str());
            }

            if (controller_.messageError() && !controller_.message().empty())
            {
                ImGui::PushTextWrapPos();
                ImGui::TextColored(EditorTheme::errorColor(), "%s", controller_.message().c_str());
                ImGui::PopTextWrapPos();
            }

            ImGui::Separator();
            if (ImGui::Button("Cancel") || escape)
                open = false;
            ImGui::SameLine();
            if (confirmButton("Create Project"))
                controller_.confirmCreateNewProject(app);
            if (!open || !controller_.isNewProjectOpen())
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (!open)
            controller_.cancelNewProject();
        if (!open || !controller_.isNewProjectOpen())
            newProjectModalOpen_ = false;
    }

    void EditorView::resetNewScriptDialog() noexcept
    {
        newScriptModalRequested_ = false;
        newScriptModalOpen_ = false;
        newScriptName_.fill('\0');
        newScriptError_.clear();
        newScriptProjectRoot_.reset();
    }

    void EditorView::newScriptDialog(EditorApp& app)
    {
        constexpr auto TITLE = "New Script";
        if (newScriptModalOpen_ || newScriptModalRequested_)
        {
            if (!controller_.projectRoot().has_value() || newScriptProjectRoot_ != controller_.projectRoot())
            {
                if (newScriptModalOpen_ && ImGui::IsPopupOpen(TITLE) && beginCenteredModal(TITLE, 28.0f))
                {
                    ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
                resetNewScriptDialog();
                return;
            }
        }
        if (std::exchange(newScriptModalRequested_, false))
        {
            newScriptModalOpen_ = true;
            ImGui::OpenPopup(TITLE);
        }
        if (!newScriptModalOpen_)
            return;
        if (!ImGui::IsPopupOpen(TITLE))
        {
            resetNewScriptDialog();
            return;
        }

        bool open = true;
        if (beginCenteredModal(TITLE, 28.0f, &open))
        {
            if (ImGui::IsWindowAppearing())
                ImGui::SetKeyboardFocusHere();
            ImGui::TextDisabled("Folder: assets/%s/", DEFAULT_SCRIPT_DIRECTORY.data());
            ImGui::Spacing();
            ImGui::TextUnformatted("Script name");
            ImGui::SetNextItemWidth(-1);
            const bool enter = ImGui::InputText("##new-script-name", newScriptName_.data(), newScriptName_.size(),
                                                ImGuiInputTextFlags_EnterReturnsTrue);

            const std::string_view rawName(newScriptName_.data());
            if (!rawName.empty())
            {
                try
                {
                    const std::string preview = normalizeNewScriptPath(rawName);
                    ImGui::TextDisabled("Target: assets/%s", preview.c_str());
                }
                catch (const Error::Exception& error)
                {
                    ImGui::PushTextWrapPos();
                    ImGui::TextColored(EditorTheme::errorColor(), "%s", error.message().c_str());
                    ImGui::PopTextWrapPos();
                }
            }
            else
            {
                ImGui::TextDisabled("Target: assets/%s/<name>.lua", DEFAULT_SCRIPT_DIRECTORY.data());
            }

            if (!newScriptError_.empty())
            {
                ImGui::PushTextWrapPos();
                ImGui::TextColored(EditorTheme::errorColor(), "%s", newScriptError_.c_str());
                ImGui::PopTextWrapPos();
            }

            ImGui::Separator();
            const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            if (ImGui::Button("Cancel") || escape)
            {
                open = false;
            }
            else if (confirmButton("Create") || enter)
            {
                std::string error;
                if (controller_.createScript(app, rawName, &error))
                {
                    revealCreatedScript_ = true;
                    open = false;
                }
                else
                {
                    newScriptError_ = std::move(error);
                }
            }
            if (!open)
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (!open)
            resetNewScriptDialog();
    }

    void EditorView::resetLuaDefinitionsDialog() noexcept
    {
        luaDefsConfirmRequested_ = false;
        luaDefsConfirmOpen_ = false;
        luaDefsConfirmTargetPath_.clear();
        luaDefsConfirmProjectRoot_.reset();
    }

    void EditorView::requestGenerateLuaDefinitions(EditorApp& app)
    {
        const auto result = controller_.generateLuaApiDefinitions(app, false);
        if (result && result->status == LuaDefinitionsStatus::NeedsOverwriteConfirmation)
        {
            luaDefsConfirmTargetPath_ = Utils::Utf8::toUtf8String(result->targetPath);
            std::replace(luaDefsConfirmTargetPath_.begin(), luaDefsConfirmTargetPath_.end(), '\\', '/');
            luaDefsConfirmProjectRoot_ = controller_.projectRoot();
            luaDefsConfirmRequested_ = true;
        }
    }

    void EditorView::luaDefinitionsOverwriteDialog(EditorApp& app)
    {
        constexpr auto TITLE = "Overwrite Lua API Definitions";
        if (luaDefsConfirmOpen_ || luaDefsConfirmRequested_)
        {
            if (!controller_.projectRoot().has_value() || luaDefsConfirmProjectRoot_ != controller_.projectRoot())
            {
                if (luaDefsConfirmOpen_ && ImGui::IsPopupOpen(TITLE) && beginCenteredModal(TITLE, 29.0f))
                {
                    ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
                resetLuaDefinitionsDialog();
                return;
            }
        }
        if (std::exchange(luaDefsConfirmRequested_, false))
        {
            luaDefsConfirmOpen_ = true;
            ImGui::OpenPopup(TITLE);
        }
        if (!luaDefsConfirmOpen_)
            return;
        if (!ImGui::IsPopupOpen(TITLE))
        {
            resetLuaDefinitionsDialog();
            return;
        }

        bool open = true;
        if (beginCenteredModal(TITLE, 29.0f, &open))
        {
            const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            ImGui::TextWrapped("The existing Lua API definitions file differs from the bundled version.");
            ImGui::Spacing();
            ImGui::TextWrapped("%s", luaDefsConfirmTargetPath_.c_str());
            ImGui::Spacing();
            ImGui::TextDisabled("Replace it with the bundled definitions?");
            ImGui::Separator();
            if (ImGui::Button("Cancel") || escape)
            {
                open = false;
            }
            else if (confirmButton("Replace"))
            {
                controller_.generateLuaApiDefinitions(app, true);
                open = false;
            }
            if (!open)
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (!open)
            resetLuaDefinitionsDialog();
    }

    void EditorView::projectsDialog(EditorApp& app)
    {
        constexpr auto TITLE = "Projects";
        if (std::exchange(projectsModalRequested_, false))
            ImGui::OpenPopup(TITLE);
        if (!ImGui::IsPopupOpen(TITLE))
            return;

        bool open = true;
        if (!beginCenteredModal(TITLE, 34.0f, &open))
            return;

        const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        const auto& currentRoot = controller_.projectRoot();
        const std::string activeName =
            currentRoot ? Utils::Utf8::toUtf8String(currentRoot->filename()) : std::string("Sandbox");
        EditorWidgets::badgePill(fmt::format("Active: {}", activeName.empty() ? "Project" : activeName).c_str(),
                                 EditorTheme::infoColor());
        ImGui::SameLine();
        if (confirmButton("New Project..."))
        {
            ImGui::CloseCurrentPopup();
            controller_.requestNewProject(app);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!pickDirectory_);
        if (ImGui::Button("Open Project..."))
        {
            ImGui::CloseCurrentPopup();
            openProjectWithPicker(app);
        }
        ImGui::EndDisabled();

        std::string rootText = Utils::Utf8::toUtf8String(controller_.effectiveProjectsDirectory());
        std::replace(rootText.begin(), rootText.end(), '\\', '/');
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Default root: %s", rootText.empty() ? "(not set)" : rootText.c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(!pickDirectory_);
        if (ImGui::SmallButton("Change...##projects-root-change"))
        {
            try
            {
                if (const auto picked = pickDirectory_(app, "Select Default Projects Folder"))
                    controller_.updateDefaultProjectsDirectory(&app.fileIO(), *picked);
            }
            catch (const Error::Exception& error)
            {
                controller_.operations().setStatus(error.message(), true);
            }
        }
        ImGui::EndDisabled();

        ImGui::Separator();
        const auto entries = controller_.recentProjectEntries();
        std::optional<std::string> pendingOpen;
        std::optional<std::string> pendingRemove;
        const float maxHeight = std::min(ImGui::GetFontSize() * 16.0f,
                                         ImGui::GetMainViewport()->WorkSize.y * 0.50f);
        if (ImGui::BeginChild("##projects-cards", {0.0f, maxHeight}, ImGuiChildFlags_Borders))
        {
            if (entries.empty())
            {
                EditorWidgets::emptyState(EditorIcons::FOLDER, "No recent projects",
                                          "Create a new project or open an existing folder.");
            }
            else
            {
                for (size_t i = 0; i < entries.size(); ++i)
                {
                    const auto& entry = entries[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::BeginGroup();
                    EditorWidgets::badgePill(entry.exists ? "Ready" : "Missing",
                                             entry.exists ? EditorTheme::successColor() : EditorTheme::errorColor());
                    ImGui::SameLine();
                    ImGui::TextUnformatted(entry.projectName.c_str());
                    ImGui::SameLine();
                    ImGui::TextDisabled("- %s", entry.sceneName.c_str());

                    ImGui::BeginDisabled(!entry.exists);
                    if (ImGui::SmallButton("Open##proj-open"))
                        pendingOpen = entry.scenePath;
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Remove##proj-remove"))
                        pendingRemove = entry.scenePath;
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", entry.scenePath.c_str());
                    ImGui::EndGroup();

                    const ImVec2 min = ImGui::GetItemRectMin();
                    const ImVec2 max = ImGui::GetItemRectMax();
                    ImGui::GetWindowDrawList()->AddRect(
                        {min.x - 4.0f, min.y - 2.0f}, {max.x + 4.0f, max.y + 2.0f},
                        ImGui::GetColorU32(EditorTheme::mutedTextColor()), 4.0f, 0, 1.0f);
                    ImGui::Spacing();
                    ImGui::PopID();
                }
            }
        }
        ImGui::EndChild();

        if (pendingRemove)
            controller_.removeRecentScene(&app.fileIO(), *pendingRemove);
        if (pendingOpen)
        {
            ImGui::CloseCurrentPopup();
            controller_.requestOpenRecent(app, *pendingOpen);
        }
        ImGui::Separator();
        if (ImGui::Button("Close") || escape || !open)
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void EditorView::saveCameraBookmarkDialog(EditorApp& app)
    {
        constexpr auto TITLE = "Save Camera View";
        if (std::exchange(saveCameraBookmarkRequested_, false))
            ImGui::OpenPopup(TITLE);
        if (!ImGui::IsPopupOpen(TITLE) || !beginCenteredModal(TITLE, 22.0f))
            return;
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::TextUnformatted("View name");
        ImGui::SetNextItemWidth(-1);
        const bool enter = ImGui::InputText("##camera-bookmark-name", cameraBookmarkName_.data(),
                                            cameraBookmarkName_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        int slotDisplay = static_cast<int>(cameraBookmarkTargetSlot_) + 1;
        if (ImGui::SliderInt("Slot", &slotDisplay, 1, static_cast<int>(CameraBookmarkManager::MAX_SLOTS)))
            cameraBookmarkTargetSlot_ = static_cast<size_t>(slotDisplay - 1);
        ImGui::Separator();
        const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (ImGui::Button("Cancel") || escape)
        {
            ImGui::CloseCurrentPopup();
        }
        else if (confirmButton("Save View") || enter)
        {
            controller_.saveCameraBookmarkSlot(app, cameraBookmarkTargetSlot_, cameraBookmarkName_.data());
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void EditorView::aboutDialog(EditorApp& app)
    {
        constexpr auto TITLE = "About Incubator";
        if (std::exchange(aboutRequested_, false))
            ImGui::OpenPopup(TITLE);
        if (!ImGui::IsPopupOpen(TITLE) || !beginCenteredModal(TITLE, 20.0f))
            return;
        if (!aboutIconId_)
        {
            aboutIconId_ = 0;
            try
            {
                if (const auto icon = readEditorIcon(app.fileIO()))
                    aboutIconId_ = app.renderer().registerUiTexture(app.renderer().createTexture(*icon));
            }
            catch (const std::exception& error)
            {
                Log::Registry::get("editor").warn("Cannot show Editor brand icon: {}", error.what());
            }
        }
        if (*aboutIconId_ != 0)
        {
            const float size = ImGui::GetFontSize() * 2.5f;
            ImGui::Image(static_cast<ImTextureID>(*aboutIconId_), {size, size});
            ImGui::SameLine();
        }
        ImGui::TextUnformatted("Incubator " INCUBATOR_EDITOR_VERSION);
        ImGui::SeparatorText("Shortcuts");
        ImGui::TextUnformatted("Ctrl+K   Command Palette\nCtrl+S   Save scene\nCtrl+Z   Undo\n"
                               "Ctrl+Y   Redo\nW / E / R   Move / Rotate / Scale\nF   Focus selected");
        if (confirmButton("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}  // namespace Incubator::Editor
