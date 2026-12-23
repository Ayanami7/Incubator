#include "runtime/game/game_session.h"

#include <spdlog/fmt/fmt.h>

#include <cmath>

#include "runtime/core/error/error.h"
#include "runtime/game/script/script_runtime.h"
#include "runtime/resource/script_source.h"

namespace Incubator::Game
{
    namespace
    {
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

    GameSession::GameSession(const Scene::Scene& source, std::array<float, 4> clearColor)
        : scene_(source.cloneForPlay()), clearColor_(clearColor), fallbackCamera_(source.camera())
    {
        if (sceneContainsScript(*scene_))
            throw Error::Exception(Error::Code::CONFIG, "Cannot start Play with scripts without an asset source");
        syncCamera();
    }

    GameSession::GameSession(const Scene::Scene& source, std::array<float, 4> clearColor,
                             const Resource::AssetSource& assets)
        : scene_(source.cloneForPlay()), clearColor_(clearColor), fallbackCamera_(source.camera())
    {
        // 按实体顺序一次扫描并装载全部脚本，无脚本时不创建 VM。
        const size_t count = scene_->entityCount();
        for (size_t i = 0; i < count; ++i)
        {
            const auto entity = scene_->entityAt(i);
            if (!entity.script.has_value())
                continue;

            const std::string& path = entity.script->path;
            std::string sourceText;
            try
            {
                sourceText = Resource::readScriptSource(assets, path);
            }
            catch (const Error::Exception& error)
            {
                throw ScriptLoadException(error.code(),
                                          fmt::format("[{}#{} | read]: {}", entity.name, entity.id.value(),
                                                      error.message()),
                                          {path, std::nullopt});
            }
            if (!scripts_)
                scripts_ = std::make_unique<ScriptRuntime>();

            size_t instanceId = 0;
            const auto loadResult = scripts_->loadInstance(*scene_, entity.id, sourceText, path, instanceId);
            if (!loadResult.ok)
            {
                scripts_.reset();
                const ScriptDiagnosticLocation loc =
                    loadResult.location ? ScriptDiagnosticLocation{loadResult.location->virtualPath,
                                                                   loadResult.location->line}
                                        : ScriptDiagnosticLocation{path, std::nullopt};
                throw ScriptLoadException(Error::Code::CONFIG, loadResult.error, loc);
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
                    const ScriptDiagnosticLocation loc =
                        startResult.location ? ScriptDiagnosticLocation{startResult.location->virtualPath,
                                                                        startResult.location->line}
                                             : ScriptDiagnosticLocation{};
                    throw ScriptLoadException(Error::Code::CONFIG, startResult.error, loc);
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
            if (scripts_)
            {
                for (const size_t instanceId : scriptInstances_)
                {
                    const auto result = scripts_->updateInstance(instanceId, deltaSeconds, movement);
                    if (!result.ok)
                    {
                        scriptError_ = result.error;
                        if (result.location)
                            scriptErrorLocation_ = ScriptDiagnosticLocation{result.location->virtualPath,
                                                                            result.location->line};
                        else
                            scriptErrorLocation_.reset();
                        return;
                    }
                }
            }
            elapsedSeconds_ += deltaSeconds;
        }
        firstFrame_ = false;
        syncCamera();
    }

    void GameSession::syncCamera()
    {
        scene_->setCamera(scene_->primaryCamera().value_or(fallbackCamera_));
    }
}  // namespace Incubator::Game
