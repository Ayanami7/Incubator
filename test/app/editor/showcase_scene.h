#pragma once

#include "app/editor/ui/editor_view.h"

namespace Incubator::EditorTest
{
    /// @brief 为共享实例、场景替换及持久化测试构造双实例场景。
    inline void setSharedEditorScene(Editor::EditorApp& app, Editor::EditorView& editor, bool useObj)
    {
        editor.controller().selectModel(useObj);
        const auto model = app.scene().lookup(editor.controller().createEntity(app))->model;
        auto scene = std::make_unique<Scene::Scene>();
        scene->setCamera(Scene::Camera({0, 0, 6}));
        scene->setLighting({{-0.6f, -0.8f, -1}, {1, 0.95f, 0.9f}, 1, 0.15f});
        const float offset = useObj ? 1.65f : 1.2f;
        const auto transform = [useObj](float x) {
            return Scene::Transform({x, useObj ? 0.0f : -0.78f, 0}, {1, 0, 0, 0}, glm::vec3(useObj ? 0.075f : 24.0f));
        };
        const auto first = scene->createEntity(model, transform(-offset));
        scene->createEntity(model, transform(offset));
        app.setScene(std::move(scene));
        editor.controller().select(first);
    }
}  // namespace Incubator::EditorTest
