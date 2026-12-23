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
    namespace
    {
        constexpr const char* kOutlinerEntityPayload = "INCUBATOR_OUTLINER_ENTITY";

        Scene::EntityId findEntityIdByValue(const Scene::Scene& scene, uint64_t rawValue)
        {
            for (size_t index = 0; index < scene.entityCount(); ++index)
            {
                const auto entity = scene.entityAt(index);
                if (entity.id.value() == rawValue)
                    return entity.id;
            }
            return {};
        }
    }  // namespace

    void EditorView::objects(Editor::EditorApp& app)
    {
        if (!objectsOpen_)
            return;
        if (!ImGui::Begin("Objects", &objectsOpen_) || !objectsOpen_)
        {
            ImGui::End();
            return;
        }

        // 若由 F2 快捷键触发，且当前恰好单选一个有效实体，启动该行原地重命名。
        if (controller_.consumeRenameRequested() && controller_.selectedEntities().size() == 1u)
        {
            if (const auto selectedEntity = app.scene().lookup(controller_.selected()))
            {
                inlineRenameEntity_ = selectedEntity->id;
                inlineRenameBuffer_.fill('\0');
                std::copy_n(selectedEntity->name.begin(),
                            std::min(selectedEntity->name.size(), inlineRenameBuffer_.size() - 1),
                            inlineRenameBuffer_.begin());
                inlineRenameFocusPending_ = true;
                inlineRenameWasActive_ = false;
            }
        }
        if (inlineRenameEntity_.valid() && !app.scene().lookup(inlineRenameEntity_))
        {
            inlineRenameEntity_ = {};
            inlineRenameFocusPending_ = false;
            inlineRenameWasActive_ = false;
        }

        // 单行紧凑顶部工具栏：左侧 "+" 创建菜单，中间自适应搜索框，右侧 "More..." 菜单。
        const auto& style = ImGui::GetStyle();
        const float moreWidth = EditorWidgets::iconButtonWidth(EditorIcons::SETTINGS, "...");
        if (EditorWidgets::iconButton("outliner-add", EditorIcons::ADD, "+", "Create object or primitive"))
            ImGui::OpenPopup("Outliner create menu");
        if (ImGui::BeginPopup("Outliner create menu"))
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
            if (ImGui::MenuItem("Empty Object"))
                controller_.createEmptyObject(app);
            if (ImGui::MenuItem("Camera"))
            {
                controller_.commitPanelTransactions(app);
                controller_.operations().createCamera(app.scene(), app.clearColor());
            }
            const bool canAddLight = app.scene().canAddLights(1);
            if (ImGui::MenuItem("Point Light", nullptr, false, canAddLight))
                controller_.addLocalLight(app, Render::LocalLightType::Point);
            if (ImGui::MenuItem("Spot Light", nullptr, false, canAddLight))
                controller_.addLocalLight(app, Render::LocalLightType::Spot);
            ImGui::Separator();
            if (ImGui::MenuItem("Import Model...", nullptr, false, static_cast<bool>(pickExternalModel_)) &&
                importModel(app))
            {
                revealLocatedAsset();
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        const float searchWidth = std::max(40.0f, ImGui::GetContentRegionAvail().x - moreWidth - style.ItemInnerSpacing.x);
        ImGui::SetNextItemWidth(searchWidth);
        EditorWidgets::searchInput("outline-filter", "Filter by name or #id...", outlineFilter_);
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        if (EditorWidgets::iconButton("outliner-more", EditorIcons::SETTINGS, "...", "Object actions"))
            ImGui::OpenPopup("Object actions");
        if (ImGui::BeginPopup("Object actions"))
        {
            const auto selectedId = controller_.selected();
            const auto selectedEntity = controller_.selectedEntities().size() == 1 ? app.scene().lookup(selectedId)
                                                                                   : std::nullopt;
            const auto currentParent = selectedEntity ? selectedEntity->parent : Scene::EntityId{};
            if (ImGui::BeginMenu("Parent selected to... (keep local)", selectedEntity.has_value()))
            {
                bool anyTarget = false;
                for (size_t index = 0; index < app.scene().entityCount(); ++index)
                {
                    const auto candidate = app.scene().entityAt(index);
                    if (!EditorController::canReparentEntity(app.scene(), selectedId, candidate.id))
                        continue;
                    anyTarget = true;
                    const std::string label =
                        (candidate.name.empty() ? std::string("Unnamed") : candidate.name) + " (#" +
                        std::to_string(candidate.id.value()) + ")";
                    ImGui::PushID(std::to_string(candidate.id.value()).c_str());
                    if (ImGui::MenuItem(label.c_str(), nullptr, currentParent == candidate.id))
                        controller_.setParent(app, selectedId, candidate.id);
                    ImGui::PopID();
                }
                if (!anyTarget)
                    ImGui::MenuItem("(No valid parent)", nullptr, false, false);
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Unparent selected (keep local)", nullptr, false,
                                currentParent.valid()))
                controller_.setParent(app, selectedId, {});
            if (ImGui::MenuItem("Show All Hidden", "Alt+H"))
                controller_.showAll(app);
            ImGui::Separator();
            if (ImGui::MenuItem("Clear scene", nullptr, false, app.scene().entityCount() != 0))
                controller_.requestClear(app);
            ImGui::EndPopup();
        }

        const size_t count = app.scene().entityCount();
        ImGui::TextDisabled("Objects: %zu  |  Selected: %zu", count, controller_.selectedEntities().size());
        if (count == 0)
        {
            EditorWidgets::emptyState(EditorIcons::BOX, "No objects", "Click + to create an object or drag from Assets.");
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
            rootIndices.reserve(count);
            for (size_t i = 0; i < count; ++i)
            {
                const auto parent = app.scene().entityAt(i).parent;
                if (parent.valid() && app.scene().lookup(parent).has_value())
                    childrenByParent[parent.value()].push_back(i);
                else
                    rootIndices.push_back(i);
            }

            std::vector<bool> nodeVisible(count, true);
            if (filterActive)
            {
                const auto matchesFilter = [&](const Scene::EntityView& entity) {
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
                    const auto entity = app.scene().entityAt(index);
                    bool visible = matchesFilter(entity);
                    const auto childIt = childrenByParent.find(entity.id.value());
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
            visibleRows.reserve(count);
            Scene::EntityId clicked;
            Scene::EntityId contextEntity;
            Scene::EntityId startRenameEntity;
            std::optional<std::pair<Scene::EntityId, std::string>> commitRename;
            bool cancelRename = false;
            std::optional<std::pair<Scene::EntityId, Scene::EntityId>> pendingReparent;
            std::optional<PrimitiveKind> pendingPrimitive;
            enum class Action { None, Rename, Duplicate, Focus, SnapToGround, ToggleVisibility, Unparent, Delete };
            Action action = Action::None;
            auto* drawList = ImGui::GetWindowDrawList();

            const auto renderNode = [&](auto& self, size_t index, int depth) -> void {
                if (!nodeVisible[index])
                    return;
                const auto entity = app.scene().entityAt(index);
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

                if (inlineRenameEntity_ == entity.id)
                {
                    if (inlineRenameFocusPending_)
                    {
                        ImGui::SetKeyboardFocusHere();
                        inlineRenameFocusPending_ = false;
                    }
                    ImGui::SetNextItemWidth(rowWidth);
                    const bool enter = ImGui::InputText("##inline-rename", inlineRenameBuffer_.data(),
                                                        inlineRenameBuffer_.size(),
                                                        ImGuiInputTextFlags_AutoSelectAll |
                                                            ImGuiInputTextFlags_EnterReturnsTrue);
                    const bool active = ImGui::IsItemActive();
                    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
                    if (escape)
                    {
                        cancelRename = true;
                    }
                    else if (enter || (inlineRenameWasActive_ && !active))
                    {
                        commitRename = {entity.id, std::string(inlineRenameBuffer_.data())};
                    }
                    inlineRenameWasActive_ = active;
                }
                else
                {
                    if (ImGui::Selectable("##entity", controller_.operations().isSelected(entity.id),
                                          ImGuiSelectableFlags_AllowDoubleClick, {rowWidth, ImGui::GetFrameHeight()}))
                    {
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                            startRenameEntity = entity.id;
                        else
                            clicked = entity.id;
                    }
                    const auto pos = ImGui::GetItemRectMin();
                    const auto max = ImGui::GetItemRectMax();
                    const float textY = pos.y + (max.y - pos.y - ImGui::GetFontSize()) * 0.5f;
                    const ImU32 nameColor = entity.visible ? ImGui::GetColorU32(ImGuiCol_Text)
                                                          : ImGui::GetColorU32(EditorTheme::mutedTextColor());
                    float textX = pos.x + 2.0f;
                    drawList->PushClipRect(pos, max, true);
                    const auto& rowIcon = entity.model ? EditorIcons::BOX
                                                       : (entity.light ? EditorIcons::SUN : EditorIcons::PANEL);
                    if (const auto* glyph = EditorIcons::iconLabel(rowIcon, nullptr))
                    {
                        drawList->AddText({textX, textY}, nameColor, glyph);
                        textX += ImGui::CalcTextSize(glyph).x + ImGui::GetStyle().ItemInnerSpacing.x;
                    }
                    drawList->AddText({textX, textY}, nameColor, displayName.c_str());
                    drawList->AddText({textX + ImGui::CalcTextSize(displayName.c_str()).x, textY},
                                      ImGui::GetColorU32(EditorTheme::mutedTextColor()), idSuffix.c_str());
                    drawList->PopClipRect();
                    ImGui::SetItemTooltip("%s%s", displayName.c_str(), idSuffix.c_str());

                    // 拖拽源：允许将实体拖到其他实体上设父级，或拖到列表空白区解绑。
                    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
                    {
                        const uint64_t payloadId = entity.id.value();
                        ImGui::SetDragDropPayload(kOutlinerEntityPayload, &payloadId, sizeof(payloadId));
                        const auto& dragIcon = entity.model ? EditorIcons::BOX
                                                            : (entity.light ? EditorIcons::SUN : EditorIcons::PANEL);
                        if (const auto* glyph = EditorIcons::iconLabel(dragIcon, nullptr))
                        {
                            ImGui::TextUnformatted(glyph);
                            ImGui::SameLine();
                        }
                        ImGui::TextUnformatted(displayName.c_str());
                        ImGui::EndDragDropSource();
                    }

                    // 放置目标：防循环校验通过时高亮边框并在释放时提交重挂。
                    if (ImGui::BeginDragDropTarget())
                    {
                        if (const auto* payload = ImGui::AcceptDragDropPayload(
                                kOutlinerEntityPayload,
                                ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
                        {
                            if (payload->Data && payload->DataSize == sizeof(uint64_t))
                            {
                                const Scene::EntityId draggedId =
                                    findEntityIdByValue(app.scene(), *static_cast<const uint64_t*>(payload->Data));
                                if (EditorController::canReparentEntity(app.scene(), draggedId, entity.id))
                                {
                                    if (payload->IsPreview())
                                    {
                                        drawList->AddRect(pos, max, ImGui::GetColorU32(EditorTheme::accentHoverColor()),
                                                          2.0f, 0, 2.0f);
                                    }
                                    if (payload->IsDelivery())
                                        pendingReparent = {draggedId, entity.id};
                                }
                            }
                        }
                        ImGui::EndDragDropTarget();
                    }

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

            if (visibleRows.empty())
                EditorWidgets::emptyState(EditorIcons::SEARCH, "No matching objects", "Try another name or object ID.");

            // 列表底部空白放置区：将有父级的实体拖至此处即可解绑为根节点。
            const float dropHeight = std::max(ImGui::GetFrameHeight() * 1.5f, ImGui::GetContentRegionAvail().y);
            const ImVec2 dropMin = ImGui::GetCursorScreenPos();
            const ImVec2 dropSize(std::max(1.0f, ImGui::GetContentRegionAvail().x), dropHeight);
            ImGui::Dummy(dropSize);
            if (ImGui::BeginDragDropTarget())
            {
                if (const auto* payload = ImGui::AcceptDragDropPayload(
                        kOutlinerEntityPayload,
                        ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
                {
                    if (payload->Data && payload->DataSize == sizeof(uint64_t))
                    {
                        const Scene::EntityId draggedId =
                            findEntityIdByValue(app.scene(), *static_cast<const uint64_t*>(payload->Data));
                        if (EditorController::canReparentEntity(app.scene(), draggedId, {}))
                        {
                            if (payload->IsPreview())
                            {
                                drawList->AddLine({dropMin.x, dropMin.y + 1.0f},
                                                  {dropMin.x + dropSize.x, dropMin.y + 1.0f},
                                                  ImGui::GetColorU32(EditorTheme::accentHoverColor()), 2.0f);
                            }
                            if (payload->IsDelivery())
                                pendingReparent = {draggedId, Scene::EntityId{}};
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }

            ImGui::EndListBox();

            if (clicked.valid())
            {
                const auto& input = ImGui::GetIO();
                controller_.selectInOutliner(app.scene(), app.clearColor(), clicked, visibleRows,
                                             input.KeyCtrl, input.KeyShift);
            }
            if (cancelRename)
            {
                inlineRenameEntity_ = {};
                inlineRenameFocusPending_ = false;
                inlineRenameWasActive_ = false;
            }
            else if (commitRename)
            {
                controller_.renameEntity(app, commitRename->first, std::move(commitRename->second));
                inlineRenameEntity_ = {};
                inlineRenameFocusPending_ = false;
                inlineRenameWasActive_ = false;
            }
            if (startRenameEntity.valid())
            {
                if (const auto entity = app.scene().lookup(startRenameEntity))
                {
                    controller_.select(app, startRenameEntity);
                    inlineRenameEntity_ = startRenameEntity;
                    inlineRenameBuffer_.fill('\0');
                    std::copy_n(entity->name.begin(),
                                std::min(entity->name.size(), inlineRenameBuffer_.size() - 1),
                                inlineRenameBuffer_.begin());
                    inlineRenameFocusPending_ = true;
                    inlineRenameWasActive_ = false;
                }
            }
            if (pendingReparent)
                controller_.setParent(app, pendingReparent->first, pendingReparent->second);

            // 会调整实体数组的操作在遍历结束后执行。
            switch (action)
            {
                case Action::None: break;
                case Action::Rename:
                    if (const auto entity = app.scene().lookup(contextEntity))
                    {
                        controller_.select(app, contextEntity);
                        inlineRenameEntity_ = contextEntity;
                        inlineRenameBuffer_.fill('\0');
                        std::copy_n(entity->name.begin(),
                                    std::min(entity->name.size(), inlineRenameBuffer_.size() - 1),
                                    inlineRenameBuffer_.begin());
                        inlineRenameFocusPending_ = true;
                        inlineRenameWasActive_ = false;
                    }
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
                    if (const auto entity = app.scene().lookup(contextEntity))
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
        if (const auto primary = app.scene().lookup(controller_.selected()))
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
        ImGui::Spacing();
        ImGui::TextUnformatted("Reset Transform");
        if (ImGui::SmallButton("Reset Pos##multi-reset-pos"))
            controller_.resetSelectedTransform(app, true, false, false);
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset Rot##multi-reset-rot"))
            controller_.resetSelectedTransform(app, false, true, false);
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset Scale##multi-reset-scale"))
            controller_.resetSelectedTransform(app, false, false, true);
        const bool hasModel = std::ranges::any_of(controller_.selectedEntities(), [&](Scene::EntityId id) {
            const auto entity = app.scene().lookup(id);
            return entity && entity->model != nullptr;
        });
        if (hasModel)
        {
            ImGui::Spacing();
            ImGui::TextUnformatted("Shading");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##multi-shading", "Apply to selected..."))
            {
                if (ImGui::Selectable("Unlit"))
                    controller_.setSelectedShading(app, Render::ShadingMode::Unlit);
                if (ImGui::Selectable("Lambert"))
                    controller_.setSelectedShading(app, Render::ShadingMode::Lambert);
                if (ImGui::Selectable("PBR"))
                    controller_.setSelectedShading(app, Render::ShadingMode::Pbr);
                ImGui::EndCombo();
            }
        }
        return true;
    }
}  // namespace Incubator::Editor
