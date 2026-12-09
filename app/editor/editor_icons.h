#pragma once

#include <imgui.h>

namespace Incubator::Editor::EditorIcons
{
    /// @brief Lucide 私用区码点及其 UTF-8 表示，与随项目部署的字体对应。
    struct Icon
    {
        ImWchar codepoint;
        char text[4];

        explicit constexpr Icon(ImWchar code)
            : codepoint(code), text{char(0xE0 | (code >> 12)), char(0x80 | ((code >> 6) & 0x3F)),
                                    char(0x80 | (code & 0x3F)), '\0'}
        {}
    };

    inline constexpr Icon MOVE{0xE121}, ROTATE{0xE149}, SCALE{0xE2EC}, WORLD{0xE0E8}, BOX{0xE061},
        SNAP{0xE2B5}, EYE{0xE0BA}, EYE_OFF{0xE0BB}, FOLDER{0xE0D7}, IMAGE{0xE0F6}, SUN{0xE178},
        FILE{0xE0C0}, SEARCH{0xE151}, RESET{0xE148}, COPY{0xE09E}, DELETE{0xE18E}, WARNING{0xE193},
        ERROR{0xE077}, SUCCESS{0xE226}, CLOSE{0xE1B2}, SETTINGS{0xE154}, TERMINAL{0xE181},
        CAMERA{0xE064}, SAVE{0xE14D}, ADD{0xE13D}, PANEL{0xE435},
        EXPAND{0xE06F}, COLLAPSE{0xE06D};

    /// @brief 当前字体有该图标时返回图标，否则返回调用者提供的可读文本。
    inline const char* iconLabel(const Icon& icon, const char* fallback)
    {
        if (ImGui::GetCurrentContext())
            if (auto* font = ImGui::GetFont(); font && font->FindGlyphNoFallback(icon.codepoint))
                return icon.text;
        return fallback;
    }
}  // namespace Incubator::Editor::EditorIcons
