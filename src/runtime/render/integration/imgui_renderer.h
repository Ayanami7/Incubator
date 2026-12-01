#pragma once

#include <cstdint>
#include <functional>
#include <memory>

namespace Incubator
{
    namespace Window
    {
        class Window;
    }

    namespace Render
    {
        namespace Detail
        {
            struct ImGuiVulkanAccess;
        }

        namespace Integration
        {
            /// @brief ImGui 与 GLFW/Vulkan 后端适配器；公共头文件不暴露 Vulkan 或 GLFW 类型。
            class ImGuiRenderer
            {
            public:
                explicit ImGuiRenderer(Window::Window& window);
                ~ImGuiRenderer();

                ImGuiRenderer(const ImGuiRenderer&) = delete;
                ImGuiRenderer& operator=(const ImGuiRenderer&) = delete;

                /// @brief 注册基础 UI 样式回调；每次初始化及 DPI 变化重建样式前先调用回调，再执行 DPI 缩放。
                /// @param callback 仅向当前 ImGui 上下文写入未缩放的基础样式；为空时使用内置暗色主题。
                void setStyleCallback(std::function<void()> callback);

                /// @brief 开始 ImGui 帧；在新帧开始前检测 DPI 变化并在必要时同步重建字体与样式。
                /// @note 须在后端已完成 Vulkan 初始化后使用；应用代码应通过 Renderer::beginUiFrame 调用。
                void beginFrame();

                /// @brief 释放已完成等待的帧槽场景绑定（含原 LDR 与 FXAA 输出）。
                void releaseSceneImage(uint32_t slot);

                /// @brief 结束当前 ImGui UI 构建并生成绘制数据。
                void endFrame();

                /// @brief 获取当前帧的 ImGui 绘制数据指针（ImDrawData*）。
                void* drawData() const noexcept;

                /// @brief 将 UI 绘制数据录制到活动渲染作用域内的原生命令缓冲区。
                void recordDrawData(void* drawData, void* nativeCommandBuffer) const;

            private:
                friend struct Detail::ImGuiVulkanAccess;
                struct Impl;
                std::unique_ptr<Impl> impl_;
            };
        }  // namespace Integration
    }  // namespace Render
}  // namespace Incubator
