#include <gtest/gtest.h>
#include <imgui.h>

#include <cmath>
#include <limits>

#include "app/common/lighting_controls.h"
#include "app/common/ui_input.h"
#include "app/common/viewport_input.h"

namespace
{
    using namespace Incubator;

    class HeadlessImGuiContext
    {
    public:
        HeadlessImGuiContext()
        {
            IMGUI_CHECKVERSION();
            context_ = ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = {800.0f, 600.0f};
            io.DeltaTime = 1.0f / 60.0f;
            io.Fonts->AddFontDefault();
            io.Fonts->Build();
        }

        ~HeadlessImGuiContext()
        {
            if (context_)
                ImGui::DestroyContext(context_);
        }

        HeadlessImGuiContext(const HeadlessImGuiContext&) = delete;
        HeadlessImGuiContext& operator=(const HeadlessImGuiContext&) = delete;

    private:
        ImGuiContext* context_ = nullptr;
    };

    TEST(ViewportInputTest, MapsOffsetAndCapturesByRegionAndTextFocus)
    {
        App::UiInput raw{};
        raw.position = {320.0, 240.0};
        raw.scroll = {1.0, -2.0};

        const App::ViewportRegion hoveredFocused{{100.0, 40.0}, {500.0, 400.0}, true, true};
        const auto active = App::viewportInput(raw, hoveredFocused, false);
        EXPECT_DOUBLE_EQ(active.position.x, 220.0);
        EXPECT_DOUBLE_EQ(active.position.y, 200.0);
        EXPECT_FALSE(active.captureMouse);
        EXPECT_FALSE(active.captureKeyboard);
        EXPECT_EQ(active.scroll, (Input::PointerValue{1.0, -2.0}));

        const auto textFocused = App::viewportInput(raw, hoveredFocused, true);
        EXPECT_FALSE(textFocused.captureMouse);
        EXPECT_TRUE(textFocused.captureKeyboard);

        const App::ViewportRegion outside{{100.0, 40.0}, {500.0, 400.0}, false, false};
        const auto blocked = App::viewportInput(raw, outside, false);
        EXPECT_TRUE(blocked.captureMouse);
        EXPECT_TRUE(blocked.captureKeyboard);
        EXPECT_EQ(blocked.scroll, (Input::PointerValue{0.0, 0.0}));
    }

    TEST(ViewportInputTest, CombinesOppositeMovementKeysOnWorldXZ)
    {
        App::UiInput input;
        input.keyW = input.keyA = true;
        EXPECT_EQ(input.movement(), glm::vec2(-1, -1));
        input.keyS = input.keyD = true;
        EXPECT_EQ(input.movement(), glm::vec2(0));
        input.keyW = input.keyA = false;
        EXPECT_EQ(input.movement(), glm::vec2(1, 1));
        input.captureKeyboard = true;
        EXPECT_EQ(input.movement(), glm::vec2(0));
    }

    TEST(UiInputAdapterTest, MovementRequiresFreshPressAfterCaptureOrCancellation)
    {
        HeadlessImGuiContext context;
        App::UiInputAdapter adapter;
        Input::InputState raw;
        App::ViewportRegion region{{}, {400, 300}, false, true};
        auto& io = ImGui::GetIO();
        const auto sample = [&](bool text = false, bool modal = false) {
            ImGui::NewFrame();
            io.WantTextInput = text;
            if (modal)
                ImGui::OpenPopup("Busy");
            const auto input = adapter.sampleViewport(raw, region);
            if (modal && ImGui::BeginPopupModal("Busy"))
            {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            ImGui::EndFrame();
            return input;
        };
        io.AddKeyEvent(ImGuiKey_W, true);
        io.AddKeyEvent(ImGuiKey_D, true);
        EXPECT_TRUE(sample().keyW);
        EXPECT_TRUE(sample().keyD);
        EXPECT_FALSE(sample(true).keyW);
        EXPECT_FALSE(sample().keyD);
        io.AddKeyEvent(ImGuiKey_A, true);
        EXPECT_TRUE(sample().keyA);
        region.focused = false;
        EXPECT_FALSE(sample().keyA);
        region.focused = true;
        EXPECT_FALSE(sample().keyA);
        io.AddKeyEvent(ImGuiKey_S, true);
        EXPECT_FALSE(sample(false, true).keyS);
        EXPECT_FALSE(sample().keyS);
        for (auto key : {ImGuiKey_W, ImGuiKey_A, ImGuiKey_S, ImGuiKey_D})
            io.AddKeyEvent(key, false);
        sample();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_S, true);
        EXPECT_FALSE(sample().keyS);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        EXPECT_FALSE(sample().keyS);
        adapter.cancel();
        raw.onFocus(false);
        EXPECT_FALSE(sample().keyS);
        raw.onFocus(true);
        raw.beginFrame();
        EXPECT_FALSE(sample().keyS);
        io.AddKeyEvent(ImGuiKey_S, false);
        sample();
        io.AddKeyEvent(ImGuiKey_S, true);
        EXPECT_TRUE(sample().keyS);
        region.size.x = 0;
        EXPECT_FALSE(sample().keyS);
        region.size.x = 400;
        EXPECT_FALSE(sample().keyS);
    }

    TEST(UiInputAdapterTest, SamplesEventsAndSuspendsUntilRawAndImGuiInputsDrain)
    {
        HeadlessImGuiContext imgui;
        ImGuiIO& io = ImGui::GetIO();
        App::UiInputAdapter adapter;
        Input::InputState raw;
        raw.onFocus(true);

        // 先建立鼠标坐标帧，再分步注入滚轮、左键点击与 F 键以匹配 ImGui 队列分发行为。
        io.AddMousePosEvent(120.0f, 80.0f);
        ImGui::NewFrame();
        const auto positioned = adapter.sample(raw);
        EXPECT_DOUBLE_EQ(positioned.position.x, 120.0);
        EXPECT_DOUBLE_EQ(positioned.position.y, 80.0);
        ImGui::EndFrame();

        io.AddMouseWheelEvent(0.5f, 1.0f);
        ImGui::NewFrame();
        const auto wheelSample = adapter.sample(raw);
        EXPECT_DOUBLE_EQ(wheelSample.scroll.x, 0.5);
        EXPECT_DOUBLE_EQ(wheelSample.scroll.y, 1.0);
        ImGui::EndFrame();

        io.AddMouseButtonEvent(0, true);
        ImGui::NewFrame();
        const auto mouseSample = adapter.sample(raw);
        EXPECT_TRUE(mouseSample.select.down);
        EXPECT_TRUE(mouseSample.select.pressed);
        ImGui::EndFrame();

        io.AddKeyEvent(ImGuiKey_F, true);
        ImGui::NewFrame();
        const auto keySample = adapter.sample(raw);
        EXPECT_TRUE(keySample.focusPressed);
        ImGui::EndFrame();

        // 暂停期间即使原始按键或 ImGui 按键仍按下，输出也保持为空，直到双侧均松开并焦点回归、队列排空。
        adapter.cancel();
        raw.onMouseButton(Input::MouseButton::Left, Input::KeyState::Press);
        ImGui::NewFrame();
        const auto suppressedWhileHeld = adapter.sample(raw);
        EXPECT_FALSE(suppressedWhileHeld.select.down);
        EXPECT_FALSE(suppressedWhileHeld.focusPressed);
        ImGui::EndFrame();

        raw.onMouseButton(Input::MouseButton::Left, Input::KeyState::Release);
        io.AddMouseButtonEvent(0, false);
        io.AddKeyEvent(ImGuiKey_F, false);
        // Trickle 队列下可能跨多帧排空释放事件，保持逐帧采样直至排队清零且按钮均松开。
        for (int frame = 0; frame < 4; ++frame)
        {
            ImGui::NewFrame();
            const auto drained = adapter.sample(raw);
            EXPECT_FALSE(drained.select.down);
            EXPECT_FALSE(drained.rotate.down);
            ImGui::EndFrame();
        }

        // 队列排空解除挂起后，新输入恢复正常采样。
        io.AddMouseButtonEvent(1, true);
        ImGui::NewFrame();
        const auto resumed = adapter.sample(raw);
        EXPECT_TRUE(resumed.rotate.down);
        EXPECT_TRUE(resumed.rotate.pressed);
        ImGui::EndFrame();
    }

    TEST(LightingControlsTest, IdleFramePreservesLightingAndDraggedSliderUpdatesScene)
    {
        HeadlessImGuiContext imgui;
        ImGuiIO& io = ImGui::GetIO();
        Scene::Scene scene;
        const auto initial = scene.lighting();

        // 无输入帧不产生修改，Scene 光照保持不变。
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0.0f, 0.0f});
        ImGui::SetNextWindowSize({360.0f, 300.0f});
        ASSERT_TRUE(ImGui::Begin("Lighting"));
        const auto idle = App::lightingWidget(const_cast<Render::Lighting&>(scene.lighting()));
        ImGui::End();
        ImGui::EndFrame();
        EXPECT_FALSE(idle.changed);
        EXPECT_FALSE(idle.active);

        // 定位包含 "Intensity" 的行区间并模拟拖动。
        float intensityMinX = 0.0f, intensityMaxX = 0.0f, intensityY = 0.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0.0f, 0.0f});
        ImGui::SetNextWindowSize({360.0f, 300.0f});
        ASSERT_TRUE(ImGui::Begin("Lighting"));
        {
            const float availWidth = ImGui::GetContentRegionAvail().x;
            const float fontSize = ImGui::GetFontSize();
            const float labelWidth = std::clamp(availWidth * 0.34f, fontSize * 5.5f, fontSize * 8.0f);
            // 前面依次有 3 行控件（yaw, pitch, color）后紧跟 Intensity 行。
            const float frameHeight = ImGui::GetFrameHeight();
            const float spacingY = ImGui::GetStyle().ItemSpacing.y;
            const float cursorY = ImGui::GetCursorScreenPos().y;
            intensityMinX = ImGui::GetCursorScreenPos().x + labelWidth;
            intensityMaxX = intensityMinX + std::max(60.0f, availWidth - labelWidth);
            intensityY = cursorY + 3.0f * (frameHeight + spacingY) + frameHeight * 0.5f;
        }
        ImGui::End();
        ImGui::EndFrame();

        const ImVec2 intensityCenter{(intensityMinX + intensityMaxX) * 0.5f, intensityY};
        io.AddMousePosEvent(intensityCenter.x, intensityCenter.y);
        io.AddMouseButtonEvent(0, true);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0.0f, 0.0f});
        ImGui::SetNextWindowSize({360.0f, 300.0f});
        ASSERT_TRUE(ImGui::Begin("Lighting"));
        App::lightingControls(scene);
        ImGui::End();
        ImGui::EndFrame();

        io.AddMousePosEvent(intensityMaxX - 4.0f, intensityCenter.y);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0.0f, 0.0f});
        ImGui::SetNextWindowSize({360.0f, 300.0f});
        ASSERT_TRUE(ImGui::Begin("Lighting"));
        auto edited = scene.lighting();
        const auto activeResult = App::lightingWidget(edited);
        if (activeResult.changed)
            scene.setLighting(edited);
        ImGui::End();
        ImGui::EndFrame();

        EXPECT_TRUE(activeResult.active);
        EXPECT_TRUE(activeResult.changed);
        EXPECT_GT(scene.lighting().intensity, initial.intensity);
        EXPECT_EQ(scene.lighting().direction, initial.direction);
        EXPECT_EQ(scene.lighting().color, initial.color);
        EXPECT_FLOAT_EQ(scene.lighting().ambient, initial.ambient);

        io.AddMouseButtonEvent(0, false);
        ImGui::NewFrame();
        ImGui::EndFrame();
    }
}  // namespace
