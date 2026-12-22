#include "runtime/game/game_session.h"

#include <cmath>
#include <glm/geometric.hpp>

namespace Incubator::Game
{
    namespace
    {
        void moveRoot(Scene::Scene& scene, Scene::EntityId target, glm::vec2 movement, double seconds)
        {
            if (!target.valid() || movement == glm::vec2(0))
                return;
            const auto entity = scene.lookup(target);
            if (!entity || entity->parent.valid())
                return;

            constexpr float SPEED = 3.0f;
            const float length = glm::length(movement);
            if (length > 1.0f)
                movement /= length;
            auto transform = entity->transform;
            const glm::vec3 direction{movement.x, 0, movement.y};
            transform.setPosition(transform.position() + direction * SPEED * static_cast<float>(seconds));
            scene.setTransform(target, transform);
        }
    }  // namespace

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

    void GameSession::tick(double deltaSeconds, glm::vec2 movement)
    {
        if (paused_)
            return;

        if (!firstFrame_ && deltaSeconds > 0.0 && std::isfinite(deltaSeconds))
        {
            moveRoot(scene(), copy_.target, movement, deltaSeconds);
            elapsedSeconds_ += deltaSeconds;
        }
        firstFrame_ = false;
        syncCamera();
    }

    void GameSession::syncCamera()
    {
        scene().setCamera(scene().primaryCamera().value_or(fallbackCamera_));
    }
}  // namespace Incubator::Game
