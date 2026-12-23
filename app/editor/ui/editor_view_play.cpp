#include "app/editor/ui/editor_view.h"

#include <imgui.h>

#include <utility>

#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"

namespace Incubator::Editor
{
    bool EditorView::canPlay() const
    {
        return requestedDocumentDialog() == DocumentDialog::None && documentDialog_ == DocumentDialog::None &&
               !controller_.isCreateStudioCopyOpen() && !controller_.isNewProjectOpen() &&
               !newScriptModalRequested_ && !newScriptModalOpen_ &&
               !luaDefsConfirmRequested_ && !luaDefsConfirmOpen_ &&
               !projectsModalRequested_ && !saveCameraBookmarkRequested_;
    }

    Game::GameSession* EditorView::beginFrame(EditorApp& app)
    {
        // 在借出场景前优先处理上一帧 update 阶段的脚本错误，安全退回 Edit 并保留未保存编辑。
        if (game_ && !game_->scriptError().empty())
        {
            std::string errorText(game_->scriptError());
            const auto location = game_->scriptErrorLocation();
            playAction_ = PlayAction::None;
            game_.reset();
            if (location && !location->virtualPath.empty())
            {
                lastScriptDiagnostic_ = ScriptDiagnosticBanner{"Play", location->virtualPath, location->line,
                                                               errorText, controller_.projectRoot()};
            }
            else
            {
                lastScriptDiagnostic_.reset();
            }
            Log::Registry::get("Script").error("Script error stopped Play: {}", errorText);
            controller_.operations().setStatus("Script error: " + errorText, true);
            return nullptr;
        }

        const auto action = std::exchange(playAction_, PlayAction::None);
        switch (action)
        {
            case PlayAction::Play:
            {
                if (!canPlay())
                    break;
                clearScriptDiagnostic();
                controller_.commitPanelTransactions(app);
                controller_.cancelInteraction(app.scene(), app.clearColor(), true, true);
                activeViewportContext_.reset();
                try
                {
                    game_.emplace(app.scene(), app.clearColor(), app.assetSource());
                }
                catch (const Game::ScriptLoadException& error)
                {
                    const auto& loc = error.location();
                    if (!loc.virtualPath.empty())
                        lastScriptDiagnostic_ = ScriptDiagnosticBanner{"Play", loc.virtualPath, loc.line,
                                                                       error.message(), controller_.projectRoot()};
                    Log::Registry::get("Script").error("Cannot start Play: {}", error.message());
                    controller_.operations().setStatus("Cannot start Play: " + error.message(), true);
                }
                catch (const Error::Exception& error)
                {
                    Log::Registry::get("Editor").error("Cannot start Play: {}", error.message());
                    controller_.operations().setStatus("Cannot start Play: " + error.message(), true);
                }
                break;
            }
            case PlayAction::Pause: game_->pause(); break;
            case PlayAction::Resume: game_->resume(); break;
            case PlayAction::Stop: stopGame(); break;
            case PlayAction::None: break;
        }
        return game_ ? &*game_ : nullptr;
    }

    void EditorView::stopGame()
    {
        playAction_ = PlayAction::None;
        game_.reset();
    }

    void EditorView::requestClose(EditorApp& app)
    {
        stopGame();
        controller_.requestClose(app);
    }

    void EditorView::cancelInteraction(EditorApp& app)
    {
        if (!game_)
            controller_.cancelInteraction(app);
    }

    void EditorView::playLayout(EditorApp& app)
    {
        // 保留停靠树，运行画面不受编辑视口关闭、折叠或移出工作区影响。
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::DockSpaceOverViewport(ImGui::GetID("IncubatorEditorWorkspace"), viewport,
                                     ImGuiDockNodeFlags_KeepAliveOnly);
        ImGui::SetNextWindowPos(viewport->Pos);
        ImGui::SetNextWindowSize(viewport->Size);
        constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse;
        if (ImGui::Begin("##play", nullptr, flags))
        {
            const bool paused = game_->paused();
            if (ImGui::Button("Stop"))
                playAction_ = PlayAction::Stop;
            ImGui::SameLine();
            if (ImGui::Button(paused ? "Resume" : "Pause"))
                playAction_ = paused ? PlayAction::Resume : PlayAction::Pause;
            ImGui::SameLine();
            ImGui::Text("%s   %.2f s   |   %zu objects", paused ? "Paused" : "Playing",
                        game_->elapsedSeconds(), game_->scene().entityCount());
            app.drawSceneImage();
        }
        ImGui::End();
    }
}  // namespace Incubator::Editor
