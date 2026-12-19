#include "app/editor/ui/editor_widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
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

    glm::vec2 directionToPadCoord(const glm::vec3& direction) noexcept
    {
        const float len = glm::length(direction);
        if (!std::isfinite(len) || len <= 1e-6f)
            return {0.0f, 0.0f};
        const glm::vec3 d = direction / len;
        const float yaw = std::atan2(d.x, -d.z);
        const float pitchDeg = std::clamp(glm::degrees(std::asin(std::clamp(d.y, -1.0f, 1.0f))), -89.0f, 89.0f);
        const float r = std::clamp((pitchDeg + 89.0f) / 178.0f, 0.0f, 1.0f);
        return {r * std::sin(yaw), -r * std::cos(yaw)};
    }

    glm::vec3 padCoordToDirection(glm::vec2 pad) noexcept
    {
        if (!std::isfinite(pad.x) || !std::isfinite(pad.y))
            return {0.0f, -1.0f, 0.0f};
        const float len = glm::length(pad);
        const float r = std::clamp(len, 0.0f, 1.0f);
        const float yaw = r > 1e-5f ? std::atan2(pad.x, -pad.y) : 0.0f;
        const float pitch = glm::radians(r * 178.0f - 89.0f);
        const float cosPitch = std::cos(pitch);
        const glm::vec3 dir(cosPitch * std::sin(yaw), std::sin(pitch), -cosPitch * std::cos(yaw));
        return glm::normalize(dir);
    }

    bool dragFloat(const char* label, float* value, float speed, float min, float max, const char* format,
                   ImGuiSliderFlags flags)
    {
        // ImGui 默认按住 Shift 会将拖拽加速 10x，此处屏蔽内置加速以确保按住 Shift 精确降速为 0.1x。
        const ImGuiSliderFlags effectiveFlags = flags | ImGuiSliderFlags_NoSpeedTweaks;
        const float effectiveSpeed = ImGui::GetIO().KeyShift ? speed * 0.1f : speed;
        return ImGui::DragFloat(label, value, effectiveSpeed, min, max, format, effectiveFlags);
    }

    DirectionPadResult directionPad(const char* id, glm::vec3& direction, float radius)
    {
        DirectionPadResult result;
        if (!std::isfinite(radius) || radius < 16.0f)
            radius = 38.0f;
        const float diameter = radius * 2.0f;
        ImGui::PushID(id);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##pad", {diameter, diameter});
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        result.active = active;

        const ImVec2 center(min.x + radius, min.y + radius);
        if (active)
        {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const glm::vec2 raw((mouse.x - center.x) / radius, (mouse.y - center.y) / radius);
            const glm::vec3 updated = padCoordToDirection(raw);
            if (glm::distance(updated, direction) > 1e-5f)
            {
                direction = updated;
                result.changed = true;
            }
        }

        const glm::vec2 pad = directionToPadCoord(direction);
        const ImVec2 dot(center.x + pad.x * (radius - 4.0f), center.y + pad.y * (radius - 4.0f));
        auto* draw = ImGui::GetWindowDrawList();
        const ImU32 bgColor = ImGui::GetColorU32(active ? EditorTheme::surfacePanelColor()
                                                        : EditorTheme::surfaceCardColor());
        const ImU32 borderColor = ImGui::GetColorU32((hovered || active) ? EditorTheme::accentHoverColor()
                                                                         : EditorTheme::mutedTextColor());
        const ImU32 gridColor = IM_COL32(180, 190, 205, 64);

        draw->AddCircleFilled(center, radius, bgColor, 32);
        draw->AddCircle(center, radius * 0.5f, gridColor, 28, 1.0f);
        draw->AddLine({center.x - radius, center.y}, {center.x + radius, center.y}, gridColor, 1.0f);
        draw->AddLine({center.x, center.y - radius}, {center.x, center.y + radius}, gridColor, 1.0f);
        draw->AddCircle(center, radius, borderColor, 32, (hovered || active) ? 1.5f : 1.0f);
        draw->AddLine(center, dot, ImGui::GetColorU32(EditorTheme::warningColor()), 1.5f);
        draw->AddCircleFilled(dot, 4.5f, ImGui::GetColorU32(EditorTheme::warningColor()), 14);
        draw->AddCircle(dot, 4.5f, IM_COL32(20, 24, 30, 220), 14, 1.0f);

        if (hovered || active)
        {
            const float len = glm::length(direction);
            const glm::vec3 d = len > 1e-6f ? direction / len : glm::vec3(0.0f, -1.0f, 0.0f);
            const float yawDeg = glm::degrees(std::atan2(d.x, -d.z));
            const float pitchDeg = glm::degrees(std::asin(std::clamp(d.y, -1.0f, 1.0f)));
            ImGui::SetItemTooltip("Yaw %.0f deg, Pitch %.0f deg", yawDeg, pitchDeg);
        }
        ImGui::PopID();
        return result;
    }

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
            const bool edited = dragFloat("", &value[axis], options.step, options.min, options.max, options.format,
                                          ImGuiSliderFlags_AlwaysClamp);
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
