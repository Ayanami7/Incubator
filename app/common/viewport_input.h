#pragma once

#include <glm/vec2.hpp>

#include "runtime/platform/input/input_state.h"

namespace Incubator::App
{
    /// @brief 经过 UI 消费判定后的视口输入快照（不依赖 ImGui）。
    struct UiInput
    {
        Input::ButtonState rotate, pan;
        Input::PointerValue position, delta, scroll;
        bool focusPressed = false;
        bool captureMouse = false;
        bool captureKeyboard = false;
        Input::ButtonState select;
        float selectDragDistanceSquared = 0;
        bool keyShift = false;
        bool keyCtrl = false;
        bool keyW = false;
        bool keyA = false;
        bool keyS = false;
        bool keyD = false;

        /// @brief 将视口按键合成为世界 X、Z 方向的意图，相反方向相互抵消。
        glm::vec2 movement() const
        {
            if (captureKeyboard)
                return {};
            return {float(keyD) - float(keyA), float(keyS) - float(keyW)};
        }
    };

    /// @brief 当前场景图像在窗口逻辑坐标中的区域及交互状态。
    struct ViewportRegion
    {
        Input::PointerValue origin, size;
        bool hovered = false;
        bool focused = false;
    };

    /// @brief 将已消费的输入批次映射到场景图像；已有手势仍由控制器持有。
    /// @param input 原始输入快照。
    /// @param region 当前视口图像逻辑区域。
    /// @param keyboardBusy 文本输入框或弹出窗口是否占用键盘。
    /// @return 映射到视口坐标并附带鼠标/键盘捕获标记的输入快照。
    inline UiInput viewportInput(UiInput input, const ViewportRegion& region, bool keyboardBusy)
    {
        input.position.x -= region.origin.x;
        input.position.y -= region.origin.y;
        input.captureMouse = !region.hovered;
        input.captureKeyboard = !region.focused || keyboardBusy;
        if (input.captureKeyboard)
            input.keyW = input.keyA = input.keyS = input.keyD = false;
        if (!region.hovered)
            input.scroll = {};
        return input;
    }
}  // namespace Incubator::App
