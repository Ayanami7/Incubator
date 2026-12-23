#include "runtime/game/game_session.h"

#include <cmath>
#include <glm/geometric.hpp>

#include "runtime/core/error/error.h"
#include "runtime/game/script/script_runtime.h"
#include "runtime/resource/script_source.h"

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

        bool sceneContainsScript(const Scene::Scene& scene) noexcept
        {
            const size_t count = scene.entityCount();
            for (size_t i = 0; i < count; ++i)
            {
                if (scene.entityAt(i).script.has_value())
                    return true;
            }
            return false;
        }
    }  // namespace

    GameSession::GameSession(const Scene::Scene& source, std::array<float, 4> clearColor,
                             std::optional<Scene::EntityId> target)
        : copy_(source.cloneForPlay(target)), clearColor_(clearColor), fallbackCamera_(source.camera())
    {
        if (sceneContainsScript(*copy_.scene))
            throw Error::Exception(Error::Code::CONFIG, "Cannot start Play with scripts without an asset source");
        syncCamera();
    }

    GameSession::GameSession(const Scene::Scene& source, std::array<float, 4> clearColor,
                             const Resource::AssetSource& assets)
        : copy_(source.cloneForPlay(std::nullopt)), clearColor_(clearColor), fallbackCamera_(source.camera())
    {
        // 按实体顺序一次扫描并装载全部脚本，无脚本时不创建 VM。
        const size_t count = copy_.scene->entityCount();
        for (size_t i = 0; i < count; ++i)
        {
            const auto entity = copy_.scene->entityAt(i);
            if (!entity.script.has_value())
                continue;

            const std::string& path = entity.script->path;
            const std::string sourceText = Resource::readScriptSource(assets, path);
            if (!scripts_)
                scripts_ = std::make_unique<ScriptRuntime>();

            size_t instanceId = 0;
            const auto loadResult = scripts_->loadInstance(*copy_.scene, entity.id, sourceText, path, instanceId);
            if (!loadResult.ok)
            {
                scripts_.reset();
                throw Error::Exception(Error::Code::CONFIG, loadResult.error);
            }
            scriptInstances_.push_back(instanceId);
        }

        // 全部装载成功后才按实体顺序调用 start 一次。
        if (scripts_)
        {
            for (const size_t instanceId : scriptInstances_)
            {
                const auto startResult = scripts_->startInstance(instanceId);
                if (!startResult.ok)
                {
                    scripts_.reset();
                    throw Error::Exception(Error::Code::CONFIG, startResult.error);
                }
            }
        }
        syncCamera();
    }

    GameSession::~GameSession()
    {
        scripts_.reset();
    }

    GameSession::GameSession(GameSession&&) noexcept = default;
    GameSession& GameSession::operator=(GameSession&&) noexcept = default;

    bool GameSession::hasScripts() const noexcept
    {
        return scripts_ != nullptr && !scriptInstances_.empty();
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
        if (paused_ || !scriptError_.empty())
            return;

        if (!firstFrame_ && deltaSeconds > 0.0 && std::isfinite(deltaSeconds))
        {
            if (hasScripts())
            {
                for (const size_t instanceId : scriptInstances_)
                {
                    const auto result = scripts_->updateInstance(instanceId, deltaSeconds, movement);
                    if (!result.ok)
                    {
                        scriptError_ = result.error;
                        return;
                    }
                }
            }
            else
            {
                moveRoot(scene(), copy_.target, movement, deltaSeconds);
            }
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
