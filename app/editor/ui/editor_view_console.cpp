#include "app/editor/ui/editor_view.h"

#include <array>
#include <fmt/chrono.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <spdlog/details/os.h>

#include "app/editor/assets/editor_script_navigation.h"
#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"
#include "runtime/core/error/error.h"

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

    void EditorView::clearScriptDiagnostic() noexcept
    {
        lastScriptDiagnostic_.reset();
    }

    void EditorView::syncScriptDiagnosticDocument() noexcept
    {
        const uint64_t generation = controller_.documentGeneration();
        if (generation != lastObservedDocumentGeneration_)
        {
            lastObservedDocumentGeneration_ = generation;
            lastScriptDiagnostic_.reset();
        }
    }

    void EditorView::runScriptSyntaxCheck(EditorApp& app, std::string_view virtualPath)
    {
        clearScriptDiagnostic();
        const auto result = controller_.checkScriptSyntax(app, virtualPath);
        if (!result.ok)
        {
            lastScriptDiagnostic_ = ScriptDiagnosticBanner{"Syntax Check", result.virtualPath, result.line,
                                                           result.error, controller_.projectRoot()};
        }
    }

    void EditorView::consolePanel(EditorApp& app)
    {
        syncScriptDiagnosticDocument();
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
        {
            const std::string scriptLabel = "Script###console-filter-script";
            const float width = ImGui::CalcTextSize(scriptLabel.c_str(), nullptr, true).x + 2.0f * style.FramePadding.x;
            if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right)
                ImGui::SameLine();
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Text, consoleLevels_.scriptOnly ? EditorTheme::infoColor()
                                                                           : EditorTheme::mutedTextColor());
            ImGui::PushStyleColor(ImGuiCol_Button, consoleLevels_.scriptOnly ? EditorTheme::accentMutedColor()
                                                                             : EditorTheme::surfaceCardColor());
            if (ImGui::Button(scriptLabel.c_str()))
                consoleLevels_.scriptOnly = !consoleLevels_.scriptOnly;
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar();
            ImGui::SetItemTooltip("Show Script logger entries only");
        }

        EditorWidgets::iconToggleButton("console-autoscroll", EditorIcons::COLLAPSE, "Auto-scroll",
                                        consoleAutoScroll_, "Auto-scroll");
        ImGui::SameLine();
        if (EditorWidgets::iconButton("console-clear", EditorIcons::DELETE, "Clear", "Clear logs"))
        {
            logBuffer_.clear();
            entries.clear();
            expandedConsoleEntry_ = 0;
            clearScriptDiagnostic();
        }
        if (right - ImGui::GetItemRectMax().x > ImGui::GetFontSize() * 8.0f)
            ImGui::SameLine();
        EditorWidgets::searchInput("console-filter", "Filter module or message...", consoleFilter_);
        if (lastScriptDiagnostic_ && lastScriptDiagnostic_->projectRoot != controller_.projectRoot())
            clearScriptDiagnostic();
        if (lastScriptDiagnostic_)
        {
            auto& diag = *lastScriptDiagnostic_;
            // 仅在首次展示、低频间隔（1s）或点击打开后重查文件存在性，避免稳态帧每帧同步磁盘 I/O。
            const double now = ImGui::GetTime();
            if (diag.lastFileCheckTime < 0.0 || (now - diag.lastFileCheckTime) >= 1.0)
            {
                diag.lastFileCheckTime = now;
                diag.fileExists = false;
                if (controller_.projectRoot().has_value())
                {
                    try
                    {
                        (void)resolveExistingProjectScript(app.assetSource(), diag.virtualPath);
                        diag.fileExists = true;
                    }
                    catch (const Error::Exception&)
                    {
                        diag.fileExists = false;
                    }
                }
            }
            const bool fileExists = diag.fileExists;
            const std::string targetLabel = diag.line && *diag.line > 0
                                                ? fmt::format("{}:{}", diag.virtualPath, *diag.line)
                                                : diag.virtualPath;
            ImGui::PushStyleColor(ImGuiCol_ChildBg, EditorTheme::surfaceCardColor());
            if (ImGui::BeginChild("##console-script-diagnostic", {0.0f, 0.0f},
                                  ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
            {
                ImGui::TextColored(EditorTheme::errorColor(), "[%s] %s", diag.source.c_str(), targetLabel.c_str());
                ImGui::SameLine();
                ImGui::BeginDisabled(!fileExists);
                if (ImGui::SmallButton("Open Script##console-open-script"))
                {
                    if (!controller_.openScript(app, diag.virtualPath, diag.line))
                        diag.lastFileCheckTime = -1.0;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("Copy Path##console-copy-script-path"))
                    ImGui::SetClipboardText(diag.virtualPath.c_str());
                if (!fileExists)
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(missing)");
                }
                if (!diag.error.empty())
                    ImGui::TextWrapped("%s", diag.error.c_str());
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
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
