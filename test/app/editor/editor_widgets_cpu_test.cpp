#include <gtest/gtest.h>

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
}  // namespace
