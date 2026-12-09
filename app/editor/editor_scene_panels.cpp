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
