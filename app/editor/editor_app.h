#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

#include "app/common/app_session.h"
#include "app/editor/assets/asset_thumbnail_cache.h"
#include "app/editor/editor_user_data.h"

namespace Incubator::Editor
{
    class EditorApp;
    using FrameTime = App::FrameTime;
    using Callbacks = App::SessionCallbacks<EditorApp>;

    /// @brief 管理单窗口、主线程的应用会话，并独占所有 Loader 路由。
    class EditorApp
    {
    public:
        explicit EditorApp(App::SessionOptions options = {},
                           std::unique_ptr<FileIO::FileIO> fileIO = FileIO::createPlatformFileIO(),
                           std::optional<std::filesystem::path> userConfigDirectory = std::nullopt);
        EditorApp(App::SessionOptions options, std::filesystem::path userConfigDirectory);
        ~EditorApp() = default;
        EditorApp(const EditorApp&) = delete;
        EditorApp& operator=(const EditorApp&) = delete;
        EditorApp(EditorApp&&) = delete;
        EditorApp& operator=(EditorApp&&) = delete;

        /// @brief 运行编辑主循环。
        void run();
        /// @brief 使用指定回调运行应用循环。
        /// @param callbacks 应用初始化、更新、输入和 UI 回调。
        /// @note run
        /// 仅允许执行一次且不可重入。正常返回或回调失败都会结束会话；错误交由调用方记录日志，且关闭前会先释放回调对象。
        /// 外部 CPU 资源持有须在会话结束前释放，随后才能解除资产源绑定并销毁源及文件服务。
        void run(Callbacks callbacks);
        void requestExit()
        {
            session_.requestExit();
        }
        bool isOpen() const
        {
            return session_.isOpen();
        }

        /// @brief 获取当前窗口的借用引用。
        /// @note 仅在会话打开时有效。
        Window::Window& window()
        {
            return session_.window();
        }
        /// @brief 获取当前 Renderer 的借用引用。
        /// @note 仅在会话打开时有效。
        Render::Renderer& renderer()
        {
            return session_.renderer();
        }
        /// @brief 获取当前会话文件服务的借用引用。
        FileIO::FileIO& fileIO()
        {
            return session_.fileIO();
        }
        /// @brief 获取当前会话绑定的项目资产源，借用期截至会话关闭。
        Resource::AssetSource& assetSource()
        {
            return session_.assetSource();
        }
        /// @brief 获取当前会话绑定的引擎内置资产源，借用期截至会话关闭。
        Resource::AssetSource& engineAssetSource()
        {
            return session_.engineAssetSource();
        }
        /// @brief 获取当前会话的用户个人配置布局和警告状态。
        const UserConfigLayout& userConfig() const noexcept
        {
            return userConfig_;
        }
        /// @brief 返回可写时稳定的 `ImGuiIO::IniFilename` 指针（生命周期由 EditorApp 保持长于 ImGuiRenderer）。
        const char* layoutIniFilename() const noexcept
        {
            return (userConfig_.layoutWritable && !userConfig_.layoutIniPath.empty())
                       ? userConfig_.layoutIniPath.c_str()
                       : nullptr;
        }
        /// @brief 返回可读取初始布局的 ini 文件路径（允许只读存在时仍恢复既有布局）。
        const std::string& readableLayoutIniPath() const noexcept
        {
            return userConfig_.layoutIniPath;
        }
        /// @brief 返回用户 `recent.txt` 完整存储路径；未启用或不可写时返回相应路径或空串。
        const std::string& recentStoragePath() const noexcept
        {
            return userConfig_.recentFilePath;
        }
        /// @brief 获取本次编辑会话的 Assets 缩略图缓存。
        AssetThumbnailCache& thumbnails() noexcept
        {
            return thumbnails_;
        }
        /// @brief 打开外部模型文件选择框，取消时返回空值。
        /// @throws Error::Exception 系统对话框失败时抛出 IO。
        std::optional<std::filesystem::path> pickExternalModelFile();
        /// @brief 清空缩略图缓存并安全换绑当前会话的项目资产源根目录。
        /// @param projectAssetRoot 新项目的 `assets/` 目录路径。
        /// @throws Error::Exception 换绑前置条件不满足或路径无效时抛出 CONFIG/IO。
        void rebindProjectAssetRoot(const std::filesystem::path& projectAssetRoot);
        /// @brief 打开视口 PNG 截图保存对话框，取消时返回空值。
        /// @throws Error::Exception 系统对话框失败时抛出 IO。
        std::optional<std::filesystem::path> pickScreenshotSavePath();
        /// @brief 打开系统目录选择对话框，取消时返回空值。
        /// @throws Error::Exception 系统对话框失败时抛出 IO。
        std::optional<std::filesystem::path> pickDirectory(std::string_view title = "Select Folder");
        /// @brief 获取当前 Scene 的借用引用。
        /// @note 仅在会话打开时有效；调用 setScene 后必须重新获取。
        Scene::Scene& scene()
        {
            return session_.scene();
        }
        /// @brief 使用指定场景替换当前场景。
        /// @param scene 新场景。
        void setScene(std::unique_ptr<Scene::Scene> scene)
        {
            session_.setScene(std::move(scene));
        }
        std::array<float, 4>& clearColor()
        {
            return session_.clearColor();
        }
        /// @brief 读取当前场景的阴影设置。
        const Render::ShadowSettings& shadowSettings() const
        {
            return session_.shadowSettings();
        }
        /// @brief 读取当前场景的 FXAA 抗锯齿开关。
        bool fxaaEnabled() const
        {
            return session_.fxaaEnabled();
        }
        /// @brief 读取当前场景的 PBR IBL 环境光照开关。
        bool iblEnabled() const
        {
            return session_.iblEnabled();
        }
        /// @brief 访问编辑会话的线框预览开关。
        bool& wireframeEnabled()
        {
            return session_.wireframeEnabled();
        }

        /// @brief 注册离屏视口 3D 调试辅助线每帧生成器（在 UI 更新与帧提取后调用；为空时零开销）。
        void setDebugLineBuilder(
            std::function<void(const Scene::SceneFrame&, std::vector<Render::DebugLine>&)> builder)
        {
            session_.setDebugLineBuilder(std::move(builder));
        }
        /// @brief 注册离屏视口选中实体提供器，返回的借用集合须在帧提取期间有效。
        void setSelectedEntitiesProvider(std::function<std::span<const Scene::EntityId>()> provider)
        {
            session_.setSelectedEntitiesProvider(std::move(provider));
        }
        /// @brief 返回本轮布局准备的场景输出引用，供同一帧采样与提交共用。
        const Render::SceneOutput& sceneOutput() const
        {
            return session_.sceneOutput();
        }
        /// @brief 在当前窗口剩余区域显示本帧场景，共用单个离屏视口。
        void drawSceneImage()
        {
            session_.drawSceneImage();
        }
        /// @brief 在当前 UI 帧中显示独立场景视口；关闭或隐藏时只提交其他 UI。
        /// @note 在场景图像上方绘制可选工具条，图像占用剩余内容区。
        /// @param afterImage 有效场景图像绘制后、视口窗口结束前执行的回调。
        void sceneViewport(const char* title, bool* open = nullptr, const std::function<void()>& header = {},
                           const std::function<void()>& afterImage = {});
        /// @brief 返回本轮布局确定的场景图像逻辑区域。
        const App::ViewportRegion& viewportRegion() const
        {
            return session_.viewportRegion();
        }
        Render::FrameExtent sceneExtent() const
        {
            return session_.sceneExtent();
        }
        /// @brief 返回本帧场景视口窗口的绘制列表；视口未显示或尺寸无效时为空。
        ImDrawList* sceneDrawList() const
        {
            return session_.sceneDrawList();
        }
        /// @brief 返回当前主循环最近一帧的 CPU 帧时间。
        const FrameTime& lastFrameTime() const
        {
            return session_.lastFrameTime();
        }
        /// @brief 返回最近一次已完成的离屏视口帧统计样本。
        Render::ViewportStats viewportStats() const
        {
            return session_.viewportStats();
        }
        /// @brief 返回当前渲染器的 GPU 显存分类统计与可选设备本地堆预算。
        Render::GpuMemoryStats gpuMemoryStats() const
        {
            return session_.gpuMemoryStats();
        }

    private:
        // 注意声明顺序：userConfig_ 须先于 session_ 声明，确保 ImGui 退出写盘期间 layoutIniPath 指针始终有效。
        UserConfigLayout userConfig_;
        AssetThumbnailCache thumbnails_;
        App::AppSession session_;
    };
}  // namespace Incubator::Editor
