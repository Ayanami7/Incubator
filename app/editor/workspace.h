#pragma once

#include <algorithm>
#include <imgui.h>
#include <imgui_internal.h>

namespace Incubator::Editor
{
    struct WorkspaceSplit
    {
        float left;
        float right;
        float bottom;
    };

    /// @brief 计算默认停靠比例。右侧在切出左栏后的节点上拆分。
    constexpr WorkspaceSplit defaultWorkspaceSplit(float width, float height) noexcept
    {
        const float w = width > 0.0f ? width : 640.0f;
        const float h = height > 0.0f ? height : 480.0f;
        const float left = std::min(std::clamp(w * 0.20f, 240.0f, 320.0f), w * 0.28f);
        const float right = std::min(std::clamp(w * 0.26f, 300.0f, 380.0f), w * 0.30f);
        const float bottom = std::min(std::clamp(h * 0.24f, 180.0f, 260.0f), h * 0.32f);
        return {left / w, right / std::max(1.0f, w - left), bottom / h};
    }

    /// @brief 使用 ImGui 自带配置保存单窗口工作区布局。
    class Workspace
    {
    public:
        void reset()
        {
            reset_ = true;
        }
        void begin()
        {
            if (!initialized_)
            {
                ImGui::GetIO().IniFilename = "incubator-editor-layout.ini";
                ImGui::LoadIniSettingsFromDisk(ImGui::GetIO().IniFilename);
                initialized_ = true;
            }
            const auto id = ImGui::GetID("IncubatorEditorWorkspace");
            const auto* viewport = ImGui::GetMainViewport();
            const auto size = viewport->WorkSize;
            if (reset_ || !ImGui::DockBuilderGetNode(id))
            {
                if (size.x <= 0.0f || size.y <= 0.0f)
                {
                    reset_ = true;
                    return;
                }
                const auto split = defaultWorkspaceSplit(size.x, size.y);
                ImGui::DockBuilderRemoveNode(id);
                ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
                ImGui::DockBuilderSetNodeSize(id, size);
                auto center = id;
                const auto left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, split.left, nullptr, &center);
                const auto right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, split.right, nullptr, &center);
                const auto bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, split.bottom, nullptr, &center);
                ImGui::DockBuilderDockWindow("Objects", left);
                ImGui::DockBuilderDockWindow("Assets", bottom);
                ImGui::DockBuilderDockWindow("Console", bottom);
                ImGui::DockBuilderDockWindow("Properties", right);
                ImGui::DockBuilderDockWindow("Scene", center);
                ImGui::DockBuilderFinish(id);
                reset_ = false;
                justBuilt_ = true;
            }
            ImGui::DockSpaceOverViewport(id, viewport);
        }

        bool consumeJustBuilt() noexcept
        {
            const bool result = justBuilt_;
            justBuilt_ = false;
            return result;
        }

    private:
        bool initialized_ = false;
        bool reset_ = false;
        bool justBuilt_ = false;
    };
}  // namespace Incubator::Editor
