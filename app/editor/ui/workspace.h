#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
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

    /// @brief 按原默认尺寸放大两侧栏和底栏，再换算为停靠树拆分比例。
    constexpr WorkspaceSplit defaultWorkspaceSplit(float width, float height) noexcept
    {
        const float w = width > 0.0f ? width : 640.0f;
        const float h = height > 0.0f ? height : 480.0f;
        constexpr float growth = 1.4f;
        const float previousLeft = std::min(std::clamp(w * 0.20f, 240.0f, 320.0f), w * 0.28f);
        const float previousRight = std::min(std::clamp(w * 0.26f, 300.0f, 380.0f), w * 0.30f);
        const float previousBottom = std::min(std::clamp(h * 0.24f, 180.0f, 260.0f), h * 0.32f);
        // 极窄时等比收紧两侧栏，至少为中央区域保留三成宽度。
        const float sideGrowth = std::min(growth, w * 0.70f / (previousLeft + previousRight));
        const float left = previousLeft * sideGrowth;
        const float right = previousRight * sideGrowth;
        return {left / w, right / (w - left), std::min(previousBottom * growth / h, 0.42f)};
    }

    /// @brief 使用 ImGui 自带配置保存单窗口工作区布局。
    class Workspace
    {
    public:
        /// @brief 配置 ImGui 工作区布局持久化路径；writableIniFilename 由外部长生命周期对象持有（传空则禁用写盘）。
        void setIniPath(const char* writableIniFilename, std::string_view initialLoadPath = {})
        {
            iniFilename_ = writableIniFilename;
            initialLoadPath_ = std::string(initialLoadPath);
        }

        void reset()
        {
            reset_ = true;
        }
        void begin()
        {
            if (!initialized_)
            {
                ImGui::GetIO().IniFilename = iniFilename_;
                if (!initialLoadPath_.empty())
                    ImGui::LoadIniSettingsFromDisk(initialLoadPath_.c_str());
                else if (iniFilename_)
                    ImGui::LoadIniSettingsFromDisk(iniFilename_);
                initialized_ = true;
            }
            const auto id = ImGui::GetID("IncubatorEditorWorkspace");
            const auto* viewport = ImGui::GetMainViewport();
            const auto size = viewport->WorkSize;
            auto* root = ImGui::DockBuilderGetNode(id);
            if (reset_ || !root)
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
                dockedPanels_.fill(false);
                reset_ = false;
                justBuilt_ = true;
            }
            else
            {
                const bool shrinkWidth = size.x > 0.0f && viewport->Size.x < previousViewportSize_.x;
                const bool shrinkHeight = size.y > 0.0f && viewport->Size.y < previousViewportSize_.y;
                if (shrinkWidth || shrinkHeight)
                    keepDefaultViewportRoom(*root, size, shrinkWidth, shrinkHeight);
                resizeDetachedPanels(size);
            }
            previousViewportSize_ = viewport->Size;
            ImGui::DockSpaceOverViewport(id, viewport);
        }

        bool consumeJustBuilt() noexcept
        {
            const bool result = justBuilt_;
            justBuilt_ = false;
            return result;
        }

    private:
        static void keepDefaultViewportRoom(ImGuiDockNode& root, ImVec2 size, bool shrinkWidth, bool shrinkHeight)
        {
            auto* scene = root.CentralNode;
            auto* middle = scene ? scene->ParentNode : nullptr;
            auto* middleAndRight = middle ? middle->ParentNode : nullptr;
            // 只约束默认停靠树，用户重排后的布局交给 ImGui。
            if (!middleAndRight || middleAndRight->ParentNode != &root ||
                root.SplitAxis != ImGuiAxis_X || middleAndRight->SplitAxis != ImGuiAxis_X ||
                middle->SplitAxis != ImGuiAxis_Y || root.ChildNodes[1] != middleAndRight ||
                middleAndRight->ChildNodes[0] != middle || middle->ChildNodes[0] != scene)
                return;

            auto& left = root.ChildNodes[0]->SizeRef.x;
            auto& right = middleAndRight->ChildNodes[1]->SizeRef.x;
            const float maxSidebarWidth = size.x * 0.70f;
            if (shrinkWidth && left + right > maxSidebarWidth)
            {
                const float scale = maxSidebarWidth / (left + right);
                left *= scale;
                right *= scale;
            }
            if (shrinkHeight)
            {
                auto& bottom = middle->ChildNodes[1]->SizeRef.y;
                bottom = std::min(bottom, size.y * 0.42f);
            }
        }

        void resizeDetachedPanels(ImVec2 workSize)
        {
            // 尺寸以字号为单位，随 DPI 缩放。只在面板脱离工作区时应用一次。
            struct Panel
            {
                const char* name;
                ImVec2 sizeInFontUnits;
            };
            constexpr std::array panels{
                Panel{"Objects", {19.0f, 20.0f}},
                Panel{"Properties", {24.0f, 25.0f}},
                Panel{"Assets", {30.0f, 22.0f}},
                Panel{"Console", {30.0f, 19.0f}},
                Panel{"Scene", {35.0f, 26.0f}},
            };
            const float font = ImGui::GetFontSize();
            for (size_t i = 0; i < panels.size(); ++i)
            {
                auto* window = ImGui::FindWindowByName(panels[i].name);
                auto* root = window && window->DockNode ? ImGui::DockNodeGetRootNode(window->DockNode) : nullptr;
                const bool docked = root && root->IsDockSpace();
                const bool detached = dockedPanels_[i] && !docked;
                dockedPanels_[i] = docked;
                if (!window || !detached || workSize.x <= 0.0f || workSize.y <= 0.0f)
                    continue;

                // 多个标签一起拖出时，从浮动宿主调整尺寸，保留标签组。
                auto* host = root ? root->HostWindow : nullptr;
                const auto units = host ? ImVec2{32.0f, 23.0f} : panels[i].sizeInFontUnits;
                const float scale = std::min({font, workSize.x * 0.8f / units.x, workSize.y * 0.8f / units.y});
                const ImVec2 size{units.x * scale, units.y * scale};
                ImGui::SetWindowSize(host ? host : window, size);
            }
        }

        const char* iniFilename_ = nullptr;
        std::string initialLoadPath_;
        std::array<bool, 5> dockedPanels_{};
        ImVec2 previousViewportSize_{};
        bool initialized_ = false;
        bool reset_ = false;
        bool justBuilt_ = false;
    };
}  // namespace Incubator::Editor
