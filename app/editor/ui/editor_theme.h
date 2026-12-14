#pragma once

#include <imgui.h>

namespace Incubator::Editor
{
    /// @brief 编辑器现代工作室深色主题语义色板与样式应用入口。
    namespace EditorTheme
    {
        /// @brief 将 8 位通道值归一化为 ImGui 使用的 RGBA 颜色。
        constexpr ImVec4 rgba(unsigned char r, unsigned char g, unsigned char b, unsigned char a = 255) noexcept
        {
            return ImVec4(static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f,
                          static_cast<float>(b) / 255.0f, static_cast<float>(a) / 255.0f);
        }

        /// @brief 错误提示语义色（#F26B63）。
        constexpr ImVec4 errorColor() noexcept
        {
            return rgba(0xF2, 0x6B, 0x63);
        }

        /// @brief 次要/禁用文本语义色（#8C95A4）。
        constexpr ImVec4 mutedTextColor() noexcept
        {
            return rgba(0x8C, 0x95, 0xA4);
        }

        /// @brief 主强调色（#3B78D8，柔和工业蓝）。
        constexpr ImVec4 accentColor() noexcept
        {
            return rgba(0x3B, 0x78, 0xD8);
        }

        /// @brief 深色工作区的基础圆角和控件间距，按 DPI 统一缩放。
        inline constexpr float PANEL_ROUNDING = 6.0f;
        inline constexpr float CONTROL_ROUNDING = 4.0f;
        inline constexpr float CONTROL_SPACING = 8.0f;

        /// @brief 工作区的四层表面颜色。
        constexpr ImVec4 surfaceCanvasColor() noexcept { return rgba(0x15, 0x18, 0x1E); }
        constexpr ImVec4 surfacePanelColor() noexcept { return rgba(0x1D, 0x22, 0x2A); }
        constexpr ImVec4 surfaceCardColor() noexcept { return rgba(0x27, 0x2E, 0x38); }
        constexpr ImVec4 surfaceOverlayColor() noexcept { return rgba(0x2D, 0x35, 0x41); }

        /// @brief 强调交互与反馈状态的语义颜色。
        constexpr ImVec4 accentHoverColor() noexcept { return rgba(0x68, 0xAA, 0xF8); }
        constexpr ImVec4 accentMutedColor() noexcept { return rgba(0x2B, 0x45, 0x68); }
        constexpr ImVec4 successColor() noexcept { return rgba(0x69, 0xCA, 0x86); }
        constexpr ImVec4 warningColor() noexcept { return rgba(0xEF, 0xB8, 0x64); }
        constexpr ImVec4 infoColor() noexcept { return rgba(0x91, 0xB7, 0xE3); }

        /// @brief X 轴标识色（#E64646）。
        constexpr ImVec4 axisXColor() noexcept
        {
            return rgba(0xE6, 0x46, 0x46);
        }

        /// @brief Y 轴标识色（#46D25A）。
        constexpr ImVec4 axisYColor() noexcept
        {
            return rgba(0x46, 0xD2, 0x5A);
        }

        /// @brief Z 轴标识色（#468CF5）。
        constexpr ImVec4 axisZColor() noexcept
        {
            return rgba(0x46, 0x8C, 0xF5);
        }

        /// @brief 资产目录徽章色（琥珀色）。
        constexpr ImVec4 badgeDirColor() noexcept
        {
            return rgba(0xE5, 0xA9, 0x4B);
        }

        /// @brief 资产模型徽章色（蓝色）。
        constexpr ImVec4 badgeModelColor() noexcept
        {
            return rgba(0x5E, 0x9E, 0xF2);
        }

        /// @brief 资产纹理徽章色（绿色）。
        constexpr ImVec4 badgeTextureColor() noexcept
        {
            return rgba(0x5C, 0xC8, 0x7B);
        }

        /// @brief 将现代工作室深色主题应用到当前 ImGui 上下文。
        void applyEditorTheme();
    }  // namespace EditorTheme
}  // namespace Incubator::Editor
