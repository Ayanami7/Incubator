#include "app/editor/ui/editor_view.h"

#include <imgui.h>

#include <utility>

#include "runtime/core/error/error.h"

namespace Incubator::Editor
{
    bool EditorView::canPlay() const
    {
        return requestedDocumentDialog() == DocumentDialog::None && documentDialog_ == DocumentDialog::None &&
               !controller_.isCreateStudioCopyOpen() && !controller_.isNewProjectOpen() &&
               !projectsModalRequested_ && !saveCameraBookmarkRequested_;
    }

    std::optional<Scene::EntityId> EditorView::selectedRoot(const Scene::Scene& scene) const
    {
        const auto selected = controller_.selectedEntities();
        if (selected.size() != 1)
            return std::nullopt;
        const auto entity = scene.lookup(selected.front());
        if (!entity || entity->parent.valid())
            return std::nullopt;
        return entity->id;
    }

    Game::GameSession* EditorView::beginFrame(EditorApp& app)
    {
        const auto action = std::exchange(playAction_, PlayAction::None);
        switch (action)
        {
            case PlayAction::Play:
            case PlayAction::MoveSelected:
            {
                if (!canPlay())
                    break;
                const auto target = action == PlayAction::MoveSelected ? selectedRoot(app.scene()) : std::nullopt;
                if (action == PlayAction::MoveSelected && !target)
                    break;
                controller_.commitPanelTransactions(app);
                controller_.cancelInteraction(app.scene(), app.clearColor(), true, true);
                activeViewportContext_.reset();
                try
                {
                    game_.emplace(app.scene(), app.clearColor(), target);
                }
                catch (const Error::Exception& error)
                {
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
