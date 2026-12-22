#pragma once

#include <array>
#include <optional>

#include "runtime/scene/scene.h"

namespace Incubator::Game
{
    /// @brief 一次独立运行，构造时复制编辑场景，销毁时丢弃所有运行改动。
    class GameSession
    {
    public:
        /// @brief 从当前内存状态开始，指定目标时将其映射到副本。
        /// @throws Error::Exception 源场景中不存在指定目标时抛出 CONFIG。
        GameSession(const Scene::Scene& source, std::array<float, 4> clearColor,
                    std::optional<Scene::EntityId> target = std::nullopt);

        /// @brief 借用本次运行独占的场景。
        Scene::Scene& scene() { return *copy_.scene; }
        const Scene::Scene& scene() const { return *copy_.scene; }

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

        /// @brief 使用调用方提供的帧间隔推进一次。启动与恢复首帧忽略此前的间隔。
        void tick(double deltaSeconds);

    private:
        void syncCamera();

        Scene::PlaySceneCopy copy_;
        std::array<float, 4> clearColor_;
        Scene::Camera fallbackCamera_;  ///< 开始时的观察相机，不随主相机切换而变化。
        double elapsedSeconds_ = 0.0;
        bool paused_ = false;
        bool firstFrame_ = true;
    };
}  // namespace Incubator::Game
