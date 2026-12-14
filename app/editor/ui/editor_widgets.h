#pragma once

#include <functional>
#include <span>

#include <glm/vec3.hpp>

#include "app/editor/ui/editor_icons.h"

namespace Incubator::Editor::EditorWidgets
{
    /// @brief 三轴数值编辑的步长、格式与逐轴重置值。
    struct Vec3Options
    {
        float step = 0.05f;
        const char* format = "%.3f";
        glm::vec3 resetValue{0.0f};
        float min = 0.0f;
        float max = 0.0f;
    };

    /// @brief 将一次拖动或单轴重置作为一组编辑交给调用方。
    struct Vec3Callbacks
    {
        std::function<void()> begin;
        std::function<void(const glm::vec3&)> change;
        std::function<void()> end;
    };

    /// @brief 绘制等宽三轴数值输入，轴标按钮可重置对应分量。
    bool vec3Control(const char* id, glm::vec3& value, const Vec3Options& options = {},
                     const Vec3Callbacks& callbacks = {});

    /// @brief 分段按钮的可读标签、可选图标和悬停提示。
    struct Segment
    {
        const char* label;
        const EditorIcons::Icon* icon = nullptr;
        const char* tooltip = nullptr;
        const char* id = nullptr;  ///< 显式提供时使用调用者的控件 ID。
    };

    /// @brief 绘制互斥按钮组并在点击后更新选中的索引。
    bool segmentedControl(const char* id, std::span<const Segment> segments, size_t& selected);
    /// @brief 计算分段组在当前字体与样式下的宽度。
    float segmentedWidth(std::span<const Segment> segments);

    /// @brief 绘制统一尺寸的图标按钮，缺少图标时显示备用文字。
    bool iconButton(const char* id, const EditorIcons::Icon& icon, const char* fallback, const char* tooltip = nullptr);
    /// @brief 计算图标按钮在当前图标或文字回退下的宽度。
    float iconButtonWidth(const EditorIcons::Icon& icon, const char* fallback);

    /// @brief 绘制带选中反馈的图标按钮，点击后切换值。
    bool iconToggleButton(const char* id, const EditorIcons::Icon& icon, const char* fallback, bool& enabled,
                          const char* tooltip = nullptr);

    /// @brief 编辑以空字符结尾的搜索缓冲区，并提供一键清空。
    bool searchInput(const char* id, const char* hint, std::span<char> value);

    /// @brief 绘制卡片风格的分组标题，并返回当前展开状态。
    bool sectionHeader(const char* label, const EditorIcons::Icon* icon = nullptr);

    /// @brief 以语义色绘制紧凑状态徽章。
    void badgePill(const char* text, ImVec4 color);

    /// @brief 在可用宽度内居中绘制带辅助文案的空状态。
    void emptyState(const EditorIcons::Icon& icon, const char* title, const char* description);
}  // namespace Incubator::Editor::EditorWidgets
