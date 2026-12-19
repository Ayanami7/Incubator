#include <gtest/gtest.h>

#include <cmath>
#include <glm/geometric.hpp>
#include <string>
#include <vector>

#include "app/editor/ui/editor_theme.h"
#include "app/editor/ui/editor_widgets.h"

namespace
{
    using namespace Incubator::Editor;

    class EditorWidgetsCpuTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = {640.0f, 480.0f};
            ASSERT_TRUE(io.Fonts->Build());
            EditorTheme::applyEditorTheme();
        }

        void TearDown() override { ImGui::DestroyContext(); }
    };

    TEST_F(EditorWidgetsCpuTest, FallbackUsesReadableTextWithDefaultFont)
    {
        ImGui::NewFrame();
        EXPECT_STREQ(EditorIcons::iconLabel(EditorIcons::SEARCH, "Search"), "Search");
        EXPECT_EQ(EditorIcons::iconLabel(EditorIcons::SEARCH, nullptr), nullptr);
        ImGui::EndFrame();
    }

    TEST_F(EditorWidgetsCpuTest, AxisResetNotifiesOneEditAndPreservesOtherAxes)
    {
        std::vector<std::string> events;
        glm::vec3 value{4.0f, 5.0f, 6.0f};
        const EditorWidgets::Vec3Options options{.resetValue = {1.0f, 2.0f, 3.0f}};
        const EditorWidgets::Vec3Callbacks callbacks{
            [&] { events.push_back("begin"); },
            [&](const glm::vec3& updated) {
                EXPECT_EQ(updated, glm::vec3(1.0f, 5.0f, 6.0f));
                events.push_back("change");
            },
            [&] { events.push_back("end"); }};

        ImVec2 axisButton{};
        const auto frame = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({20.0f, 20.0f});
            ImGui::SetNextWindowSize({500.0f, 180.0f});
            ImGui::Begin("Controls");
            axisButton = ImGui::GetCursorScreenPos();
            axisButton.x += 4.0f;
            axisButton.y += 4.0f;
            const bool changed = EditorWidgets::vec3Control("position", value, options, callbacks);
            ImGui::End();
            ImGui::EndFrame();
            return changed;
        };
        EXPECT_FALSE(frame());
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(axisButton.x, axisButton.y);
        EXPECT_FALSE(frame());
        io.AddMouseButtonEvent(0, true);
        EXPECT_FALSE(frame());
        io.AddMouseButtonEvent(0, false);
        EXPECT_TRUE(frame());
        EXPECT_EQ(events, (std::vector<std::string>{"begin", "change", "end"}));
        EXPECT_EQ(value, glm::vec3(1.0f, 5.0f, 6.0f));
    }

    TEST_F(EditorWidgetsCpuTest, DirectionPadMappingRoundTripAndClamping)
    {
        const std::vector<glm::vec3> directions{
            glm::normalize(glm::vec3(0.0f, -0.5f, -0.8f)),
            glm::normalize(glm::vec3(0.6f, 0.2f, -0.7f)),
            glm::normalize(glm::vec3(-0.7f, 0.65f, 0.25f)),
            glm::normalize(glm::vec3(0.0f, 0.0f, 1.0f)),
        };
        for (const auto& dir : directions)
        {
            const glm::vec2 pad = EditorWidgets::directionToPadCoord(dir);
            EXPECT_LE(glm::length(pad), 1.0f + 1e-5f);
            const glm::vec3 restored = EditorWidgets::padCoordToDirection(pad);
            EXPECT_NEAR(glm::length(restored), 1.0f, 1e-5f);
            EXPECT_NEAR(glm::distance(restored, dir), 0.0f, 1e-4f);
        }

        const glm::vec3 clamped = EditorWidgets::padCoordToDirection({5.0f, -5.0f});
        EXPECT_NEAR(glm::length(clamped), 1.0f, 1e-5f);
        EXPECT_TRUE(std::isfinite(clamped.x) && std::isfinite(clamped.y) && std::isfinite(clamped.z));
        EXPECT_NEAR(glm::length(EditorWidgets::padCoordToDirection({NAN, 0.0f})), 1.0f, 1e-5f);
        EXPECT_EQ(EditorWidgets::directionToPadCoord({0.0f, 0.0f, 0.0f}), glm::vec2(0.0f, 0.0f));

        // 验证 ImGui 控件拖动方向盘能实时更新归一化方向向量。
        glm::vec3 dir = glm::normalize(glm::vec3(0.0f, -0.5f, -0.866f));
        ImVec2 padMin{};
        const auto runFrame = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({10.0f, 10.0f});
            ImGui::SetNextWindowSize({200.0f, 200.0f});
            ImGui::Begin("LightPadTest");
            padMin = ImGui::GetCursorScreenPos();
            const auto state = EditorWidgets::directionPad("##pad", dir, 40.0f);
            ImGui::End();
            ImGui::EndFrame();
            return state;
        };
        runFrame();
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(padMin.x + 40.0f, padMin.y + 40.0f);
        runFrame();
        io.AddMouseButtonEvent(0, true);
        EXPECT_TRUE(runFrame().active);
        io.AddMousePosEvent(padMin.x + 70.0f, padMin.y + 40.0f);
        const auto dragged = runFrame();
        EXPECT_TRUE(dragged.active);
        EXPECT_TRUE(dragged.changed);
        EXPECT_NEAR(glm::length(dir), 1.0f, 1e-5f);
        io.AddMouseButtonEvent(0, false);
        EXPECT_FALSE(runFrame().active);
    }

    TEST_F(EditorWidgetsCpuTest, DragFloatSlowsDownWithShiftModifier)
    {
        float normalValue = 0.0f;
        float shiftValue = 0.0f;
        ImVec2 dragCenter{};
        const auto dragBy = [&](const char* id, float& target, bool shift, float offsetY) {
            auto& io = ImGui::GetIO();
            const auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos({20.0f, 20.0f});
                ImGui::SetNextWindowSize({300.0f, 160.0f});
                ImGui::Begin("DragTest");
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + offsetY);
                dragCenter = ImGui::GetCursorScreenPos();
                dragCenter.x += 40.0f;
                dragCenter.y += 10.0f;
                EditorWidgets::dragFloat(id, &target, 1.0f, -1000.0f, 1000.0f, "%.3f");
                ImGui::End();
                ImGui::EndFrame();
            };
            // 首帧先完成布局以获取准确的控件坐标，再注入修饰键与拖拽事件。
            frame();
            io.AddKeyEvent(ImGuiKey_LeftShift, shift);
            io.AddKeyEvent(ImGuiMod_Shift, shift);
            io.AddMousePosEvent(dragCenter.x, dragCenter.y);
            frame();
            io.AddMouseButtonEvent(0, true);
            frame();
            io.AddMousePosEvent(dragCenter.x + 50.0f, dragCenter.y);
            frame();
            io.AddMouseButtonEvent(0, false);
            frame();
            io.AddKeyEvent(ImGuiKey_LeftShift, false);
            io.AddKeyEvent(ImGuiMod_Shift, false);
            frame();
        };
        dragBy("##val-normal", normalValue, false, 0.0f);
        dragBy("##val-shift", shiftValue, true, 40.0f);
        EXPECT_NEAR(normalValue, 50.0f, 1e-2f);
        EXPECT_NEAR(shiftValue, 5.0f, 1e-2f);
    }
}  // namespace
