#include "app/editor/ui/editor_view.h"

#include <array>
#include <fmt/chrono.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <spdlog/details/os.h>

#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"

namespace Incubator::Editor
{
    namespace
    {
        struct ConsoleBadge
        {
            const char* label;
            const EditorIcons::Icon* icon;
            ImVec4 color;
        };

        constexpr std::array SEVERITIES{
            ConsoleBadge{"Info", &EditorIcons::FILE, EditorTheme::infoColor()},
            ConsoleBadge{"Warn", &EditorIcons::WARNING, EditorTheme::warningColor()},
            ConsoleBadge{"Error", &EditorIcons::ERROR, EditorTheme::errorColor()},
            ConsoleBadge{"Debug/Trace", &EditorIcons::TERMINAL, EditorTheme::mutedTextColor()},
        };
    }  // namespace

    void EditorView::consolePanel()
    {
        if (!consoleOpen_)
            return;
        if (!ImGui::Begin("Console", &consoleOpen_))
        {
            ImGui::End();
            return;
        }

        auto entries = logBuffer_.snapshot();
        std::array<size_t, SEVERITIES.size()> counts{};
        for (const auto& entry : entries)
            ++counts[static_cast<size_t>(consoleLevel(entry.level))];

        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        const auto& style = ImGui::GetStyle();
        for (size_t i = 0; i < SEVERITIES.size(); ++i)
        {
            const auto& badge = SEVERITIES[i];
            auto& enabled = consoleLevels_.enabled[i];
            const auto caption = fmt::format("{} {}###console-{}", EditorIcons::iconLabel(*badge.icon, badge.label),
                                             counts[i], i);
            const float width = ImGui::CalcTextSize(caption.c_str(), nullptr, true).x + 2.0f * style.FramePadding.x;
            if (i != 0 && ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right)
                ImGui::SameLine();
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Text, enabled ? badge.color : EditorTheme::mutedTextColor());
            ImGui::PushStyleColor(ImGuiCol_Button, enabled ? EditorTheme::accentMutedColor()
                                                         : EditorTheme::surfaceCardColor());
            if (ImGui::Button(caption.c_str()))
                enabled = !enabled;
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar();
            ImGui::SetItemTooltip("%s (%zu)", badge.label, counts[i]);
        }

        EditorWidgets::iconToggleButton("console-autoscroll", EditorIcons::COLLAPSE, "Auto-scroll",
                                        consoleAutoScroll_, "Auto-scroll");
        ImGui::SameLine();
        if (EditorWidgets::iconButton("console-clear", EditorIcons::DELETE, "Clear", "Clear logs"))
        {
            logBuffer_.clear();
            entries.clear();
            expandedConsoleEntry_ = 0;
        }
        if (right - ImGui::GetItemRectMax().x > ImGui::GetFontSize() * 8.0f)
            ImGui::SameLine();
        EditorWidgets::searchInput("console-filter", "Filter module or message...", consoleFilter_);
        ImGui::Separator();

        if (ImGui::BeginChild("##console-scroll"))
        {
            std::vector<const LogEntry*> filtered;
            for (const auto& entry : entries)
                if (consoleLevels_.matches(entry, consoleFilter_.data()))
                    filtered.push_back(&entry);
            if (filtered.empty())
                EditorWidgets::emptyState(EditorIcons::TERMINAL, entries.empty() ? "No logs" : "No matching logs",
                                           entries.empty() ? "Session messages appear here." : "Adjust the filters.");
            else if (ImGui::BeginTable("##console-entries", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
            {
                ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("00:00:00").x);
                ImGui::TableSetupColumn("Level", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
                for (const auto* entry : filtered)
                {
                    ImGui::PushID(std::to_string(entry->sequence).c_str());
                    ImGui::TableNextRow();
                    if (ImGui::TableSetColumnIndex(0))
                    {
                        const auto time = fmt::format("{:%H:%M:%S}", spdlog::details::os::localtime(
                            std::chrono::system_clock::to_time_t(entry->timestamp)));
                        ImGui::TextDisabled("%s", time.c_str());
                    }
                    if (ImGui::TableSetColumnIndex(1))
                    {
                        const auto& badge = SEVERITIES[static_cast<size_t>(consoleLevel(entry->level))];
                        if (const char* glyph = EditorIcons::iconLabel(*badge.icon, nullptr))
                        {
                            ImGui::TextColored(badge.color, "%s", glyph);
                            ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
                        }
                        ImGui::TextColored(badge.color, "%s", badge.label);
                    }
                    if (ImGui::TableSetColumnIndex(2))
                    {
                        if (ImGui::Selectable("##message", expandedConsoleEntry_ == entry->sequence))
                            expandedConsoleEntry_ = expandedConsoleEntry_ == entry->sequence ? 0 : entry->sequence;
                        if (ImGui::IsItemVisible())
                        {
                            const auto min = ImGui::GetItemRectMin();
                            const auto max = ImGui::GetItemRectMax();
                            const auto text = fmt::format("[{}] {}", entry->logger, entry->message);
                            const auto newline = text.find('\n');
                            const auto* end = newline == std::string::npos ? text.data() + text.size()
                                                                           : text.data() + newline;
                            ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), min, max, max.x, max.x,
                                                      text.data(), end, nullptr);
                        }
                        if (ImGui::BeginPopupContextItem("message-actions"))
                        {
                            if (ImGui::MenuItem("Copy Message"))
                                ImGui::SetClipboardText(entry->message.c_str());
                            ImGui::EndPopup();
                        }
                        if (expandedConsoleEntry_ == entry->sequence)
                            ImGui::TextWrapped("%s", entry->message.c_str());
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            const uint64_t sequence = entries.empty() ? 0 : entries.back().sequence;
            if (consoleAutoScroll_ && !filtered.empty() && sequence != lastConsoleSequence_)
            {
                ImGui::Dummy({0.0f, 1.0f});
                ImGui::SetScrollHereY(1.0f);
            }
            lastConsoleSequence_ = sequence;
        }
        ImGui::EndChild();
        ImGui::End();
    }
}  // namespace Incubator::Editor
