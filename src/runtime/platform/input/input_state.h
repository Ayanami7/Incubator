#pragma once

#include <array>
#include <cstddef>

#include "runtime/platform/input/input.h"

namespace Incubator::Input
{
    /// @brief 单个按键或鼠标按钮的当前帧状态。
    struct ButtonState
    {
        bool down = false;      ///< 本帧结束时仍处于按下状态。
        bool pressed = false;   ///< 本帧发生过按下动作。
        bool released = false;  ///< 本帧发生过释放动作。
    };

    /// @brief 二维指针坐标或增量（逻辑像素）。
    struct PointerValue
    {
        double x = 0;
        double y = 0;
        bool operator==(const PointerValue&) const = default;
    };

    /// @brief 保存一帧内累计的原始输入状态。
    /// @note 事件累计不依赖 GLFW 轮询，也不受 UI 消费影响。
    class InputState
    {
    public:
        /// @brief 开启新帧并重置 pressed/released/delta/scroll 等瞬态字段。
        void beginFrame() noexcept;
        /// @brief 记录一次键盘按键事件。
        void onKey(KeyCode key, KeyState action) noexcept;
        /// @brief 记录一次鼠标按钮事件。
        void onMouseButton(MouseButton button, KeyState action) noexcept;
        /// @brief 更新光标逻辑坐标并累计帧内位移增量。
        void onMousePosition(double x, double y) noexcept;
        /// @brief 累计鼠标滚轮增量。
        void onScroll(double x, double y) noexcept;
        /// @brief 更新窗口焦点状态并在失焦时置位 focusLost 标志。
        void onFocus(bool focused) noexcept;

        /// @brief 查询指定键盘按键状态。
        ButtonState key(KeyCode key) const noexcept;
        /// @brief 查询指定鼠标按钮状态。
        ButtonState mouseButton(MouseButton button) const noexcept;
        /// @brief 获取当前光标位置（窗口客户区逻辑坐标）。
        PointerValue mousePosition() const noexcept
        {
            return position_;
        }
        /// @brief 获取本帧累计的光标位移增量。
        PointerValue mouseDelta() const noexcept
        {
            return delta_;
        }
        /// @brief 获取本帧累计的滚轮增量。
        PointerValue scroll() const noexcept
        {
            return scroll_;
        }
        /// @brief 查询窗口当前是否拥有输入焦点。
        bool focused() const noexcept
        {
            return focused_;
        }
        /// @brief 查询本轮输入中是否发生过焦点丢失。
        /// @return 本轮发生过焦点丢失时返回 true，即使焦点随后恢复也不清除此标记。
        bool focusLost() const noexcept
        {
            return focusLost_;
        }

    private:
        std::array<ButtonState, static_cast<std::size_t>(KeyCode::World2) + 1> keys_{};
        std::array<ButtonState, static_cast<std::size_t>(MouseButton::X2) + 1> buttons_{};
        PointerValue position_;
        PointerValue delta_;
        PointerValue scroll_;
        bool focused_ = true;
        bool focusLost_ = false;
        bool positioned_ = false;
    };
}  // namespace Incubator::Input
