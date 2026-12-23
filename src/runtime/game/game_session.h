#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec2.hpp>

#include "runtime/core/error/error.h"
#include "runtime/scene/scene.h"

namespace Incubator::Resource
{
    class AssetSource;
}

namespace Incubator::Game
{
    class ScriptRuntime;

    /// @brief 游戏会话脚本失败时的结构化定位信息（不从日志或 traceback 文本猜测）。
    struct ScriptDiagnosticLocation
    {
        std::string virtualPath;
        std::optional<uint32_t> line;
    };

    /// @brief 携带脚本结构化位置的异常，保留原有错误码与消息上下文。
    class ScriptLoadException : public Error::Exception
    {
    public:
        ScriptLoadException(Error::Code code, std::string message, ScriptDiagnosticLocation location)
            : Error::Exception(code, std::move(message)), location_(std::move(location))
        {}

        const ScriptDiagnosticLocation& location() const noexcept
        {
            return location_;
        }

    private:
        ScriptDiagnosticLocation location_;
    };

    /// @brief 一次独立运行，构造时复制编辑场景，销毁时先释放脚本状态再丢弃运行改动。
    class GameSession
    {
    public:
        /// @brief 从当前内存状态开始（无资产源）；源场景含脚本组件时抛出 CONFIG。
        GameSession(const Scene::Scene& source, std::array<float, 4> clearColor);

        /// @brief 从当前内存状态与项目资产源开始，若存在脚本则创建 VM 并在构造内完成装载与 start。
        /// @note 仅在构造阶段读取资产源，构造完成后不保留借用。
        /// @throws Error::Exception 脚本读取、编译、顶层或 start 失败时抛出并放弃本次会话。
        GameSession(const Scene::Scene& source, std::array<float, 4> clearColor, const Resource::AssetSource& assets);

        ~GameSession();

        GameSession(const GameSession&) = delete;
        GameSession& operator=(const GameSession&) = delete;
        GameSession(GameSession&&) noexcept;
        GameSession& operator=(GameSession&&) noexcept;

        /// @brief 借用本次运行独占的场景。
        Scene::Scene& scene() { return *scene_; }
        const Scene::Scene& scene() const { return *scene_; }

        /// @brief 借用独立的运行背景色。
        std::array<float, 4>& clearColor() { return clearColor_; }
        const std::array<float, 4>& clearColor() const { return clearColor_; }

        /// @brief 暂停时保留当前画面与累计时间。
        void pause() { paused_ = true; }
        /// @brief 从暂停恢复，下一帧只同步相机。
        void resume();
        bool paused() const { return paused_; }
        /// @brief 已实际推进的游戏秒数。
        double elapsedSeconds() const { return elapsedSeconds_; }

        /// @brief 返回首个 update 阶段脚本错误的只读视图；空串表示运行正常。
        std::string_view scriptError() const noexcept { return scriptError_; }

        /// @brief 返回首个 update 阶段脚本错误的结构化定位信息；运行正常时为空。
        const std::optional<ScriptDiagnosticLocation>& scriptErrorLocation() const noexcept
        {
            return scriptErrorLocation_;
        }

        /// @brief 先执行脚本 update，再同步相机。启动与恢复首帧只同步相机。
        /// @param deltaSeconds 当前帧间隔，单位为秒；零、负值及非有限值不推进。
        /// @param movement 世界 X、Z 方向的移动意图，合成长度上限为 1。
        void tick(double deltaSeconds, glm::vec2 movement = {});

    private:
        void syncCamera();

        std::unique_ptr<Scene::Scene> scene_;
        // scripts_ 声明在 scene_ 之后，保证析构时先释放脚本状态再销毁运行副本。
        std::unique_ptr<ScriptRuntime> scripts_;
        std::vector<size_t> scriptInstances_;
        std::array<float, 4> clearColor_;
        Scene::Camera fallbackCamera_;  ///< 开始时的观察相机，不随主相机切换而变化。
        std::string scriptError_;
        std::optional<ScriptDiagnosticLocation> scriptErrorLocation_;
        double elapsedSeconds_ = 0.0;
        bool paused_ = false;
        bool firstFrame_ = true;
    };
}  // namespace Incubator::Game
