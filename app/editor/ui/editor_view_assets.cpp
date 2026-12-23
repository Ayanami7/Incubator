#include "app/editor/ui/editor_view.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "app/editor/assets/editor_asset_drag.h"
#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"

namespace Incubator::Editor
{
    namespace
    {
        struct AssetAppearance
        {
            const char* label;
            const EditorIcons::Icon* icon;
            ImVec4 color;
        };

        AssetAppearance appearance(AssetType type)
        {
            switch (type)
            {
                case AssetType::Directory: return {"Folder", &EditorIcons::FOLDER, EditorTheme::badgeDirColor()};
                case AssetType::Model: return {"Model", &EditorIcons::BOX, EditorTheme::badgeModelColor()};
                case AssetType::Texture: return {"Texture", &EditorIcons::IMAGE, EditorTheme::badgeTextureColor()};
                case AssetType::Hdri: return {"HDRI", &EditorIcons::SUN, EditorTheme::warningColor()};
                case AssetType::Scene: return {"Scene", &EditorIcons::PANEL, EditorTheme::infoColor()};
                case AssetType::Dependency: return {"Dependency", &EditorIcons::FILE, EditorTheme::mutedTextColor()};
                default: return {"File", &EditorIcons::FILE, EditorTheme::mutedTextColor()};
            }
        }

        void drawAssetName(const std::string& name, ImVec2 position, float width, bool twoLines)
        {
            auto* draw = ImGui::GetWindowDrawList();
            auto* font = ImGui::GetFont();
            const float fontSize = ImGui::GetFontSize();
            const char* begin = name.data();
            const char* end = begin + name.size();
            const float right = position.x + width;
            if (twoLines)
            {
                const auto* line = font->CalcWordWrapPositionA(fontSize / font->FontSize, begin, end, width);
                if (line > begin && line < end)
                {
                    draw->AddText(position, ImGui::GetColorU32(ImGuiCol_Text), begin, line);
                    position.y += ImGui::GetTextLineHeight();
                    begin = line;
                    while (begin < end && *begin == ' ')
                        ++begin;
                }
            }
            ImGui::RenderTextEllipsis(draw, position, {right, position.y + ImGui::GetTextLineHeight()},
                                      right, right, begin, end, nullptr);
        }
    }  // namespace

    void EditorView::assets(Editor::EditorApp& app)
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
        const auto right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        ImGui::PushID("breadcrumb");
        if (ImGui::SmallButton("assets###asset-root"))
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
                    const float width = ImGui::CalcTextSize(segment.c_str()).x + 2.0f * ImGui::GetStyle().FramePadding.x;
                    if (ImGui::GetItemRectMax().x + width + ImGui::GetFontSize() <= right)
                    {
                        ImGui::SameLine(0.0f, 4.0f);
                        ImGui::TextDisabled(">");
                        ImGui::SameLine(0.0f, 4.0f);
                    }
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
        const bool hasProject = controller_.projectRoot().has_value();
        const float newScriptWidth = buttonWidth("New Script");
        if (right - ImGui::GetItemRectMax().x >= newScriptWidth + style.ItemSpacing.x)
        {
            ImGui::SameLine();
            const float slack = right - ImGui::GetCursorScreenPos().x - newScriptWidth;
            if (slack > 0.0f)
                ImGui::SetCursorScreenPos({right - newScriptWidth, ImGui::GetCursorScreenPos().y});
        }
        ImGui::BeginDisabled(!hasProject);
        if (ImGui::SmallButton("New Script"))
        {
            newScriptName_.fill('\0');
            newScriptError_.clear();
            newScriptProjectRoot_ = controller_.projectRoot();
            newScriptModalRequested_ = true;
        }
        ImGui::EndDisabled();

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
            revealImported = importModel(app);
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
        constexpr std::array filters{
            EditorWidgets::Segment{"All", nullptr, "All assets", "###assets-filter-all"},
            EditorWidgets::Segment{"Models", &EditorIcons::BOX, "Models", "###assets-filter-model"},
            EditorWidgets::Segment{"Textures", &EditorIcons::IMAGE, "Textures", "###assets-filter-texture"},
            EditorWidgets::Segment{"HDRI", &EditorIcons::SUN, "HDRI", "###assets-filter-hdri"},
            EditorWidgets::Segment{"Scenes", &EditorIcons::PANEL, "Scenes", "###assets-filter-scene"},
        };
        size_t selectedFilter = static_cast<size_t>(assetFilter_);
        const float filterRowWidth = ImGui::GetContentRegionAvail().x;
        const float minimumSearchWidth = ImGui::GetFontSize() * 3.8f;
        if (EditorWidgets::segmentedWidth(filters) + minimumSearchWidth + style.ItemSpacing.x <= filterRowWidth)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * 0.5f);
            if (EditorWidgets::segmentedControl("asset-types", filters, selectedFilter))
                assetFilter_ = static_cast<AssetType>(selectedFilter);
            ImGui::PopStyleVar();
        }
        else
        {
            ImGui::SetNextItemWidth(std::min(filterRowWidth, ImGui::GetFontSize() * 4.6f));
            if (ImGui::BeginCombo("##asset-types", filters[selectedFilter].label))
            {
                for (size_t i = 0; i < filters.size(); ++i)
                    if (ImGui::Selectable(filters[i].label, i == selectedFilter))
                        assetFilter_ = static_cast<AssetType>(i);
                ImGui::EndCombo();
            }
        }
        if (right - ImGui::GetItemRectMax().x >= minimumSearchWidth + style.ItemSpacing.x)
            ImGui::SameLine();
        EditorWidgets::searchInput("asset-search", "Filter assets...", assetSearch_);

        const bool revealCreated = std::exchange(revealCreatedScript_, false);
        const bool reveal = revealImported || revealLocated || revealCreated;
        const auto entries = controller_.assetEntries();
        const auto focusedEntry = std::ranges::find(entries, controller_.focusedAssetPath(), &Resource::AssetEntry::path);
        if (reveal && focusedEntry != entries.end() && !matchesAssetFilter(*focusedEntry, assetFilter_, assetSearch_.data()))
        {
            assetFilter_ = AssetType::All;
            assetSearch_.front() = '\0';
        }
        std::vector<const Resource::AssetEntry*> visibleEntries;
        for (const auto& entry : entries)
            if (matchesAssetFilter(entry, assetFilter_, assetSearch_.data()))
                visibleEntries.push_back(&entry);

        std::string enter;
        std::string sceneToOpen;
        std::string scriptToOpen;
        std::string scriptToReveal;
        std::string scriptToCheck;
        const auto drawAsset = [&](const Resource::AssetEntry& entry, bool card) {
            const auto type = assetType(entry);
            const auto visual = appearance(type);
            const bool focused = entry.path == controller_.focusedAssetPath();
            const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
            const float line = ImGui::GetTextLineHeight();
            const float padding = style.FramePadding.y;
            const float previewHeight = card ? line * 2.7f : ImGui::GetFrameHeight();
            const float height = card ? previewHeight + 2.0f * line + 2.0f * padding : previewHeight;
            if (ImGui::Selectable("##asset-item", false, ImGuiSelectableFlags_AllowDoubleClick, {width, height}))
            {
                controller_.focusAsset(entry.path);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    if (type == AssetType::Directory)
                        enter = entry.path;
                    else if (entry.kind == Resource::AssetKind::Script && hasProject)
                        scriptToOpen = entry.path;
                }
            }
            const auto min = ImGui::GetItemRectMin();
            const auto max = ImGui::GetItemRectMax();
            if (focused && reveal)
                ImGui::SetScrollFromPosY((min.y + max.y) * 0.5f - ImGui::GetWindowPos().y, 0.5f);
            const bool hovered = ImGui::IsItemHovered();
            const bool visible = ImGui::IsItemVisible();
            AssetThumbnailPreview preview;
            if (visible)
            {
                auto* draw = ImGui::GetWindowDrawList();
                const auto fill = ImGui::GetColorU32(hovered ? EditorTheme::surfaceOverlayColor() :
                                                     (card ? EditorTheme::surfaceCardColor() : EditorTheme::surfacePanelColor()));
                draw->AddRectFilled(min, max, fill, style.FrameRounding);
                if (focused || ImGui::IsItemFocused())
                    draw->AddRect(min, max, ImGui::GetColorU32(EditorTheme::accentColor()), style.FrameRounding);
                draw->PushClipRect(min, max, true);
                preview = controller_.assetThumbnail(app, entry);
                const float previewSize = std::min(previewHeight, width);
                const ImVec2 previewMin{card ? (min.x + max.x - previewSize) * 0.5f : min.x + padding, min.y};
                if (preview.state == AssetThumbnailState::Ready)
                {
                    const auto extent = preview.extent;
                    const float scale = previewSize / std::max(extent.width, extent.height);
                    const ImVec2 inset{(previewSize - scale * extent.width) * 0.5f,
                                       (previewSize - scale * extent.height) * 0.5f};
                    draw->AddImage(static_cast<ImTextureID>(preview.textureId),
                                   {previewMin.x + inset.x, previewMin.y + inset.y},
                                   {previewMin.x + previewSize - inset.x, previewMin.y + previewSize - inset.y});
                }
                else
                {
                    const char* glyph = preview.state == AssetThumbnailState::Failed
                        ? EditorIcons::iconLabel(EditorIcons::WARNING, "!") : EditorIcons::iconLabel(*visual.icon, nullptr);
                    if (glyph)
                    {
                        const auto size = ImGui::CalcTextSize(glyph);
                        draw->AddText({previewMin.x + (previewSize - size.x) * 0.5f,
                                       previewMin.y + (previewHeight - size.y) * 0.5f},
                                      ImGui::GetColorU32(visual.color), glyph);
                    }
                }
                const auto badgeSize = ImGui::CalcTextSize(visual.label);
                const ImVec2 badgeMin{card ? min.x + padding : previewMin.x + previewHeight + padding,
                                      card ? min.y + padding : min.y + (height - line) * 0.5f};
                draw->AddRectFilled({badgeMin.x - padding * 0.4f, badgeMin.y},
                                    {badgeMin.x + badgeSize.x + padding * 0.4f, badgeMin.y + line},
                                    ImGui::GetColorU32(EditorTheme::surfaceCanvasColor()), line * 0.25f);
                draw->AddText(badgeMin, ImGui::GetColorU32(visual.color), visual.label);
                const ImVec2 title{card ? min.x + padding : badgeMin.x + badgeSize.x + 2.0f * padding,
                                   card ? min.y + previewHeight + padding : badgeMin.y};
                if (title.x < max.x - padding)
                    drawAssetName(entry.name, title, max.x - title.x - padding, card);
                draw->PopClipRect();
            }

            if ((type == AssetType::Model || type == AssetType::Hdri) && ImGui::BeginDragDropSource())
            {
                ImGui::SetDragDropPayload(type == AssetType::Model ? MODEL_ASSET_PAYLOAD : HDRI_ASSET_PAYLOAD,
                                          entry.path.data(), entry.path.size(), ImGuiCond_Once);
                EditorWidgets::badgePill(visual.label, visual.color);
                ImGui::SameLine();
                ImGui::TextUnformatted(entry.name.c_str());
                ImGui::EndDragDropSource();
            }
            else if (hovered && ImGui::BeginItemTooltip())
            {
                EditorWidgets::badgePill(visual.label, visual.color);
                ImGui::TextUnformatted(entry.path.c_str());
                if (type == AssetType::Texture && preview.state == AssetThumbnailState::Ready)
                {
                    const auto extent = preview.extent;
                    const float scale = ImGui::GetFontSize() * 6.0f / std::max(extent.width, extent.height);
                    ImGui::Image(static_cast<ImTextureID>(preview.textureId),
                                 {scale * extent.width, scale * extent.height});
                }
                if (preview.state == AssetThumbnailState::Failed)
                    ImGui::TextDisabled("Preview failed. Refresh or reload to retry.");
                ImGui::EndTooltip();
            }
            if (ImGui::BeginPopupContextItem("asset-actions"))
            {
                if (type == AssetType::Model)
                {
                    if (ImGui::MenuItem("Add to Scene"))
                        controller_.addModel(app, entry.path);
                    if (ImGui::MenuItem("Reload"))
                        controller_.reloadAsset(app, entry.path);
                }
                if (type == AssetType::Scene && ImGui::MenuItem("Open Scene"))
                    sceneToOpen = entry.path;
                if (type == AssetType::Hdri && ImGui::MenuItem("Apply as Environment"))
                    controller_.setEnvironmentPath(app, entry.path);
                if (entry.kind == Resource::AssetKind::Script)
                {
                    if (ImGui::MenuItem("Open Script", nullptr, false, hasProject))
                        scriptToOpen = entry.path;
                    if (ImGui::MenuItem("Reveal in Explorer", nullptr, false, hasProject))
                        scriptToReveal = entry.path;
                    if (ImGui::MenuItem("Check Syntax", nullptr, false, hasProject))
                        scriptToCheck = entry.path;
                    ImGui::Separator();
                    const auto selected = controller_.selectedEntities();
                    const auto singleEntity =
                        selected.size() == 1 ? app.scene().lookup(selected.front()) : std::nullopt;
                    const char* scriptLabel =
                        (singleEntity && singleEntity->script) ? "Replace Script" : "Attach Script";
                    if (ImGui::MenuItem(scriptLabel, nullptr, false, singleEntity.has_value()))
                    {
                        controller_.commitPanelTransactions(app);
                        controller_.operations().setEntityScript(app.scene(), app.clearColor(), singleEntity->id,
                                                                 entry.path);
                    }
                }
                if (ImGui::MenuItem("Copy Virtual Path"))
                    ImGui::SetClipboardText(entry.path.c_str());
                ImGui::EndPopup();
            }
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
            if (entry.kind == Resource::AssetKind::Script)
            {
                const auto selected = controller_.selectedEntities();
                const auto singleEntity = selected.size() == 1 ? app.scene().lookup(selected.front()) : std::nullopt;
                const char* scriptLabel = (singleEntity && singleEntity->script) ? "Replace Script" : "Attach Script";
                ImGui::BeginDisabled(!singleEntity.has_value());
                if (ImGui::Button(scriptLabel))
                {
                    controller_.commitPanelTransactions(app);
                    controller_.operations().setEntityScript(app.scene(), app.clearColor(), singleEntity->id,
                                                             entry.path);
                }
                ImGui::EndDisabled();
            }
        };
        const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                           ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        const auto actionsWidth =
            std::max(buttonWidth("Add") + buttonWidth("Reload") + style.ItemSpacing.x, buttonWidth("Replace Script"));
        if (visibleEntries.empty())
        {
            EditorWidgets::emptyState(EditorIcons::FOLDER, entries.empty() ? "Empty folder" : "No matching assets",
                                       entries.empty() ? "Import a model to get started." : "Adjust the search or asset type.");
        }
        else if (assetsGrid_)
        {
            const auto cardWidth = std::max(ImGui::GetFontSize() * 6.5f, actionsWidth + 2.0f * style.CellPadding.x);
            const auto columns = std::clamp(static_cast<int>(ImGui::GetContentRegionAvail().x / cardWidth), 1, 64);
            if (ImGui::BeginTable("##asset-grid", columns, ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchSame))
            {
                for (const auto* entry : visibleEntries)
                {
                    ImGui::TableNextColumn();
                    ImGui::PushID(entry->path.c_str());
                    drawAsset(*entry, true);
                    drawActions(*entry);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        else if (ImGui::BeginTable("##assets", 2, tableFlags))
        {
            ImGui::TableSetupColumn("Name / type", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, actionsWidth);
            if (ImGui::GetContentRegionAvail().y >= 2.0f * ImGui::GetFrameHeightWithSpacing())
                ImGui::TableHeadersRow();
            for (const auto* entry : visibleEntries)
            {
                ImGui::PushID(entry->path.c_str());
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                drawAsset(*entry, false);
                ImGui::TableNextColumn();
                drawActions(*entry);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (!enter.empty())
            controller_.browseDirectory(enter);
        if (!sceneToOpen.empty())
            controller_.requestOpenPath(app, Utils::Utf8::toUtf8String(app.assetSource().resolve(sceneToOpen)));
        if (!scriptToOpen.empty())
            controller_.openScript(app, scriptToOpen);
        if (!scriptToReveal.empty())
            controller_.revealScript(app, scriptToReveal);
        if (!scriptToCheck.empty())
            runScriptSyntaxCheck(app, scriptToCheck);
        ImGui::End();
    }
}  // namespace Incubator::Editor
