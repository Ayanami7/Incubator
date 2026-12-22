#include "runtime/game/game_session.h"

#include <cmath>

namespace Incubator::Game
{
    GameSession::GameSession(const Scene::Scene& source, std::array<float, 4> clearColor,
                             std::optional<Scene::EntityId> target)
        : copy_(source.cloneForPlay(target)), clearColor_(clearColor), fallbackCamera_(source.camera())
    {
        syncCamera();
    }

    void GameSession::resume()
    {
        if (paused_)
        {
            paused_ = false;
            firstFrame_ = true;
        }
    }

    void GameSession::tick(double deltaSeconds)
    {
        if (paused_)
            return;

        if (!firstFrame_ && deltaSeconds > 0.0 && std::isfinite(deltaSeconds))
            elapsedSeconds_ += deltaSeconds;
        firstFrame_ = false;
        syncCamera();
    }

    void GameSession::syncCamera()
    {
        scene().setCamera(scene().primaryCamera().value_or(fallbackCamera_));
    }
}  // namespace Incubator::Game
