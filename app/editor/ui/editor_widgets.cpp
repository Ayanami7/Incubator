#include "app/editor/ui/editor_widgets.h"

#include <algorithm>
#include <array>
#include <string>

#include "app/editor/ui/editor_theme.h"

namespace Incubator::Editor::EditorWidgets
{
    namespace
    {
        float buttonWidth(const char* text)
        {
            return std::max(ImGui::GetFrameHeight(),
                            ImGui::CalcTextSize(text).x + 2.0f * ImGui::GetStyle().FramePadding.x);
        }

        bool drawIconButton(const char* id, const EditorIcons::Icon& icon, const char* fallback, bool active,
                            const char* tooltip)
        {
            const char* text = EditorIcons::iconLabel(icon, fallback);
            const std::string label = std::string(text) + "###" + id;
            if (active)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::accentMutedColor());
                ImGui::PushStyleColor(ImGuiCol_Border, EditorTheme::accentColor());
            }
            const bool pressed = ImGui::Button(label.c_str(), {buttonWidth(text), 0.0f});
            if (active)
                ImGui::PopStyleColor(2);
            if (tooltip)
                ImGui::SetItemTooltip("%s", tooltip);
            return pressed;
        }

        void centeredText(const char* text, ImVec4 color)
        {
            const float available = ImGui::GetContentRegionAvail().x;
            const float width = ImGui::CalcTextSize(text).x;
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (available - width) * 0.5f));
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(color, "%s", text);
            ImGui::PopTextWrapPos();
        }
    }  // namespace

    bool vec3Control(const char* id, glm::vec3& value, const Vec3Options& options, const Vec3Callbacks& callbacks)
    {
        const std::array axes{"X", "Y", "Z"};
        constexpr std::array colors{EditorTheme::axisXColor(), EditorTheme::axisYColor(), EditorTheme::axisZColor()};
        const auto& style = ImGui::GetStyle();
        const float spacing = style.ItemSpacing.x;
        const float columnWidth = (ImGui::GetContentRegionAvail().x - 2.0f * spacing) / 3.0f;
        const float badgeWidth = std::max({ImGui::CalcTextSize("X").x, ImGui::CalcTextSize("Y").x,
                                           ImGui::CalcTextSize("Z").x}) + 2.0f * style.FramePadding.x;
        bool changed = false;
        ImGui::PushID(id);
        ImGui::BeginGroup();
        for (int axis = 0; axis < 3; ++axis)
        {
            if (axis != 0)
                ImGui::SameLine();
            ImGui::PushID(axis);
            ImGui::PushStyleColor(ImGuiCol_Text, colors[axis]);
            const bool reset = ImGui::Button(axes[axis], {badgeWidth, 0.0f});
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("Reset %s", axes[axis]);
            ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
            ImGui::SetNextItemWidth(std::max(1.0f, columnWidth - badgeWidth - style.ItemInnerSpacing.x));
            const bool edited = ImGui::DragFloat("", &value[axis], options.step, options.min, options.max,
                                                options.format, ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemActivated() && callbacks.begin)
                callbacks.begin();
            if (edited && callbacks.change)
                callbacks.change(value);
            if (ImGui::IsItemDeactivated() && callbacks.end)
                callbacks.end();
            if (reset && value[axis] != options.resetValue[axis])
            {
                if (callbacks.begin)
                    callbacks.begin();
                value[axis] = options.resetValue[axis];
                if (callbacks.change)
                    callbacks.change(value);
                if (callbacks.end)
                    callbacks.end();
                changed = true;
            }
            changed |= edited;
            ImGui::PopID();
        }
        ImGui::EndGroup();
        ImGui::PopID();
        return changed;
    }

    bool segmentedControl(const char* id, std::span<const Segment> segments, size_t& selected)
    {
        const auto& style = ImGui::GetStyle();
        bool changed = false;
        ImGui::BeginGroup();
        for (size_t index = 0; index < segments.size(); ++index)
        {
            if (index != 0)
                ImGui::SameLine(0.0f, 1.0f);
            const auto& segment = segments[index];
            if (!segment.id)
            {
                ImGui::PushID(id);
                ImGui::PushID(static_cast<int>(index));
            }
            const char* text = segment.icon ? EditorIcons::iconLabel(*segment.icon, segment.label) : segment.label;
            const ImVec2 textSize = ImGui::CalcTextSize(text);
            const float height = ImGui::GetFrameHeight();
            const float width = buttonWidth(text);
            if (ImGui::InvisibleButton(segment.id ? segment.id : "##segment", {width, height},
                                       ImGuiButtonFlags_EnableNav) && index != selected)
            {
                selected = index;
                changed = true;
            }
            const auto min = ImGui::GetItemRectMin();
            const auto max = ImGui::GetItemRectMax();
            ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
            if (segments.size() == 1)
                corners = ImDrawFlags_RoundCornersAll;
            else if (index == 0)
                corners = ImDrawFlags_RoundCornersLeft;
            else if (index + 1 == segments.size())
                corners = ImDrawFlags_RoundCornersRight;
            auto* draw = ImGui::GetWindowDrawList();
            const auto background = index == selected ? ImGui::GetColorU32(EditorTheme::accentMutedColor()) :
                ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
            draw->AddRectFilled(min, max, background, style.FrameRounding, corners);
            draw->AddText({min.x + (width - textSize.x) * 0.5f, min.y + (height - textSize.y) * 0.5f},
                          ImGui::GetColorU32(ImGuiCol_Text), text);
            if (ImGui::IsItemFocused())
                draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_NavCursor), style.FrameRounding, corners);
            ImGui::SetItemTooltip("%s", segment.tooltip ? segment.tooltip : segment.label);
            if (!segment.id)
            {
                ImGui::PopID();
                ImGui::PopID();
            }
        }
        ImGui::EndGroup();
        return changed;
    }

    float segmentedWidth(std::span<const Segment> segments)
    {
        float width = segments.empty() ? 0.0f : static_cast<float>(segments.size() - 1);
        for (const auto& segment : segments)
            width += segment.icon ? iconButtonWidth(*segment.icon, segment.label) : buttonWidth(segment.label);
        return width;
    }

    float iconButtonWidth(const EditorIcons::Icon& icon, const char* fallback)
    {
        return buttonWidth(EditorIcons::iconLabel(icon, fallback));
    }

    bool iconButton(const char* id, const EditorIcons::Icon& icon, const char* fallback, const char* tooltip)
    {
        return drawIconButton(id, icon, fallback, false, tooltip);
    }

    bool iconToggleButton(const char* id, const EditorIcons::Icon& icon, const char* fallback, bool& enabled,
                          const char* tooltip)
    {
        if (!drawIconButton(id, icon, fallback, enabled, tooltip))
            return false;
        enabled = !enabled;
        return true;
    }

    bool searchInput(const char* id, const char* hint, std::span<char> value)
    {
        if (value.empty())
            return false;
        ImGui::PushID(id);
        ImGui::BeginGroup();
        const char* glyph = EditorIcons::iconLabel(EditorIcons::SEARCH, nullptr);
        if (glyph)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(glyph);
            ImGui::SameLine();
        }
        const bool hasText = value.front() != '\0';
        const float clearWidth = std::max(ImGui::GetFrameHeight(),
            ImGui::CalcTextSize(EditorIcons::iconLabel(EditorIcons::CLOSE, "×")).x +
            2.0f * ImGui::GetStyle().FramePadding.x);
        const float reserve = hasText ? clearWidth + ImGui::GetStyle().ItemSpacing.x : 0.0f;
        ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - reserve));
        bool changed = ImGui::InputTextWithHint("##search", hint, value.data(), value.size());
        if (hasText)
        {
            ImGui::SameLine();
            if (iconButton("clear", EditorIcons::CLOSE, "×", "Clear search"))
            {
                value.front() = '\0';
                changed = true;
            }
        }
        ImGui::EndGroup();
        ImGui::PopID();
        return changed;
    }

    bool sectionHeader(const char* label, const EditorIcons::Icon* icon)
    {
        const char* glyph = icon ? EditorIcons::iconLabel(*icon, nullptr) : nullptr;
        std::string title = glyph ? std::string(glyph) + "  " + label : label;
        title += "###";
        title += label;
        ImGui::PushStyleColor(ImGuiCol_Header, EditorTheme::surfaceCardColor());
        const bool open = ImGui::CollapsingHeader(title.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        ImGui::PopStyleColor();
        if (open)
            ImGui::Separator();
        return open;
    }

    void badgePill(const char* text, ImVec4 color)
    {
        const auto padding = ImGui::GetStyle().FramePadding;
        const auto textSize = ImGui::CalcTextSize(text);
        const auto min = ImGui::GetCursorScreenPos();
        const ImVec2 size{textSize.x + 2.0f * padding.x, textSize.y + padding.y};
        auto background = color;
        background.w *= 0.18f;
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(min, {min.x + size.x, min.y + size.y}, ImGui::GetColorU32(background), size.y * 0.5f);
        draw->AddText({min.x + padding.x, min.y + padding.y * 0.5f}, ImGui::GetColorU32(color), text);
        ImGui::Dummy(size);
    }

    void emptyState(const EditorIcons::Icon& icon, const char* title, const char* description)
    {
        ImGui::Spacing();
        if (const char* glyph = EditorIcons::iconLabel(icon, nullptr))
            centeredText(glyph, EditorTheme::accentHoverColor());
        centeredText(title, ImGui::GetStyleColorVec4(ImGuiCol_Text));
        centeredText(description, EditorTheme::mutedTextColor());
        ImGui::Spacing();
    }
}  // namespace Incubator::Editor::EditorWidgets
