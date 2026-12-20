#include "app/editor/ui/editor_view.h"

#include <algorithm>
#include <fmt/format.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"

namespace Incubator::Editor
{
    namespace
    {
        struct NoticeAppearance
        {
            const EditorIcons::Icon* icon;
            const char* label;
            ImVec4 color;
        };

        NoticeAppearance noticeAppearance(NoticeLevel level)
        {
            switch (level)
            {
                case NoticeLevel::Success: return {&EditorIcons::SUCCESS, "Success", EditorTheme::successColor()};
                case NoticeLevel::Warning: return {&EditorIcons::WARNING, "Warning", EditorTheme::warningColor()};
                case NoticeLevel::Error: return {&EditorIcons::ERROR, "Error", EditorTheme::errorColor()};
                case NoticeLevel::Info: return {&EditorIcons::FILE, "Info", EditorTheme::infoColor()};
            }
            return {&EditorIcons::FILE, "Info", EditorTheme::infoColor()};
        }
    }  // namespace

    void EditorView::drawToasts(EditorApp& app)
    {
        const auto entries = toasts_.entries();
        if (entries.empty())
            return;
        const auto& region = app.viewportRegion();
        const auto* viewport = ImGui::GetMainViewport();
        const float font = ImGui::GetFontSize();
        const bool anchorToScene = region.size.x >= font * 8.0 && region.size.y >= font * 4.0;
        const ImVec2 origin = anchorToScene ? ImVec2(float(region.origin.x), float(region.origin.y)) : viewport->WorkPos;
        const ImVec2 size = anchorToScene ? ImVec2(float(region.size.x), float(region.size.y)) : viewport->WorkSize;
        const float gap = font * 0.45f;
        const float width = std::min(size.x - 2.0f * gap, 18.0f * font);
        if (width <= 0.0f)
            return;
        const float right = origin.x + size.x - gap;
        float bottom = origin.y + size.y - gap;
        std::optional<uint64_t> dismiss;
        const auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                           ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav |
                           ImGuiWindowFlags_NoScrollWithMouse;
        for (auto it = entries.rbegin(); it != entries.rend(); ++it)
        {
            const auto& toast = *it;
            const auto style = noticeAppearance(toast.level);
            const float closeWidth = EditorWidgets::iconButtonWidth(EditorIcons::CLOSE, "×");
            const float textWidth = std::max(1.0f, width - closeWidth - 4.0f * gap);
            const float textHeight = ImGui::CalcTextSize(toast.message.c_str(), nullptr, false, textWidth).y;
            const float height = 2.0f * gap + std::max(ImGui::GetFrameHeight(),
                                                      std::min(textHeight + font + gap, font * 4.4f));
            if (bottom - height < origin.y)
                break;
            ImGui::SetNextWindowPos({right, bottom}, ImGuiCond_Always, {1.0f, 1.0f});
            ImGui::SetNextWindowSize({width, height}, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * toast.opacity());
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {gap, gap});
            ImGui::PushStyleColor(ImGuiCol_WindowBg, EditorTheme::surfaceOverlayColor());
            const auto id = fmt::format("##editor-toast-{}", toast.id);
            if (ImGui::Begin(id.c_str(), nullptr, flags))
            {
                const auto pos = ImGui::GetWindowPos();
                ImGui::GetWindowDrawList()->AddRectFilled({pos.x + 2.0f, pos.y + gap},
                                                         {pos.x + 5.0f, pos.y + height - gap},
                                                         ImGui::GetColorU32(style.color), 1.5f);
                ImGui::BeginGroup();
                if (const auto* glyph = EditorIcons::iconLabel(*style.icon, nullptr))
                {
                    ImGui::TextColored(style.color, "%s", glyph);
                    ImGui::SameLine();
                }
                ImGui::TextColored(style.color, "%s", style.label);
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
                ImGui::TextUnformatted(toast.message.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndGroup();
                ImGui::SameLine(width - closeWidth - gap);
                if (EditorWidgets::iconButton("toast-close", EditorIcons::CLOSE, "×", "Dismiss notification"))
                    dismiss = toast.id;
                if (!dismiss && (toast.level == NoticeLevel::Error || toast.level == NoticeLevel::Warning) &&
                    !ImGui::IsItemHovered() && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    focusViewport_.clearOnManualPanelChange();
                    consoleOpen_ = true;
                    requestedPanelFocus_ = "Console";
                    dismiss = toast.id;
                }
            }
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(2);
            bottom -= height + gap;
        }
        if (dismiss)
            toasts_.dismiss(*dismiss);
    }

    void EditorView::statusBar(EditorApp&)
    {
        const auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;
        const auto& style = ImGui::GetStyle();
        const float height = ImGui::GetFrameHeight();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.FramePadding);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, EditorTheme::surfacePanelColor());
        if (ImGui::BeginViewportSideBar("##status", ImGui::GetMainViewport(), ImGuiDir_Down,
                                      height + style.FramePadding.y * 2.0f, flags))
        {
            const auto path = controller_.scenePath();
            const auto selected = controller_.selectedEntities().size();
            const auto metrics = fmt::format("{} selected   {}   Snap {}", selected,
                controller_.gizmoSpace() == GizmoSpace::World ? "World" : "Local",
                controller_.snapSettings().enabled ? "on" : "off");
            constexpr auto COMMAND_HINT = "Ctrl+K";
            const float hintWidth = ImGui::CalcTextSize(COMMAND_HINT).x + 2.0f * style.FramePadding.x;
            const float metricsWidth = ImGui::CalcTextSize(metrics.c_str()).x + style.ItemSpacing.x;
            const float width = ImGui::GetContentRegionAvail().x;
            const bool showMetrics = width >= hintWidth + metricsWidth + ImGui::GetFontSize() * 9.0f;
            const float leftWidth = std::max(1.0f, width - hintWidth - style.ItemSpacing.x -
                                                   (showMetrics ? metricsWidth : 0.0f));
            const auto pos = ImGui::GetCursorScreenPos();
            ImGui::Dummy({leftWidth, height});
            if (ImGui::BeginItemTooltip())
            {
                ImGui::TextUnformatted(path.empty() ? "(unsaved)" : path.data());
                if (!controller_.message().empty())
                    ImGui::TextWrapped("%s", controller_.message().c_str());
                ImGui::EndTooltip();
            }
            auto* draw = ImGui::GetWindowDrawList();
            const float font = ImGui::GetFontSize();
            const float y = pos.y + (height - font) * 0.5f;
            const auto* glyph = EditorIcons::iconLabel(EditorIcons::FILE, nullptr);
            float x = pos.x;
            if (glyph)
            {
                draw->AddText({x, y}, ImGui::GetColorU32(EditorTheme::accentHoverColor()), glyph);
                x += ImGui::CalcTextSize(glyph).x + style.ItemInnerSpacing.x;
            }
            if (controller_.isDirty())
            {
                draw->AddCircleFilled({x + font * 0.2f, y + font * 0.5f}, font * 0.15f,
                                     ImGui::GetColorU32(EditorTheme::warningColor()));
                x += font * 0.5f + style.ItemInnerSpacing.x;
            }
            const auto file = path.empty() ? std::string_view("Untitled") : path;
            const float right = pos.x + leftWidth;
            const float fileRight = controller_.message().empty() ? right : std::min(right, x + leftWidth * 0.52f);
            if (fileRight > x)
                ImGui::RenderTextEllipsis(draw, {x, y}, {fileRight, pos.y + height}, fileRight, fileRight,
                                          file.data(), file.data() + file.size(), nullptr);
            x = std::min(fileRight, x + ImGui::CalcTextSize(file.data(), file.data() + file.size()).x) +
                style.ItemSpacing.x * 1.5f;
            if (right > x && !controller_.message().empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, controller_.messageError() ? EditorTheme::errorColor()
                                                                              : EditorTheme::mutedTextColor());
                const auto& message = controller_.message();
                ImGui::RenderTextEllipsis(draw, {x, y}, {right, pos.y + height}, right, right,
                                          message.data(), message.data() + message.size(), nullptr);
                ImGui::PopStyleColor();
            }
            ImGui::SameLine();
            if (showMetrics)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(EditorTheme::mutedTextColor(), "%s", metrics.c_str());
                ImGui::SameLine();
            }
            if (ImGui::Button("Ctrl+K###status-command-palette"))
                paletteRequested_ = true;
            ImGui::SetItemTooltip("Open Command Palette");
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }
}  // namespace Incubator::Editor
