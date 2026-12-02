#include "editor_scene.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <glm/matrix.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "app/common/lighting_controls.h"
#include "editor_theme.h"
#include "runtime/model/prepared_model.h"

namespace Incubator::Editor
{
    void EditorScene::assets(Editor::EditorApp& app)
    {
        if (!assetsOpen_)
            return;
        if (revealLocatedAsset_)
            ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowSize({ImGui::GetFontSize() * 22, ImGui::GetFontSize() * 22}, ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("Assets", &assetsOpen_) || !assetsOpen_)
        {
            ImGui::End();
            return;
        }
        const bool revealLocated = std::exchange(revealLocatedAsset_, false);
        app.thumbnails().beginFrame();
        // 可点击路径面包屑导航栏
        std::string breadcrumbTarget;
        bool hasBreadcrumbTarget = false;
        ImGui::PushID("breadcrumb");
        if (ImGui::SmallButton("/"))
        {
            breadcrumbTarget.clear();
            hasBreadcrumbTarget = true;
        }
        if (!controller_.assetDirectory().empty())
        {
            const std::string& dir = controller_.assetDirectory();
            size_t start = 0;
            int segIndex = 0;
            while (start < dir.size())
            {
                const size_t slash = dir.find('/', start);
                const size_t end = slash == std::string::npos ? dir.size() : slash;
                const std::string segment = dir.substr(start, end - start);
                const std::string cumulative = dir.substr(0, end);
                if (!segment.empty())
                {
                    ImGui::SameLine(0.0f, 4.0f);
                    ImGui::TextDisabled(">");
                    ImGui::SameLine(0.0f, 4.0f);
                    ImGui::PushID(segIndex++);
                    if (ImGui::SmallButton(segment.c_str()))
                    {
                        breadcrumbTarget = cumulative;
                        hasBreadcrumbTarget = true;
                    }
                    ImGui::PopID();
                }
                if (slash == std::string::npos)
                    break;
                start = slash + 1;
            }
        }
        ImGui::PopID();
        if (hasBreadcrumbTarget)
            controller_.browseDirectory(breadcrumbTarget);

        const auto& style = ImGui::GetStyle();
        const auto buttonWidth = [&](const char* label) {
            return ImGui::CalcTextSize(label).x + 2.0f * style.FramePadding.x;
        };
        const bool hasParent = !controller_.assetDirectory().empty();
        const float viewWidth = ImGui::CalcTextSize("List").x + ImGui::CalcTextSize("Grid").x +
                                2.0f * (ImGui::GetFrameHeight() + style.ItemInnerSpacing.x);
        const float primaryWidth = buttonWidth("Import...") + buttonWidth("Refresh") + buttonWidth("More...") +
                                   2.0f * style.ItemSpacing.x;
        const float available = ImGui::GetContentRegionAvail().x;
        const bool showRefresh = available >= primaryWidth;
        const bool showAllTools = available >= primaryWidth + viewWidth + 2.0f * style.ItemSpacing.x +
                                                (hasParent ? buttonWidth("Up") + style.ItemSpacing.x : 0.0f);
        if (hasParent && showAllTools)
        {
            if (ImGui::SmallButton("Up"))
                controller_.parentDirectory();
            ImGui::SameLine();
        }
        bool revealImported = false;
        if (ImGui::SmallButton("Import..."))
        {
            try
            {
                if (const auto path = pickExternalModel_(app))
                    revealImported = controller_.importExternalModel(app, *path).has_value();
            }
            catch (const Error::Exception& error)
            {
                controller_.operations().setStatus(error.message(), true);
            }
        }
        const auto refresh = [&] {
            app.thumbnails().clear();
            controller_.browseDirectory(controller_.assetDirectory());
        };
        if (showRefresh)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Refresh"))
                refresh();
        }
        if (showAllTools)
        {
            ImGui::SameLine();
            if (ImGui::RadioButton("List", !assetsGrid_))
                assetsGrid_ = false;
            ImGui::SameLine();
            if (ImGui::RadioButton("Grid", assetsGrid_))
                assetsGrid_ = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("More..."))
            ImGui::OpenPopup("Asset options");
        if (ImGui::BeginPopup("Asset options"))
        {
            if (!showAllTools)
            {
                if (!showRefresh && ImGui::MenuItem("Refresh"))
                    refresh();
                if (ImGui::MenuItem("List", nullptr, !assetsGrid_))
                    assetsGrid_ = false;
                if (ImGui::MenuItem("Grid", nullptr, assetsGrid_))
                    assetsGrid_ = true;
                ImGui::Separator();
            }
            ImGui::Text("Listed: %zu | Cached: %zu", controller_.assetEntries().size(), controller_.cachedModels());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Listed: directory entries only. Cached: prepared models.");
            if (ImGui::MenuItem("Clear unused models"))
            {
                controller_.collectUnusedModels();
                app.thumbnails().clear();
            }
            ImGui::EndPopup();
        }
        if (!controller_.assetError().empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::errorColor());
            ImGui::TextWrapped("%s", controller_.assetError().c_str());
            ImGui::PopStyleColor();
        }
        if (controller_.messageError())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::errorColor());
            ImGui::TextWrapped("%s", controller_.message().c_str());
            ImGui::PopStyleColor();
        }
        std::string enter;
        const auto drawPreview = [&](const Resource::AssetEntry& entry, float size) {
            const ImVec2 dimensions{size, size};
            const bool visible = ImGui::IsRectVisible(dimensions);
            ImGui::Dummy(dimensions);
            if (!visible)
                return;
            const auto preview = controller_.assetThumbnail(app, entry);
            const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f);
            if (preview.state == AssetThumbnailState::Ready)
            {
                const auto extent = preview.extent;
                const float scale = size / std::max(extent.width, extent.height);
                const ImVec2 inset{(size - scale * extent.width) / 2, (size - scale * extent.height) / 2};
                draw->AddImage(static_cast<ImTextureID>(preview.textureId), {min.x + inset.x, min.y + inset.y},
                               {max.x - inset.x, max.y - inset.y});
                return;
            }
            const bool failed = preview.state == AssetThumbnailState::Failed;
            const char* symbol = failed ? "!" :
                                 entry.kind == Resource::AssetKind::Directory ? "/" :
                                 entry.kind == Resource::AssetKind::Dependency ? "-" : "...";
            const auto label = ImGui::CalcTextSize(symbol);
            draw->AddText({min.x + (size - label.x) / 2, min.y + (size - label.y) / 2},
                          ImGui::GetColorU32(failed ? EditorTheme::errorColor() : EditorTheme::mutedTextColor()),
                          symbol);
            if (failed && ImGui::IsItemHovered())
                ImGui::SetTooltip("Preview failed. Refresh or reload to retry.");
        };
        const auto drawName = [&](const Resource::AssetEntry& entry, bool focused) {
            const char* kind = "File";
            const char* badge = "[FILE]";
            ImVec4 badgeColor = EditorTheme::mutedTextColor();
            if (entry.kind == Resource::AssetKind::Directory)
            {
                kind = "Directory";
                badge = "[DIR]";
                badgeColor = EditorTheme::badgeDirColor();
            }
            else if (entry.kind == Resource::AssetKind::Model)
            {
                kind = "Model candidate";
                badge = "[MODEL]";
                badgeColor = EditorTheme::badgeModelColor();
            }
            else if (entry.kind == Resource::AssetKind::Texture)
            {
                kind = "Texture";
                badge = "[TEX]";
                badgeColor = EditorTheme::badgeTextureColor();
            }
            else if (entry.kind == Resource::AssetKind::Dependency)
            {
                kind = "Dependency";
                badge = "[DEP]";
            }
            if (focused && assetsGrid_)
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered));
            ImGui::PushStyleColor(ImGuiCol_Text, badgeColor);
            ImGui::TextUnformatted(badge);
            ImGui::PopStyleColor();
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::TextUnformatted(entry.name.c_str());
            if (focused && assetsGrid_)
                ImGui::PopStyleColor();
            if (focused && (revealImported || revealLocated))
                ImGui::SetScrollHereY();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n%s", entry.path.c_str(), kind);
        };
        const auto drawActions = [&](const Resource::AssetEntry& entry) {
            if (entry.kind == Resource::AssetKind::Directory && ImGui::Button("Enter"))
                enter = entry.path;
            if (entry.kind == Resource::AssetKind::Model)
            {
                if (ImGui::Button("Add"))
                    controller_.addModel(app, entry.path);
                ImGui::SameLine();
                if (ImGui::Button("Reload"))
                    controller_.reloadAsset(app, entry.path);
            }
        };
        const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                           ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        const auto actionsWidth = ImGui::CalcTextSize("Add").x + ImGui::CalcTextSize("Reload").x +
                                  4 * style.FramePadding.x + style.ItemSpacing.x;
        if (assetsGrid_)
        {
            const auto cardWidth = std::max(120.0f, actionsWidth + 2 * style.CellPadding.x);
            const auto columns = std::clamp(static_cast<int>(ImGui::GetContentRegionAvail().x / cardWidth), 1, 64);
            if (ImGui::BeginTable("##asset-grid", columns, ImGuiTableFlags_ScrollY |
                                                            ImGuiTableFlags_SizingStretchSame |
                                                            ImGuiTableFlags_BordersInner))
            {
                for (const auto& entry : controller_.assetEntries())
                {
                    ImGui::TableNextColumn();
                    ImGui::PushID(entry.path.c_str());
                    drawPreview(entry, 64.0f);
                    drawName(entry, entry.path == controller_.focusedAssetPath());
                    drawActions(entry);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        else
        {
            const bool showHeaders = ImGui::GetContentRegionAvail().y >= 2.0f * ImGui::GetFrameHeightWithSpacing();
            if (ImGui::BeginTable("##assets", 2, tableFlags))
            {
                ImGui::TableSetupColumn("Name / type", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, actionsWidth);
                if (showHeaders)
                    ImGui::TableHeadersRow();
                for (const auto& entry : controller_.assetEntries())
                {
                    ImGui::PushID(entry.path.c_str());
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    const bool focused = entry.path == controller_.focusedAssetPath();
                    if (focused)
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImGuiCol_Header));
                    drawPreview(entry, 24.0f);
                    ImGui::SameLine();
                    drawName(entry, focused);
                    ImGui::TableNextColumn();
                    drawActions(entry);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        if (!enter.empty())
            controller_.browseDirectory(enter);
        ImGui::End();
    }

    void EditorScene::objects(Editor::EditorApp& app)
    {
        if (!objectsOpen_)
            return;
        if (!ImGui::Begin("Objects", &objectsOpen_) || !objectsOpen_)
        {
            ImGui::End();
            return;
        }
        ImGui::TextUnformatted("New model");
        ImGui::SetNextItemWidth(-1);
        int modelIndex = controller_.useObjModel() ? 1 : 0;
        if (ImGui::Combo("##model", &modelIndex, "Avocado\0Teapot\0"))
            controller_.selectModel(modelIndex == 1);
        if (ImGui::Button("Create object", {-1, 0}))
            controller_.createEntity(app);
        if (ImGui::Button("More..."))
            ImGui::OpenPopup("Object actions");
        if (ImGui::BeginPopup("Object actions"))
        {
            const auto selectedId = controller_.selected();
            const auto* selectedEntity = controller_.selectedEntities().size() == 1 ? app.scene().find(selectedId)
                                                                                   : nullptr;
            const auto isDescendantOrSelf = [&](Scene::EntityId candidateId) {
                if (!selectedEntity || !candidateId.valid())
                    return true;
                Scene::EntityId cursor = candidateId;
                const auto total = app.scene().entities().size();
                for (size_t steps = 0; cursor.valid() && steps <= total; ++steps)
                {
                    if (cursor == selectedId)
                        return true;
                    const auto* node = app.scene().find(cursor);
                    cursor = node ? node->parent : Scene::EntityId{};
                }
                return false;
            };
            if (ImGui::BeginMenu("Parent selected to... (keep local)", selectedEntity != nullptr))
            {
                bool anyTarget = false;
                for (const auto& candidate : app.scene().entities())
                {
                    if (isDescendantOrSelf(candidate.id))
                        continue;
                    anyTarget = true;
                    const std::string label =
                        (candidate.name.empty() ? std::string("Unnamed") : candidate.name) + " (#" +
                        std::to_string(candidate.id.value()) + ")";
                    ImGui::PushID(std::to_string(candidate.id.value()).c_str());
                    if (ImGui::MenuItem(label.c_str(), nullptr, selectedEntity->parent == candidate.id))
                        controller_.setParent(app, selectedId, candidate.id);
                    ImGui::PopID();
                }
                if (!anyTarget)
                    ImGui::MenuItem("(No valid parent)", nullptr, false, false);
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Unparent selected (keep local)", nullptr, false,
                                selectedEntity != nullptr && selectedEntity->parent.valid()))
                controller_.setParent(app, selectedId, {});
            ImGui::Separator();
            if (ImGui::MenuItem("Clear scene", nullptr, false, !app.scene().entities().empty()))
                controller_.requestClear(app);
            ImGui::EndPopup();
        }
        ImGui::Separator();
        const auto entities = app.scene().entities();
        ImGui::Text("Objects: %zu", entities.size());
        ImGui::SameLine();
        ImGui::Text("Selected: %zu", controller_.selectedEntities().size());
        const bool hasFilter = outlineFilter_[0] != '\0';
        const float clearWidth = hasFilter ? (ImGui::CalcTextSize("X").x + ImGui::GetStyle().FramePadding.x * 2.0f +
                                              ImGui::GetStyle().ItemSpacing.x)
                                           : 0.0f;
        ImGui::SetNextItemWidth(std::max(60.0f, ImGui::GetContentRegionAvail().x - clearWidth));
        ImGui::InputTextWithHint("##outline-filter", "Filter by name or #id...", outlineFilter_.data(),
                                 outlineFilter_.size());
        if (hasFilter)
        {
            ImGui::SameLine();
            if (ImGui::Button("X##clear-outline-filter"))
                outlineFilter_[0] = '\0';
        }
        std::string filterLower(outlineFilter_.data());
        for (char& ch : filterLower)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const bool filterActive = !filterLower.empty();

        if (ImGui::BeginListBox("##entities", {-1, -1}))
        {
            std::unordered_map<uint64_t, std::vector<size_t>> childrenByParent;
            std::vector<size_t> rootIndices;
            rootIndices.reserve(entities.size());
            for (size_t i = 0; i < entities.size(); ++i)
            {
                const auto parent = entities[i].parent;
                if (parent.valid() && app.scene().find(parent) != nullptr)
                    childrenByParent[parent.value()].push_back(i);
                else
                    rootIndices.push_back(i);
            }

            std::vector<bool> nodeVisible(entities.size(), true);
            if (filterActive)
            {
                const auto matchesFilter = [&](const Scene::Entity& entity) {
                    const std::string idStr = std::to_string(entity.id.value());
                    if (idStr.find(filterLower) != std::string::npos ||
                        ("#" + idStr).find(filterLower) != std::string::npos)
                        return true;
                    std::string nameLower = entity.name.empty() ? std::string("unnamed") : entity.name;
                    for (char& ch : nameLower)
                        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    return nameLower.find(filterLower) != std::string::npos;
                };
                std::fill(nodeVisible.begin(), nodeVisible.end(), false);
                const auto markSubtree = [&](auto& self, size_t index) -> bool {
                    bool visible = matchesFilter(entities[index]);
                    const auto childIt = childrenByParent.find(entities[index].id.value());
                    if (childIt != childrenByParent.end())
                    {
                        for (const size_t childIdx : childIt->second)
                            visible = self(self, childIdx) || visible;
                    }
                    nodeVisible[index] = visible;
                    return visible;
                };
                for (const size_t rootIdx : rootIndices)
                    markSubtree(markSubtree, rootIdx);
            }

            std::vector<Scene::EntityId> visibleRows;
            visibleRows.reserve(entities.size());
            Scene::EntityId clicked;
            auto* drawList = ImGui::GetWindowDrawList();
            const auto renderNode = [&](auto& self, size_t index, int depth) -> void {
                if (!nodeVisible[index])
                    return;
                const auto& entity = entities[index];
                visibleRows.push_back(entity.id);
                const auto id = std::to_string(entity.id.value());
                const std::string displayName = entity.name.empty() ? std::string("Unnamed") : entity.name;
                const std::string idSuffix = " (#" + id + ")";
                const auto childIt = childrenByParent.find(entity.id.value());
                const bool hasKids = childIt != childrenByParent.end() && !childIt->second.empty();
                const bool collapsed = !filterActive && collapsedEntities_.contains(entity.id.value());

                ImGui::PushID(id.c_str());
                bool visible = entity.visible;
                if (ImGui::Checkbox("##vis", &visible))
                    controller_.setVisible(app, entity.id, visible);
                ImGui::SameLine();
                if (depth > 0)
                {
                    ImGui::Dummy({static_cast<float>(depth) * 14.0f, 0.0f});
                    ImGui::SameLine(0.0f, 4.0f);
                }
                if (hasKids)
                {
                    if (ImGui::SmallButton(collapsed ? ">##expand" : "v##expand"))
                    {
                        if (collapsed)
                            collapsedEntities_.erase(entity.id.value());
                        else
                            collapsedEntities_.insert(entity.id.value());
                    }
                    ImGui::SameLine(0.0f, 4.0f);
                }
                if (ImGui::Selectable("##entity", controller_.operations().isSelected(entity.id)))
                    clicked = entity.id;
                const auto pos = ImGui::GetItemRectMin();
                const float textY = pos.y + (ImGui::GetItemRectSize().y - ImGui::GetFontSize()) * 0.5f;
                const ImU32 nameColor = entity.visible
                                            ? ImGui::GetColorU32(ImGuiCol_Text)
                                            : ImGui::GetColorU32(EditorTheme::mutedTextColor());
                drawList->AddText({pos.x + 2.0f, textY}, nameColor, displayName.data(),
                                  displayName.data() + displayName.size());
                const float nameWidth = ImGui::CalcTextSize(displayName.c_str()).x;
                drawList->AddText({pos.x + 2.0f + nameWidth, textY},
                                  ImGui::GetColorU32(EditorTheme::mutedTextColor()), idSuffix.data(),
                                  idSuffix.data() + idSuffix.size());
                ImGui::PopID();

                if (hasKids && !collapsed)
                {
                    for (const size_t childIdx : childIt->second)
                        self(self, childIdx, depth + 1);
                }
            };
            for (const size_t rootIdx : rootIndices)
                renderNode(renderNode, rootIdx, 0);
            if (clicked.valid())
            {
                const auto& input = ImGui::GetIO();
                controller_.selectInOutliner(app.scene(), app.clearColor(), clicked, visibleRows,
                                             input.KeyCtrl, input.KeyShift);
            }
            ImGui::EndListBox();
        }
        ImGui::End();
    }

    bool EditorScene::selectionSummary(Editor::EditorApp& app)
    {
        const auto count = controller_.selectedEntities().size();
        if (count < 2)
            return false;
        ImGui::Text("%zu objects selected", count);
        if (const auto* primary = app.scene().find(controller_.selected()))
            ImGui::Text("Primary: %s", primary->name.empty() ? "Unnamed" : primary->name.c_str());
        if (ImGui::Button("Select primary"))
            controller_.select(app, controller_.selected());
        ImGui::SameLine();
        if (ImGui::Button("Clear selection"))
            controller_.select(app, {});
        if (ImGui::Button("Show selected"))
            controller_.setSelectedVisible(app, true);
        ImGui::SameLine();
        if (ImGui::Button("Hide selected"))
            controller_.setSelectedVisible(app, false);
        if (ImGui::Button("Duplicate"))
            controller_.duplicateSelected(app);
        ImGui::SameLine();
        if (ImGui::Button("Delete selected"))
            controller_.deleteSelected(app);
        return true;
    }

    void EditorScene::materialSection(Editor::EditorApp& app, const Scene::Entity& entity,
                                      float labelWidth, float controlWidth)
    {
        const auto finishMaterialEdit = [&]() {
            if (controller_.activePanelTransaction() == PanelTransactionKind::Material)
                controller_.commitPanelTransactions(app);
        };
        if (entity.id != lastMaterialEntity_)
            finishMaterialEdit();

        if (!entity.model || entity.model->materialSlots().empty())
        {
            lastMaterialEntity_ = {};
            ImGui::TextColored(EditorTheme::mutedTextColor(), "Selected entity has no model materials.");
        }
        else
        {
            const auto rowLabel = [labelWidth](const char* label) {
                const float rowStartX = ImGui::GetCursorPosX();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(label);
                ImGui::SameLine(rowStartX + labelWidth);
            };

            const auto& slots = entity.model->materialSlots();
            if (selectedMaterialSlot_ >= slots.size())
                selectedMaterialSlot_ = 0;

            auto shadingLabel = [](Render::ShadingMode mode) -> const char* {
                switch (mode)
                {
                    case Render::ShadingMode::Unlit:
                        return "Unlit";
                    case Render::ShadingMode::Lambert:
                        return "Lambert";
                    case Render::ShadingMode::Pbr:
                    default:
                        return "PBR";
                }
            };

            const auto& activeSlot = slots[selectedMaterialSlot_];
            const std::string activeSlotLabel =
                fmt::format("Slot {} ({})", activeSlot.sourceMaterialIndex, shadingLabel(activeSlot.sourceDesc.shading));
            rowLabel("Material slot");
            ImGui::SetNextItemWidth(controlWidth);
            if (ImGui::BeginCombo("##mat-slot", activeSlotLabel.c_str()))
            {
                for (size_t i = 0; i < slots.size(); ++i)
                {
                    const bool isSelected = (i == selectedMaterialSlot_);
                    const std::string itemLabel =
                        fmt::format("Slot {} ({})", slots[i].sourceMaterialIndex, shadingLabel(slots[i].sourceDesc.shading));
                    if (ImGui::Selectable(itemLabel.c_str(), isSelected))
                    {
                        if (controller_.activePanelTransaction() == PanelTransactionKind::Material)
                            controller_.commitPanelTransactions(app);
                        selectedMaterialSlot_ = i;
                    }
                    if (isSelected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            const auto& slot = slots[selectedMaterialSlot_];
            auto alphaSummary = [&]() -> std::string {
                switch (slot.sourceDesc.alphaMode)
                {
                    case Render::AlphaMode::Mask:
                        return fmt::format("Mask ({:.2f})", slot.sourceDesc.alphaCutoff);
                    case Render::AlphaMode::Blend:
                        return fmt::format("Blend ({:.2f})", slot.sourceDesc.baseAlpha);
                    case Render::AlphaMode::Opaque:
                    default:
                        return "Opaque";
                }
            };
            const bool hasEmissive = slot.sourceDesc.emissiveTexture.valid() ||
                                     slot.sourceDesc.emissiveFactor[0] > 0.0f ||
                                     slot.sourceDesc.emissiveFactor[1] > 0.0f ||
                                     slot.sourceDesc.emissiveFactor[2] > 0.0f;
            rowLabel("Alpha");
            ImGui::TextUnformatted(alphaSummary().c_str());
            rowLabel("Double-sided");
            ImGui::TextUnformatted(slot.sourceDesc.doubleSided ? "Yes" : "No");
            rowLabel("Emissive");
            ImGui::TextUnformatted(hasEmissive ? "Yes" : "No");

            if (slot.sourceDesc.shading != Render::ShadingMode::Pbr)
            {
                finishMaterialEdit();
                lastMaterialEntity_ = {};
                ImGui::Spacing();
                ImGui::PushTextWrapPos();
                ImGui::TextColored(
                    EditorTheme::mutedTextColor(),
                    slot.sourceDesc.shading == Render::ShadingMode::Unlit
                        ? "Source Unlit material preserves imported appearance and cannot be overridden."
                        : "Switch entity shading to PBR to edit PBR material parameters.");
                ImGui::PopTextWrapPos();
            }
            else
            {
                lastMaterialEntity_ = entity.id;
                const auto& raw = app.window().input();
                const bool windowFocused = raw.focused() && !raw.focusLost();
                auto& operations = controller_.operations();
                const Scene::MaterialOverride* currentOverride = nullptr;
                for (const auto& entry : entity.materialOverrides)
                {
                    if (entry.value.materialSlot == slot.sourceMaterialIndex)
                    {
                        currentOverride = &entry.value;
                        break;
                    }
                }

                Scene::MaterialOverride edited{
                    slot.sourceMaterialIndex,
                    currentOverride ? currentOverride->color : slot.sourceDesc.color,
                    currentOverride ? currentOverride->roughnessMode : slot.sourceDesc.roughnessMode,
                    currentOverride ? currentOverride->roughness : slot.sourceDesc.roughness,
                    currentOverride ? currentOverride->metallicMode : slot.sourceDesc.metallicMode,
                    currentOverride ? currentOverride->metallic : slot.sourceDesc.metallic,
                };

                ImGui::Separator();
                rowLabel("Base color");
                const bool colorChanged = ImGui::ColorEdit3("##mat-color", edited.color.data(), ImGuiColorEditFlags_NoInputs);
                ImGui::PushID("##mat-color");
                const bool colorPickerOpen = ImGui::IsPopupOpen("picker");
                ImGui::PopID();
                const bool colorActive = (ImGui::IsItemActive() || colorPickerOpen) && windowFocused;

                rowLabel("Roughness mode");
                ImGui::SetNextItemWidth(controlWidth);
                int roughnessModeIdx = edited.roughnessMode == Render::MaterialParameterMode::FixedValue ? 1 : 0;
                const bool roughnessModeChanged =
                    ImGui::Combo("##mat-roughness-mode", &roughnessModeIdx, "Texture x Factor\0Fixed value\0");

                rowLabel("Roughness");
                ImGui::SetNextItemWidth(controlWidth);
                const bool roughnessChanged =
                    ImGui::SliderFloat("##mat-roughness", &edited.roughness, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                const bool roughnessActive = ImGui::IsItemActive() && windowFocused;

                rowLabel("Metallic mode");
                ImGui::SetNextItemWidth(controlWidth);
                int metallicModeIdx = edited.metallicMode == Render::MaterialParameterMode::FixedValue ? 1 : 0;
                const bool metallicModeChanged =
                    ImGui::Combo("##mat-metallic-mode", &metallicModeIdx, "Texture x Factor\0Fixed value\0");

                rowLabel("Metallic");
                ImGui::SetNextItemWidth(controlWidth);
                const bool metallicChanged =
                    ImGui::SliderFloat("##mat-metallic", &edited.metallic, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                const bool metallicActive = ImGui::IsItemActive() && windowFocused;

                const bool matWidgetActive = colorActive || roughnessActive || metallicActive;
                if (matWidgetActive && controller_.activePanelTransaction() != PanelTransactionKind::Material)
                    controller_.beginPanelTransaction(app, PanelTransactionKind::Material);

                if (colorChanged || roughnessChanged || metallicChanged)
                    operations.setMaterialOverride(app.scene(), app.clearColor(), edited);

                if (!matWidgetActive && controller_.activePanelTransaction() == PanelTransactionKind::Material)
                    controller_.commitPanelTransactions(app);

                if (roughnessModeChanged || metallicModeChanged)
                {
                    edited.roughnessMode = roughnessModeIdx == 1 ? Render::MaterialParameterMode::FixedValue
                                                                 : Render::MaterialParameterMode::TextureFactor;
                    edited.metallicMode = metallicModeIdx == 1 ? Render::MaterialParameterMode::FixedValue
                                                               : Render::MaterialParameterMode::TextureFactor;
                    controller_.setMaterialOverride(app, edited);
                }

                ImGui::Spacing();
                const float halfWidth = std::max(60.0f, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
                ImGui::BeginDisabled(currentOverride == nullptr);
                if (ImGui::Button("Reset slot##mat-reset-slot", {halfWidth, 0.0f}))
                    controller_.resetMaterialOverride(app, slot.sourceMaterialIndex);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(entity.materialOverrides.empty());
                if (ImGui::Button("Reset all##mat-reset-all", {halfWidth, 0.0f}))
                    controller_.resetAllMaterialOverrides(app);
                ImGui::EndDisabled();
            }
        }
    }

    void EditorScene::consolePanel()
    {
        if (!consoleOpen_)
            return;
        if (!ImGui::Begin("Console", &consoleOpen_))
        {
            ImGui::End();
            return;
        }

        const char* levelItems = "Trace\0Debug\0Info\0Warn\0Error\0";
        int levelIdx = std::clamp(static_cast<int>(consoleMinLevel_), 0, 4);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.5f);
        if (ImGui::Combo("##console-level", &levelIdx, levelItems))
            consoleMinLevel_ = static_cast<Log::Level>(levelIdx);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 11.5f));
        ImGui::InputTextWithHint("##console-filter", "Filter module or message...", consoleFilter_.data(),
                                 consoleFilter_.size());
        ImGui::SameLine();
        ImGui::Checkbox("Auto-scroll", &consoleAutoScroll_);
        ImGui::SameLine();
        if (ImGui::Button("Clear##console-clear"))
            logBuffer_.clear();

        ImGui::Separator();
        const auto entries = logBuffer_.snapshot();
        const uint64_t currentSeq = logBuffer_.lastSequence();
        const std::string_view keyword(consoleFilter_.data());
        const auto levelTag = [](Log::Level level) -> const char* {
            switch (level)
            {
                case Log::Level::TRACE:
                    return "TRACE";
                case Log::Level::DEBUG:
                    return "DEBUG";
                case Log::Level::INFO:
                    return "INFO";
                case Log::Level::WARN:
                    return "WARN";
                case Log::Level::ERROR:
                    return "ERROR";
                case Log::Level::CRITICAL:
                    return "CRIT";
                case Log::Level::OFF:
                    break;
            }
            return "INFO";
        };

        if (ImGui::BeginChild("##console-scroll", {0.0f, 0.0f}, false, ImGuiWindowFlags_HorizontalScrollbar))
        {
            for (const auto& entry : entries)
            {
                if (!EditorLogBuffer::matchesFilter(entry, consoleMinLevel_, keyword))
                    continue;
                ImVec4 color = ImGui::GetStyleColorVec4(ImGuiCol_Text);
                if (entry.level == Log::Level::WARN)
                    color = ImVec4(0.95f, 0.78f, 0.30f, 1.0f);
                else if (entry.level == Log::Level::ERROR || entry.level == Log::Level::CRITICAL)
                    color = EditorTheme::errorColor();
                else if (entry.level == Log::Level::DEBUG || entry.level == Log::Level::TRACE)
                    color = EditorTheme::mutedTextColor();
                ImGui::PushStyleColor(ImGuiCol_Text, color);
                ImGui::Text("[%s] [%s] %s", levelTag(entry.level), entry.logger.c_str(), entry.message.c_str());
                ImGui::PopStyleColor();
            }
            if (consoleAutoScroll_ && currentSeq != lastConsoleSequence_)
                ImGui::SetScrollHereY(1.0f);
            lastConsoleSequence_ = currentSeq;
        }
        ImGui::EndChild();
        ImGui::End();
    }

}  // namespace Incubator::Editor
