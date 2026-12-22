#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include "viewport_input.h"

namespace Incubator::App
{
    /// @brief 从 ImGui 读取 UI 消费后的输入批次。
    /// @note 原始输入仅用于取消或重新启用交互。
    class UiInputAdapter
    {
    public:
        /// @brief 暂停向视口输出交互输入，直到原始按键与 ImGui 事件队列均已排空。
        void cancel()
        {
            suspended_ = true;
            forward_ = left_ = back_ = right_ = false;
        }

        /// @brief 采样当前帧经 ImGui 消费判定后的输入状态。
        /// @param raw 平台层提供的当前窗口原始输入状态。
        /// @return 适配后的视口输入快照。
        UiInput sample(const Input::InputState& raw)
        {
            const auto& io = ImGui::GetIO();
            if (suspended_)
            {
                // 固定版本 ImGui 1.91.9b-docking：观察队列排空情况，不改变 UI 或文本事件。
                if (raw.focused() && ImGui::GetCurrentContext()->InputEventsQueue.empty() &&
                    !raw.mouseButton(Input::MouseButton::Left).down &&
                    !raw.mouseButton(Input::MouseButton::Right).down &&
                    !raw.mouseButton(Input::MouseButton::Middle).down && !raw.key(Input::KeyCode::F).down &&
                    !raw.key(Input::KeyCode::W).down && !raw.key(Input::KeyCode::E).down &&
                    !raw.key(Input::KeyCode::A).down && !raw.key(Input::KeyCode::S).down &&
                    !raw.key(Input::KeyCode::D).down &&
                    !raw.key(Input::KeyCode::R).down && !raw.key(Input::KeyCode::Z).down &&
                    !raw.key(Input::KeyCode::Y).down && !ImGui::IsMouseDown(0) && !ImGui::IsMouseDown(1) &&
                    !ImGui::IsMouseDown(2) && !ImGui::IsKeyDown(ImGuiKey_F) && !ImGui::IsKeyDown(ImGuiKey_W) &&
                    !ImGui::IsKeyDown(ImGuiKey_A) && !ImGui::IsKeyDown(ImGuiKey_S) && !ImGui::IsKeyDown(ImGuiKey_D) &&
                    !ImGui::IsKeyDown(ImGuiKey_E) && !ImGui::IsKeyDown(ImGuiKey_R) && !ImGui::IsKeyDown(ImGuiKey_Z) &&
                    !ImGui::IsKeyDown(ImGuiKey_Y))
                    suspended_ = false;
                return {};
            }
            const auto button = [](int index) {
                return Input::ButtonState{ImGui::IsMouseDown(index), ImGui::IsMouseClicked(index, false),
                                          ImGui::IsMouseReleased(index)};
            };
            return {.rotate = button(1),
                    .pan = button(2),
                    .position = {io.MousePos.x, io.MousePos.y},
                    .delta = {io.MouseDelta.x, io.MouseDelta.y},
                    .scroll = {io.MouseWheelH, io.MouseWheel},
                    .focusPressed = ImGui::IsKeyPressed(ImGuiKey_F, false),
                    .captureMouse = io.WantCaptureMouse,
                    .captureKeyboard = io.WantCaptureKeyboard,
                    .select = button(0),
                    .selectDragDistanceSquared = io.MouseDragMaxDistanceSqr[0],
                    .keyShift = io.KeyShift,
                    .keyCtrl = io.KeyCtrl,
                    .keyW = ImGui::IsKeyDown(ImGuiKey_W),
                    .keyA = ImGui::IsKeyDown(ImGuiKey_A),
                    .keyS = ImGui::IsKeyDown(ImGuiKey_S),
                    .keyD = ImGui::IsKeyDown(ImGuiKey_D)};
        }

        /// @brief 仅允许在视口中开始的移动按键持续生效，键盘归属变化后须重新按下。
        UiInput sampleViewport(const Input::InputState& raw, const ViewportRegion& region)
        {
            const auto& io = ImGui::GetIO();
            const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
            auto input = viewportInput(sample(raw), region, io.WantTextInput || popup);
            const bool enabled = raw.focused() && !raw.focusLost() && !input.captureKeyboard &&
                                 region.size.x > 0 && region.size.y > 0 && !io.KeyMods;
            const auto held = [enabled](bool down, ImGuiKey key, bool previous) {
                return enabled && down && (previous || ImGui::IsKeyPressed(key, false));
            };
            input.keyW = forward_ = held(input.keyW, ImGuiKey_W, forward_);
            input.keyA = left_ = held(input.keyA, ImGuiKey_A, left_);
            input.keyS = back_ = held(input.keyS, ImGuiKey_S, back_);
            input.keyD = right_ = held(input.keyD, ImGuiKey_D, right_);
            return input;
        }

    private:
        bool suspended_ = false;
        bool forward_ = false, left_ = false, back_ = false, right_ = false;
    };
}  // namespace Incubator::App
