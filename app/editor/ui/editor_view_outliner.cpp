#include "app/editor/ui/editor_view.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>
#include <vector>

#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"
#include "runtime/model/prepared_model.h"

namespace Incubator::Editor
{
    void EditorView::objects(Editor::EditorApp& app)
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
        const bool hasLegacyPresets = app.assetSource().exists("models/avocado/glTF/Avocado.gltf") ||
                                      app.assetSource().exists("models/utah_teapot/utah_teapot.obj");
        const char* modelLabels = hasLegacyPresets ? "Avocado\0Teapot\0" : "SciFi Helmet\0Pedestal\0";
        if (ImGui::Combo("##model", &modelIndex, modelLabels))
            controller_.selectModel(modelIndex == 1);
        if (ImGui::Button("Create object", {-1, 0}))
            controller_.createEntity(app);
        if (ImGui::Button("More..."))
            ImGui::OpenPopup("Object actions");
        if (ImGui::BeginPopup("Object actions"))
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
            ImGui::Separator();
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
        EditorWidgets::searchInput("outline-filter", "Filter by name or #id...", outlineFilter_);
        if (entities.empty())
        {
            EditorWidgets::emptyState(EditorIcons::BOX, "No objects", "Create an object or add a model from Assets.");
            ImGui::End();
            return;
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
            Scene::EntityId contextEntity;
            std::optional<PrimitiveKind> pendingPrimitive;
            enum class Action { None, Rename, Duplicate, Focus, SnapToGround, ToggleVisibility, Unparent, Delete };
            Action action = Action::None;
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
                const auto rowStart = ImGui::GetCursorScreenPos();
                const float indent = std::min(static_cast<float>(depth) * ImGui::GetStyle().IndentSpacing,
                                              ImGui::GetContentRegionAvail().x * 0.30f);
                if (indent > 0.0f)
                {
                    const float guideX = rowStart.x + indent - ImGui::GetStyle().ItemInnerSpacing.x;
                    drawList->AddLine({guideX, rowStart.y}, {guideX, rowStart.y + ImGui::GetFrameHeight()},
                                      ImGui::GetColorU32(ImGuiCol_Separator));
                    ImGui::SetCursorScreenPos({rowStart.x + indent, rowStart.y});
                }
                if (hasKids)
                {
                    const auto& arrow = collapsed ? EditorIcons::EXPAND : EditorIcons::COLLAPSE;
                    if (EditorWidgets::iconButton("expand", arrow, collapsed ? ">" : "v",
                                                  collapsed ? "Expand children" : "Collapse children") &&
                        !filterActive)
                    {
                        if (collapsed)
                            collapsedEntities_.erase(entity.id.value());
                        else
                            collapsedEntities_.insert(entity.id.value());
                    }
                    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                }

                const auto& eye = entity.visible ? EditorIcons::EYE : EditorIcons::EYE_OFF;
                const char* visibilityText = entity.visible ? "Hide" : "Show";
                const float gap = ImGui::GetStyle().ItemSpacing.x;
                const float visibilityWidth = EditorWidgets::iconButtonWidth(eye, visibilityText);
                const float rowWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x - visibilityWidth - gap);
                if (ImGui::Selectable("##entity", controller_.operations().isSelected(entity.id), 0,
                                      {rowWidth, ImGui::GetFrameHeight()}))
                    clicked = entity.id;
                const auto pos = ImGui::GetItemRectMin();
                const auto max = ImGui::GetItemRectMax();
                const float textY = pos.y + (max.y - pos.y - ImGui::GetFontSize()) * 0.5f;
                const ImU32 nameColor = entity.visible ? ImGui::GetColorU32(ImGuiCol_Text)
                                                      : ImGui::GetColorU32(EditorTheme::mutedTextColor());
                float textX = pos.x + 2.0f;
                drawList->PushClipRect(pos, max, true);
                if (const auto* glyph = EditorIcons::iconLabel(entity.model ? EditorIcons::BOX : EditorIcons::PANEL,
                                                              nullptr))
                {
                    drawList->AddText({textX, textY}, nameColor, glyph);
                    textX += ImGui::CalcTextSize(glyph).x + ImGui::GetStyle().ItemInnerSpacing.x;
                }
                drawList->AddText({textX, textY}, nameColor, displayName.c_str());
                drawList->AddText({textX + ImGui::CalcTextSize(displayName.c_str()).x, textY},
                                  ImGui::GetColorU32(EditorTheme::mutedTextColor()), idSuffix.c_str());
                drawList->PopClipRect();
                ImGui::SetItemTooltip("%s%s", displayName.c_str(), idSuffix.c_str());

                if (ImGui::BeginPopupContextItem("entity-context"))
                {
                    const auto item = [&](const char* label, Action next, bool enabled = true) {
                        if (ImGui::MenuItem(label, nullptr, false, enabled))
                        {
                            action = next;
                            contextEntity = entity.id;
                        }
                    };
                    item("Rename", Action::Rename);
                    item("Duplicate", Action::Duplicate);
                    item("Focus Camera", Action::Focus, entity.visible);
                    item("Snap to Ground", Action::SnapToGround);
                    item("Toggle Visibility", Action::ToggleVisibility);
                    item("Unparent", Action::Unparent, entity.parent.valid());
                    if (ImGui::BeginMenu("Create Primitive"))
                    {
                        for (const auto& spec : builtinPrimitives())
                        {
                            if (ImGui::MenuItem(spec.displayName.data()))
                                pendingPrimitive = spec.kind;
                        }
                        ImGui::EndMenu();
                    }
                    ImGui::Separator();
                    item("Delete", Action::Delete);
                    ImGui::EndPopup();
                }
                ImGui::SameLine();
                bool visible = entity.visible;
                if (EditorWidgets::iconToggleButton("vis", eye, visibilityText, visible, visibilityText))
                    controller_.setVisible(app, entity.id, visible);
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
            if (visibleRows.empty())
                EditorWidgets::emptyState(EditorIcons::SEARCH, "No matching objects", "Try another name or object ID.");
            ImGui::EndListBox();

            // 会调整实体数组的操作在遍历结束后执行。
            switch (action)
            {
                case Action::None: break;
                case Action::Rename:
                    controller_.select(app, contextEntity);
                    propertiesOpen_ = true;
                    focusObjectName_ = true;
                    ImGui::SetWindowFocus("Properties");
                    break;
                case Action::Duplicate:
                    controller_.select(app, contextEntity);
                    controller_.duplicateSelected(app);
                    break;
                case Action::Focus:
                    controller_.select(app, contextEntity);
                    controller_.focusSelected(app, controller_.lastExtent());
                    break;
                case Action::SnapToGround:
                    if (!controller_.operations().isSelected(contextEntity))
                        controller_.select(app, contextEntity);
                    controller_.snapSelectedToGround(app);
                    break;
                case Action::ToggleVisibility:
                    if (const auto* entity = app.scene().find(contextEntity))
                        controller_.setVisible(app, contextEntity, !entity->visible);
                    break;
                case Action::Unparent:
                    controller_.setParent(app, contextEntity, {});
                    break;
                case Action::Delete:
                    controller_.select(app, contextEntity);
                    controller_.deleteSelected(app);
                    break;
            }
            if (pendingPrimitive)
                controller_.createPrimitive(app, *pendingPrimitive);
        }
        ImGui::End();
    }

    bool EditorView::selectionSummary(Editor::EditorApp& app)
    {
        const auto count = controller_.selectedEntities().size();
        if (count < 2)
            return false;
        EditorWidgets::badgePill((std::to_string(count) + " objects selected").c_str(), EditorTheme::infoColor());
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
}  // namespace Incubator::Editor
