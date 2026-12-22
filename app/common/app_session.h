#pragma once

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include "runtime/core/clock/clock.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/platform/window/window.h"
#include "runtime/render/renderer.h"
#include "runtime/resource/asset_source.h"
#include "runtime/scene/scene.h"
#include "session_options.h"
#include "viewport_input.h"

struct ImDrawList;

namespace Incubator::Game
{
    class GameSession;
}

namespace Incubator::Scene
{
    struct SceneFrame;
}

namespace Incubator::App
{
    struct FrameTime
    {
        Clock::TimePoint now;
        Clock::Duration delta;

        double deltaSeconds() const
        {
            return std::chrono::duration<double>(delta).count();
        }
    };

    template <class Application>
    struct SessionCallbacks
    {
        std::function<void(Application&)> initialize;
        std::function<void(Application&, const FrameTime&)> update;
        std::function<void(Application&)> ui;
        std::function<void(Application&)> cancelInteraction;
        std::function<void(Application&, Render::FrameExtent, const App::UiInput&)> input;
        /// @brief 在输入和编辑之前建立当前帧视口布局。
        std::function<void(Application&)> layout;
        /// @brief 窗口收到关闭请求时触发；回调可调用 window().setShouldClose(false) 拦截退出。
        std::function<void(Application&)> closeRequested;
        /// @brief 在 update 前处理切换，返回本帧借用的运行会话，空指针沿用编辑场景。
        /// @note 本帧结束前不得销毁返回的会话。由 AppSession 在输入后统一推进。
        std::function<Game::GameSession*(Application&)> beginFrame;
    };

    /// @brief 管理单窗口、主线程的应用会话，并独占所有 Loader 路由。
    class AppSession
    {
    public:
        AppSession(std::string name, const SessionOptions& options, std::unique_ptr<FileIO::FileIO> fileIO);
        ~AppSession();
        AppSession(const AppSession&) = delete;
        AppSession& operator=(const AppSession&) = delete;

        /// @brief 运行单次会话，先释放回调，再关闭会话资源。
        template <class Application>
        void run(Application& app, SessionCallbacks<Application>& callbacks)
        {
            FrameCallbacks frame{
                bind(app, std::move(callbacks.initialize)),     bind(app, std::move(callbacks.update)),
                bind(app, std::move(callbacks.ui)),             bind(app, std::move(callbacks.cancelInteraction)),
                bind(app, std::move(callbacks.input)),          bind(app, std::move(callbacks.layout)),
                bind(app, std::move(callbacks.closeRequested)), bind(app, std::move(callbacks.beginFrame)),
            };
            callbacks = {};
            run(frame);
        }

        void requestExit();
        bool isOpen() const;

        /// @brief 获取当前窗口的借用引用。
        /// @note 仅在会话打开时有效。
        Window::Window& window();
        /// @brief 获取当前 Renderer 的借用引用。
        /// @note 仅在会话打开时有效。
        Render::Renderer& renderer();
        /// @brief 获取当前会话文件服务的借用引用。
        FileIO::FileIO& fileIO();
        /// @brief 获取引擎内置资产源，借用期截至会话关闭。
        Resource::AssetSource& engineAssetSource();
        /// @brief 获取会话绑定的项目资产源，借用期截至会话关闭或下次换绑。
        Resource::AssetSource& assetSource();
        /// @brief 在无场景实体、无外部 CPU 资源持有时安全换绑项目资产源根目录并重建 Loader 路由。
        /// @param projectAssetRoot 新项目的 `assets/` 目录路径。
        /// @throws Error::Exception 路径无效时抛出 CONFIG/IO；尚有场景实体或活 CPU 资源时抛出 CONFIG。
        void rebindProjectAssetRoot(const std::filesystem::path& projectAssetRoot);
        /// @brief 获取当前 Scene 的借用引用。
        /// @note 仅在会话打开时有效；调用 setScene 后必须重新获取。
        Scene::Scene& scene();
        /// @brief 使用指定场景替换当前场景。
        /// @param scene 新场景。
        void setScene(std::unique_ptr<Scene::Scene> scene);
        std::array<float, 4>& clearColor();
        /// @brief 读取当前场景的阴影设置。
        const Render::ShadowSettings& shadowSettings() const;
        /// @brief 读取当前场景的 FXAA 抗锯齿开关。
        bool fxaaEnabled() const;
        /// @brief 访问当前会话的主场景线框预览开关。
        bool& wireframeEnabled();
        /// @brief 读取当前场景的 PBR IBL 环境光照开关。
        bool iblEnabled() const;
        /// @brief 注册离屏视口 3D 调试辅助线每帧生成器（在 UI 更新与帧提取后调用；为空时零开销）。
        void setDebugLineBuilder(
            std::function<void(const Scene::SceneFrame&, std::vector<Render::DebugLine>&)> builder);
        /// @brief 注册会话关闭时在 Renderer 销毁前执行的 GPU 清理操作；回调不得抛出。
        void setGpuCleanup(std::function<void()> cleanup);
        /// @brief 注册离屏视口选中集合提供器，返回的借用数据须在帧提取期间有效。
        void setSelectedEntitiesProvider(std::function<std::span<const Scene::EntityId>()> provider);
        /// @brief 返回本轮布局准备的场景输出引用，供同一帧采样与提交共用。
        const Render::SceneOutput& sceneOutput() const;
        /// @brief 在调用方打开的 ImGui 窗口中提交场景图像。
        void drawSceneImage();
        void requireOpen() const;
        /// @brief 返回本轮布局确定的场景图像逻辑区域。
        const App::ViewportRegion& viewportRegion() const
        {
            return viewportRegion_;
        }
        Render::FrameExtent sceneExtent() const
        {
            return sceneExtent_;
        }
        /// @brief 返回本帧场景视口窗口的绘制列表；视口未显示或尺寸无效时为空。
        ImDrawList* sceneDrawList() const
        {
            return sceneDrawList_;
        }
        /// @brief 返回当前主循环最近一帧的 CPU 帧时间。
        const FrameTime& lastFrameTime() const
        {
            requireOpen();
            return lastFrameTime_;
        }
        /// @brief 返回最近一次已完成的离屏视口帧统计样本。
        Render::ViewportStats viewportStats() const
        {
            requireOpen();
            return renderer_->lastViewportStats();
        }
        /// @brief 返回当前渲染器的 GPU 显存分类统计与可选设备本地堆预算。
        Render::GpuMemoryStats gpuMemoryStats() const
        {
            requireOpen();
            return renderer_->memoryStats();
        }

    private:
        struct FrameCallbacks
        {
            std::function<void()> initialize;
            std::function<void(const FrameTime&)> update;
            std::function<void()> ui;
            std::function<void()> cancelInteraction;
            std::function<void(Render::FrameExtent, const UiInput&)> input;
            std::function<void()> layout;
            std::function<void()> closeRequested;
            std::function<Game::GameSession*()> beginFrame;
        };

        template <class Application, class Result, class... Args>
        static std::function<Result(Args...)> bind(Application& app, std::function<Result(Application&, Args...)> callback)
        {
            if (!callback)
                return {};
            return [&app, callback = std::move(callback)](Args... args) {
                return callback(app, std::forward<Args>(args)...);
            };
        }

        void run(FrameCallbacks& callbacks);
        void ensureFxaaResources();
        void ensureDebugLineResources();
        void ensureOutlineResources();
        void ensureFrameResources(const Scene::SceneFrame& frame, std::string_view environment, bool hasLayout);
        void ensureEnvironment(std::string_view path);
        void registerDefaultLoaders();
        void close() noexcept;

        struct PreparedResources
        {
            bool shadow = false;
            bool fxaa = false;
            bool ibl = false;
            bool iblPrecompute = false;
            bool skybox = false;
            bool bloom = false;
            bool ssao = false;
            bool debugLine = false;
            bool outline = false;
        };

        std::string name_;
        SessionOptions options_;
        std::unique_ptr<FileIO::FileIO> fileIO_;
        std::unique_ptr<Resource::AssetSource> engineAssetSource_;
        std::unique_ptr<Resource::AssetSource> assetSource_;
        std::unique_ptr<Window::Window> window_;
        std::unique_ptr<Render::Renderer> renderer_;
        Render::Texture studioIrradiance_;
        Render::Texture studioPrefiltered_;
        Render::Texture brdfLut_;
        Render::GpuResources customIblResources_;
        std::string activeEnvironmentPath_;
        std::optional<std::string> requestedEnvironmentPath_;
        std::unique_ptr<Scene::Scene> scene_;
        std::array<float, 4> clearColor_;
        bool wireframeEnabled_ = false;
        const Scene::Scene* layoutGameScene_ = nullptr;  ///< 仅在 Play 布局回调期间借用运行场景。
        PreparedResources prepared_{};
        std::function<void(const Scene::SceneFrame&, std::vector<Render::DebugLine>&)> debugLineBuilder_;
        std::function<void()> gpuCleanup_;
        std::function<std::span<const Scene::EntityId>()> selectedEntitiesProvider_;
        std::vector<Render::DebugLine> debugLines_;
        Render::FrameExtent sceneExtent_{};
        Render::SceneOutput sceneOutput_;
        App::ViewportRegion viewportRegion_;
        ImDrawList* sceneDrawList_ = nullptr;
        FrameTime lastFrameTime_{};
        bool sceneChanged_ = false;
        bool ownsRoutes_ = false;
        bool exitRequested_ = false;
    };
}  // namespace Incubator::App
