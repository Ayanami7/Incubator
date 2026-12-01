#pragma once

#include <cstdint>

namespace Incubator
{
    namespace Input
    {
        /// @brief 键盘按键码
        enum class KeyCode : uint16_t
        {
            Unknown = 0,

            // 字母键 A-Z
            A = 1,
            B = 2,
            C = 3,
            D = 4,
            E = 5,
            F = 6,
            G = 7,
            H = 8,
            I = 9,
            J = 10,
            K = 11,
            L = 12,
            M = 13,
            N = 14,
            O = 15,
            P = 16,
            Q = 17,
            R = 18,
            S = 19,
            T = 20,
            U = 21,
            V = 22,
            W = 23,
            X = 24,
            Y = 25,
            Z = 26,

            // 数字键 0-9
            Num0 = 27,
            Num1 = 28,
            Num2 = 29,
            Num3 = 30,
            Num4 = 31,
            Num5 = 32,
            Num6 = 33,
            Num7 = 34,
            Num8 = 35,
            Num9 = 36,

            // 功能键 F1-F25
            F1 = 37,
            F2 = 38,
            F3 = 39,
            F4 = 40,
            F5 = 41,
            F6 = 42,
            F7 = 43,
            F8 = 44,
            F9 = 45,
            F10 = 46,
            F11 = 47,
            F12 = 48,
            F13 = 49,
            F14 = 50,
            F15 = 51,
            F16 = 52,
            F17 = 53,
            F18 = 54,
            F19 = 55,
            F20 = 56,
            F21 = 57,
            F22 = 58,
            F23 = 59,
            F24 = 60,
            F25 = 61,

            // 方向键与导航键
            Up = 62,
            Down = 63,
            Left = 64,
            Right = 65,
            PageUp = 66,
            PageDown = 67,
            Home = 68,
            End = 69,
            Insert = 70,
            Delete = 71,

            // 操作键
            Space = 72,
            Enter = 73,
            Escape = 74,
            Tab = 75,
            Backspace = 76,
            CapsLock = 77,

            // 符号键
            Apostrophe = 78,   ///< '
            Comma = 79,        ///< ,
            Minus = 80,        ///< -
            Period = 81,       ///< .
            Slash = 82,        ///< /
            Semicolon = 83,    ///< ;
            Equal = 84,        ///< =
            LeftBracket = 85,  ///< [
            RightBracket = 86, ///< ]
            Backslash = 87,    ///< 反斜杠
            GraveAccent = 88,  ///< 重音符

            // 修饰键
            LeftShift = 89,
            RightShift = 90,
            LeftControl = 91,
            RightControl = 92,
            LeftAlt = 93,
            RightAlt = 94,
            LeftSuper = 95,
            RightSuper = 96,

            // 数字小键盘按键
            Kp0 = 97,
            Kp1 = 98,
            Kp2 = 99,
            Kp3 = 100,
            Kp4 = 101,
            Kp5 = 102,
            Kp6 = 103,
            Kp7 = 104,
            Kp8 = 105,
            Kp9 = 106,
            KpDecimal = 107,
            KpDivide = 108,
            KpMultiply = 109,
            KpSubtract = 110,
            KpAdd = 111,
            KpEnter = 112,
            KpEqual = 113,

            // 锁定键与系统键
            ScrollLock = 114,
            NumLock = 115,
            PrintScreen = 116,
            Pause = 117,
            Menu = 118,
            World1 = 119,
            World2 = 120
        };

        /// @brief 鼠标按键标识。
        enum class MouseButton : uint8_t
        {
            Unknown = 0,
            Left = 1,    ///< 左键。
            Right = 2,   ///< 右键。
            Middle = 3,  ///< 中键。
            X1 = 4,      ///< 侧键 1（后退）。
            X2 = 5       ///< 侧键 2（前进）。
        };

        /// @brief 按键状态
        enum class KeyState : uint8_t
        {
            Release = 0,
            Press = 1,
            Repeat = 2
        };

        /// @brief 将 GLFW 按键码转换为引擎统一的 KeyCode
        /// @param glfwKey GLFW 按键码（GLFW_KEY_* 常量）
        /// @return 对应的 KeyCode，未知按键返回 KeyCode::Unknown
        KeyCode fromGlfwKey(int glfwKey);

        /// @brief 将 GLFW 鼠标按键码转换为引擎统一的 MouseButton
        /// @param glfwButton GLFW 鼠标按键码（GLFW_MOUSE_BUTTON_* 常量）
        /// @return 对应的 MouseButton，未知按键返回 MouseButton::Unknown
        MouseButton fromGlfwMouseButton(int glfwButton);

        /// @brief 将 GLFW 动作常量转换为引擎统一的 KeyState
        /// @param glfwAction GLFW 动作值（GLFW_RELEASE / GLFW_PRESS / GLFW_REPEAT）
        /// @return 对应的 KeyState
        KeyState fromGlfwAction(int glfwAction);
    }  // namespace Input
}  // namespace Incubator
