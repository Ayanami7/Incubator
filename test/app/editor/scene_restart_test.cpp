#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

#include "app/editor/editor_app.h"
#include "app/editor/editor_user_data.h"
#include "app/editor/ui/editor_view.h"
#include "app/editor/viewport/gizmo.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/scene/scene_description.h"
#include "test/app/editor/showcase_scene.h"

namespace
{
    std::optional<Incubator::Editor::OverlaySegment> findAxisSegment(const Incubator::Editor::ProjectedGizmo& gizmo,
                                                                     Incubator::Editor::GizmoAxis axis)
    {
        for (const auto& segment : gizmo.segments)
        {
            if (segment.axis == axis && glm::length(segment.segment.end - segment.segment.start) > 1.0f)
                return segment.segment;
        }
        return std::nullopt;
    }

    Incubator::App::UiInput makeViewportInput(const Incubator::App::ViewportRegion& region, glm::vec2 screenPos,
                                              bool down, bool pressed, bool released)
    {
        Incubator::App::UiInput input{};
        input.position = {screenPos.x - region.origin.x, screenPos.y - region.origin.y};
        input.select = {down, pressed, released};
        input.captureMouse = false;
        input.captureKeyboard = false;
        return input;
    }

    bool expectNearTransform(const Incubator::Scene::Transform& actual, const Incubator::Scene::Transform& expected)
    {
        const auto posDiff = glm::length(actual.position() - expected.position());
        const auto scaleDiff = glm::length(actual.scale() - expected.scale());
        const auto qDot = std::abs(glm::dot(actual.rotation(), expected.rotation()));
        return posDiff < 1e-4f && scaleDiff < 1e-4f && qDot > 0.9999f;
    }
    int runStudioCrossCheck(int argc, char** argv)
    {
        namespace fs = std::filesystem;
        const std::string_view mode(argv[1]);
        const fs::path projectRoot = Incubator::Utils::Utf8::toFsPath(argv[2]);
        const fs::path userConfigDir = Incubator::Utils::Utf8::toFsPath(argv[3]);
        const std::string tag(argv[4]);
        const fs::path engineAssetRoot = Incubator::Utils::Utf8::toFsPath(argv[5]);

        int result = 0;
        auto io = Incubator::FileIO::createPlatformFileIO();
        const auto target = Incubator::Editor::resolveStartupTarget(
            {}, *io, userConfigDir / "recent.txt", "", engineAssetRoot / "templates", projectRoot);
        if (target.scenePath.empty() || target.projectRoot.empty())
        {
            std::cerr << "resolveStartupTarget failed in " << mode << ": " << target.startupNotice << "\n";
            return 1;
        }
        if (mode == "studio-check" && !target.fromRecent)
        {
            std::cerr << "Expected studio-check to resume from shared recent.txt\n";
            return 1;
        }

        Incubator::App::SessionOptions options;
        options.window.visible = false;
        options.window.width = 1280;
        options.window.height = 800;
        options.validation = Incubator::Render::RendererValidationMode::Required;
        options.engineAssetRoot = Incubator::Utils::Utf8::toUtf8String(engineAssetRoot);
        options.projectAssetRoot = Incubator::Utils::Utf8::toUtf8String(projectRoot / "assets");

        Incubator::Editor::EditorApp app(options, userConfigDir);
        Incubator::Editor::EditorView editor;
        int frame = 0;
        bool completed = false;
        app.run({[&](auto& session) {
                     Incubator::Editor::EditorLaunchConfig initCfg;
                     initCfg.startupScene = target.scenePath;
                     initCfg.projectRoot = Incubator::Utils::Utf8::toFsPath(target.projectRoot);
                     editor.initialize(session, initCfg);
                 },
                 [&](auto& session, const auto&) {
                     if (++frame != 3)
                         return;
                     if (mode == "studio-edit")
                     {
                         const auto id = editor.controller().createEntity(session);
                         if (!id.valid())
                         {
                             std::cerr << "Failed to create entity in studio-edit\n";
                             result = 1;
                         }
                         else
                         {
                             session.scene().setName(id, tag);
                             if (!editor.controller().save(session) || editor.controller().isDirty())
                             {
                                 std::cerr << "Failed to save Studio scene in studio-edit\n";
                                 result = 1;
                             }
                         }
                     }
                     else
                     {
                         bool found = false;
                         for (size_t index = 0; index < session.scene().entityCount(); ++index)
                         {
                             const auto entity = session.scene().entityAt(index);
                             if (entity.name == tag)
                             {
                                 found = true;
                                 break;
                             }
                         }
                         if (!found)
                         {
                             std::cerr << "Missing expected entity '" << tag << "' in studio-check\n";
                             result = 1;
                         }
                     }
                     completed = true;
                     session.requestExit();
                 },
                 [&](auto& session) { editor.ui(session); },
                 [&](auto& session) { editor.controller().cancelInteraction(session); },
                 [&](auto& session, auto extent, const auto& input) { editor.input(session, extent, input); },
                 [&](auto& session) { editor.layout(session); }});

        if (!completed || !fs::is_regular_file(userConfigDir / "layout.ini") ||
            !fs::is_regular_file(userConfigDir / "recent.txt"))
        {
            std::cerr << "Studio cross check missing completed loop or shared user config files\n";
            return 1;
        }
        return result;
    }
}  // namespace

int runPlayRestart(bool write, const char* sceneFile);

int main(int argc, char** argv)
{
    if (argc == 6 && (std::string_view(argv[1]) == "studio-edit" || std::string_view(argv[1]) == "studio-check"))
    {
        try
        {
            return runStudioCrossCheck(argc, argv);
        }
        catch (const std::exception& e)
        {
            std::cerr << e.what() << "\n";
            return 1;
        }
    }
    if (argc != 3)
        return 2;
    const std::string_view mode(argv[1]);
    const std::string expectedPath = std::string(argv[2]) + ".expected.txt";
    int result = 0;
    try
    {
        if (mode == "write-play" || mode == "read-play")
            return runPlayRestart(mode == "write-play", argv[2]);
        Incubator::App::SessionOptions options;
        options.window.visible = false;
        options.window.width = 1280;
        options.window.height = 800;
        options.validation = Incubator::Render::RendererValidationMode::Required;
        const bool v15CrossMode =
            (mode == "studio-v15-write" || mode == "studio-v15-edit" || mode == "studio-v15-verify");
        if (v15CrossMode)
        {
            const auto engineRoot = std::filesystem::absolute("engine-assets").lexically_normal();
            const auto studioRoot = std::filesystem::absolute(Incubator::Utils::Utf8::toFsPath(argv[2])).lexically_normal();
            options.window.visible = true;
            options.engineAssetRoot = Incubator::Utils::Utf8::toUtf8String(engineRoot);
            options.projectAssetRoot = Incubator::Utils::Utf8::toUtf8String(studioRoot / "assets");
        }
        auto makeV15SetA = [] {
            Incubator::Render::ShadowSettings s;
            s.enabled = true;
            s.resolution = 2048;
            s.cascadeCount = 3;
            s.cascadeSplitLambda = 0.72f;
            s.cascadeBlendRatio = 0.25f;
            s.maxDistance = 42.0f;
            s.fitToBounds = true;
            s.depthBias = 0.0045f;
            s.normalBias = 0.025f;
            s.spotShadowResolution = 1024;
            s.spotShadowDepthBias = 0.003f;
            s.spotShadowNormalBias = 0.04f;
            return s;
        };
        auto makeV15SetB = [] {
            Incubator::Render::ShadowSettings s;
            s.enabled = false;
            s.resolution = 1024;
            s.cascadeCount = 2;
            s.cascadeSplitLambda = 0.60f;
            s.cascadeBlendRatio = 0.10f;
            s.maxDistance = 28.0f;
            s.fitToBounds = false;
            s.depthBias = 0.006f;
            s.normalBias = 0.015f;
            s.spotShadowResolution = 2048;
            s.spotShadowDepthBias = 0.004f;
            s.spotShadowNormalBias = 0.03f;
            return s;
        };
        Incubator::Editor::EditorApp app(options, std::filesystem::current_path() / "user-config");
        Incubator::Editor::EditorView editor;
        Incubator::Scene::EntityId tea{};
        int frame = 0;
        int v15Stage = 0;
        int v15Wait = 0;
        bool writeDone = false;

        app.run({[&](auto& session) {
                     if (v15CrossMode)
                     {
                         Incubator::Editor::EditorLaunchConfig launch;
                         const auto engineRoot = std::filesystem::absolute("engine-assets").lexically_normal();
                         const auto studioRoot =
                             std::filesystem::absolute(Incubator::Utils::Utf8::toFsPath(argv[2])).lexically_normal();
                         launch.startupScene =
                             Incubator::Utils::Utf8::toUtf8String(studioRoot / "scenes/studio.json");
                         launch.projectRoot = studioRoot;
                         launch.defaultStudioRoot = studioRoot;
                         launch.studioTemplateRoot = engineRoot / "templates/studio";
                         editor.initialize(session, launch);
                     }
                     else
                     {
                         editor.initialize(session, (mode == "read" || mode == "read-hierarchy") ? argv[2]
                                                                                               : "assets/scenes/mixed.json");
                     }
                     if (mode == "write")
                     {
                         Incubator::EditorTest::setSharedEditorScene(session, editor, false);
                         editor.controller().selectModel(true);
                         tea = editor.controller().createEntity(session);
                         session.scene().setName(tea, "茶壶 ## 一");
                         session.scene().setTransform(
                             tea, Incubator::Scene::Transform({0, 0, 0}, {1, 0, 0, 0}, {-0.1f, 0.2f, 0.1f}));
                         editor.controller().select(session, tea);
                     }
                     else if (mode == "read")
                     {
                         if (editor.controller().selected().valid() || editor.controller().isDirty() || editor.controller().canUndo() || editor.controller().canRedo() ||
                             editor.controller().gizmoMode() != Incubator::Editor::GizmoMode::Translate)
                         {
                             std::cerr << "Editor session state should reset on fresh restart\n";
                             result = 1;
                         }
                         Incubator::Scene::Transform expectedTea;
                         glm::vec3 p{}, s{};
                         glm::quat r{};
                         {
                             std::ifstream expectedIn(expectedPath);
                             if (!(expectedIn >> p.x >> p.y >> p.z >> r.w >> r.x >> r.y >> r.z >> s.x >> s.y >> s.z))
                             {
                                 std::cerr << "Missing expected transform file: " << expectedPath << "\n";
                                 result = 1;
                             }
                             expectedTea.setPosition(p);
                             expectedTea.setRotation(r);
                             expectedTea.setScale(s);
                         }
                         const auto d = Incubator::Scene::captureScene(session.scene(), session.clearColor());
                         const Incubator::Model::PrepareOptions expected{
                             Incubator::Render::TextureMipMode::FullChain,
                             {Incubator::Render::TextureFilter::Linear, Incubator::Render::TextureFilter::Linear,
                              Incubator::Render::MipFilter::Linear},
                             Incubator::Render::ShadingMode::Lambert};
                         auto expectedPbr = expected;
                         expectedPbr.shading = Incubator::Render::ShadingMode::Pbr;
                         if (d.entities.size() != 7 || !d.entities[0].model || !d.entities[2].model ||
                             !d.entities[3].model || d.entities[2].name != "茶壶 ## 一" ||
                             d.entities[3].name != "茶壶 ## 一 副本" || d.entities[4].name != "空 ### 对象" ||
                             d.entities[4].model || d.entities[4].visible || !d.entities[5].model ||
                             !d.entities[6].model ||
                             session.scene().entityAt(2).model != session.scene().entityAt(3).model ||
                             !expectNearTransform(d.entities[2].transform, expectedTea) ||
                             !expectNearTransform(d.entities[3].transform, expectedTea) ||
                             d.entities[2].transform.position().x <= 0.15f ||
                             std::abs(d.entities[2].transform.rotation().w) >= 0.999f ||
                             std::abs(d.entities[2].transform.scale().x - (-0.1f)) <= 0.01f ||
                             d.entities[5].model->path() != "models/restart-import/sculpture.obj" ||
                             d.entities[5].model != d.entities[6].model ||
                             session.scene().entityAt(5).model != session.scene().entityAt(6).model ||
                             d.entities[5].model->options() != expected ||
                             d.entities[0].model->path() != "models/avocado/gltf/avocado.gltf" ||
                             d.entities[2].model->path() != "models/utah_teapot/utah_teapot.obj" ||
                             d.entities[0].model->options() != expectedPbr ||
                             d.entities[2].model->options() != expected ||
                             d.camera.position() != glm::vec3(1, 2, 8) || d.camera.perspective().verticalFov != 0.9f ||
                             d.camera.perspective().nearPlane != 0.2f || d.camera.perspective().farPlane != 90 ||
                             d.lighting.direction != glm::vec3(0, -2, -3) ||
                             d.lighting.color != glm::vec3(0.2f, 0.6f, 0.8f) || d.lighting.intensity != 2 ||
                             d.lighting.ambient != 0.3f ||
                             d.display != (Incubator::Render::DisplaySettings{Incubator::Render::ToneMappingMode::Off, 2.25f}) ||
                             d.clearColor != std::array<float, 4>{0.2f, 0.3f, 0.4f, 0.5f})
                         {
                             std::cerr << "Restored scene verification failed\n";
                             result = 1;
                         }
                         session.requestExit();
                     }
                     else if (mode == "write-hierarchy")
                     {
                         const auto root = session.scene().entityAt(0).id;
                         const auto child1 = session.scene().entityAt(1).id;
                         editor.controller().selectModel(true);
                         const auto child2 = editor.controller().createEntity(session);
                         session.scene().setName(root, "RootGroup");
                         session.scene().setName(child1, "ChildItem");
                         session.scene().setName(child2, "ChildItem");
                         session.scene().setTransform(child1, Incubator::Scene::Transform({1.0f, 0.25f, 0.0f}));
                         session.scene().setTransform(child2, Incubator::Scene::Transform({-0.5f, 0.5f, 0.5f}));
                         if (!editor.controller().setParent(session, child1, root) ||
                             !editor.controller().setParent(session, child2, root))
                         {
                             std::cerr << "Failed to reparent children in write-hierarchy\n";
                             result = 1;
                         }
                         editor.controller().select(session, root);
                         editor.controller().operations().setTransform(
                             session.scene(), session.clearColor(),
                             Incubator::Scene::Transform(
                                 {1.2f, -0.3f, 0.4f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 1, 0)),
                                 {1.5f, 1.5f, 1.5f}));
                         const auto w1 = session.scene().worldMatrix(child1);
                         const auto w2 = session.scene().worldMatrix(child2);
                         if (!w1 || !w2)
                         {
                             std::cerr << "Missing worldMatrix in write-hierarchy\n";
                             result = 1;
                         }
                         else
                         {
                             std::ofstream expectedOut(expectedPath, std::ios::trunc);
                             expectedOut << std::setprecision(9);
                             for (const auto& mat : {*w1, *w2})
                                 for (int c = 0; c < 4; ++c)
                                     for (int r = 0; r < 4; ++r)
                                         expectedOut << mat[c][r] << ' ';
                             expectedOut << '\n';
                         }
                         if (!editor.controller().save(session, argv[2]) || editor.controller().isDirty())
                         {
                             std::cerr << editor.controller().message();
                             result = 1;
                         }
                         writeDone = true;
                         session.requestExit();
                     }
                     else if (mode == "read-hierarchy")
                     {
                         if (editor.controller().selected().valid() || editor.controller().isDirty() || editor.controller().canUndo() || editor.controller().canRedo())
                         {
                             std::cerr << "Editor session state should reset on fresh hierarchy restart\n";
                             result = 1;
                         }
                         const auto& scene = session.scene();
                         if (scene.entityCount() != 3 || scene.entityAt(0).parent.valid() ||
                             scene.entityAt(1).parent != scene.entityAt(0).id || scene.entityAt(2).parent != scene.entityAt(0).id ||
                             scene.entityAt(0).name != "RootGroup" || scene.entityAt(1).name != "ChildItem" ||
                             scene.entityAt(2).name != "ChildItem")
                         {
                             std::cerr << "Restored hierarchy structure mismatch\n";
                             result = 1;
                         }
                         else
                         {
                             std::array<glm::mat4, 2> expectedWorlds{};
                             std::ifstream expectedIn(expectedPath);
                             for (auto& mat : expectedWorlds)
                                 for (int c = 0; c < 4; ++c)
                                     for (int r = 0; r < 4; ++r)
                                         expectedIn >> mat[c][r];
                             if (!expectedIn)
                             {
                                 std::cerr << "Missing expected hierarchy matrices: " << expectedPath << "\n";
                                 result = 1;
                             }
                             else
                             {
                                 const auto w1 = session.scene().worldMatrix(scene.entityAt(1).id);
                                 const auto w2 = session.scene().worldMatrix(scene.entityAt(2).id);
                                 for (int idx = 0; idx < 2; ++idx)
                                 {
                                     const auto& actual = idx == 0 ? *w1 : *w2;
                                     for (int c = 0; c < 4; ++c)
                                         for (int r = 0; r < 4; ++r)
                                             if (std::abs(actual[c][r] - expectedWorlds[idx][c][r]) > 1e-4f)
                                             {
                                                 std::cerr << "Restored world matrix mismatch\n";
                                                 result = 1;
                                             }
                                 }
                             }
                         }
                         session.requestExit();
                     }
                     else if (mode == "studio-v15-write")
                     {
                         if (editor.controller().isDirty() || editor.controller().canUndo())
                         {
                             std::cerr << "studio-v15-write expected clean initial document\n";
                             result = 1;
                         }
                     }
                     else if (mode == "studio-v15-edit")
                     {
                         if (!(session.shadowSettings() == makeV15SetA()) || !session.iblEnabled() ||
                             !session.fxaaEnabled() || editor.controller().isDirty() ||
                             editor.controller().canUndo())
                         {
                             std::cerr << "studio-v15-edit did not restore Set A on startup\n";
                             result = 1;
                         }
                     }
                     else if (mode == "studio-v15-verify")
                     {
                         if (!(session.shadowSettings() == makeV15SetB()) || !session.iblEnabled() ||
                             session.fxaaEnabled() || editor.controller().isDirty() ||
                             editor.controller().canUndo())
                         {
                             std::cerr << "studio-v15-verify did not restore Set B on startup\n";
                             result = 1;
                         }
                     }
                     else
                     {
                         result = 2;
                         session.requestExit();
                     }
                 },
                 [&](auto& session, const auto&) {
                     if (v15CrossMode && !writeDone)
                     {
                         ++frame;
                         const auto stats = session.viewportStats();
                         const auto extent = session.sceneOutput().extent();
                         if (!stats.hasCompletedSample || extent.width == 0 || extent.height == 0)
                         {
                             if (frame > 200)
                             {
                                 std::cerr << mode << " timed out waiting for viewport sample\n";
                                 result = 1;
                                 session.requestExit();
                             }
                             return;
                         }
                         std::filesystem::create_directories("screenshots");
                         if (mode == "studio-v15-write")
                         {
                             if (v15Stage == 0)
                             {
                                 if (!editor.controller().setShadows(session, makeV15SetA()) ||
                                     !editor.controller().setIblEnabled(session, true) ||
                                     !editor.controller().setFxaaEnabled(session, true))
                                 {
                                     std::cerr << "Failed to apply Set A in studio-v15-write\n";
                                     result = 1;
                                     session.requestExit();
                                     return;
                                 }
                                 v15Wait = 0;
                                 v15Stage = 1;
                             }
                             else if (++v15Wait >= 4)
                             {
                                 if (!session.sceneOutput().fxaaEnabled() || stats.shadowDrawCount == 0)
                                 {
                                     std::cerr << "Set A GPU state inactive in studio-v15-write\n";
                                     result = 1;
                                 }
                                 if (!editor.exportScreenshot(session, "screenshots/cross-debug-write.png"))
                                 {
                                     std::cerr << "Failed to export cross-debug-write.png\n";
                                     result = 1;
                                 }
                                 if (!editor.controller().save(session) || editor.controller().isDirty())
                                 {
                                     std::cerr << "Failed to save studio.json in studio-v15-write: "
                                               << editor.controller().message() << "\n";
                                     result = 1;
                                 }
                                 writeDone = true;
                                 session.requestExit();
                             }
                         }
                         else if (mode == "studio-v15-edit")
                         {
                             if (v15Stage == 0)
                             {
                                 if (frame > 6 || !session.sceneOutput().fxaaEnabled() || stats.shadowDrawCount == 0)
                                 {
                                     std::cerr << "Set A did not take effect on first render in studio-v15-edit\n";
                                     result = 1;
                                 }
                                 if (!editor.exportScreenshot(session, "screenshots/cross-release-loaded.png"))
                                 {
                                     std::cerr << "Failed to export cross-release-loaded.png\n";
                                     result = 1;
                                 }
                                 if (!editor.controller().setShadows(session, makeV15SetB()) ||
                                     !editor.controller().setIblEnabled(session, true) ||
                                     !editor.controller().setFxaaEnabled(session, false))
                                 {
                                     std::cerr << "Failed to apply Set B in studio-v15-edit\n";
                                     result = 1;
                                     session.requestExit();
                                     return;
                                 }
                                 v15Wait = 0;
                                 v15Stage = 1;
                             }
                             else if (++v15Wait >= 4)
                             {
                                 if (session.sceneOutput().fxaaEnabled() || stats.shadowDrawCount != 0)
                                 {
                                     std::cerr << "Set B GPU state mismatch in studio-v15-edit\n";
                                     result = 1;
                                 }
                                 if (!editor.exportScreenshot(session, "screenshots/cross-release-edited.png"))
                                 {
                                     std::cerr << "Failed to export cross-release-edited.png\n";
                                     result = 1;
                                 }
                                 if (!editor.controller().save(session) || editor.controller().isDirty())
                                 {
                                     std::cerr << "Failed to save studio.json in studio-v15-edit: "
                                               << editor.controller().message() << "\n";
                                     result = 1;
                                 }
                                 writeDone = true;
                                 session.requestExit();
                             }
                         }
                         else
                         {
                             if (frame > 6 || session.sceneOutput().fxaaEnabled() || stats.shadowDrawCount != 0 ||
                                 !(session.shadowSettings() == makeV15SetB()) || !session.iblEnabled() ||
                                 session.fxaaEnabled())
                             {
                                 std::cerr << "Set B verification failed on first render in studio-v15-verify\n";
                                 result = 1;
                             }
                             if (!editor.exportScreenshot(session, "screenshots/cross-debug-verify.png"))
                             {
                                 std::cerr << "Failed to export cross-debug-verify.png\n";
                                 result = 1;
                             }
                             writeDone = true;
                             session.requestExit();
                         }
                         return;
                     }
                     if (mode != "write" || writeDone)
                         return;
                     ++frame;
                     const auto extent = session.sceneExtent();
                     const auto& region = session.viewportRegion();
                     if (frame < 4 || extent.width == 0 || extent.height == 0 || region.size.x <= 0 ||
                         region.size.y <= 0 || region.size.x > 1000)
                     {
                         if (frame > 200)
                         {
                             std::cerr << "Write pass timed out waiting for viewport: frame=" << frame
                                       << " extent=" << extent.width << "x" << extent.height
                                       << " region=" << region.size.x << "x" << region.size.y << "\n";
                             result = 1;
                             writeDone = true;
                             session.requestExit();
                         }
                         return;
                     }

                     // 1. 视口 Gizmo 平移（X 轴）
                     editor.controller().setGizmoMode(Incubator::Editor::GizmoMode::Translate);
                     const auto transGizmo =
                         Incubator::Editor::projectGizmo(session.scene(), tea, editor.controller().gizmoMode(), extent, region);
                     const auto xSeg = findAxisSegment(transGizmo, Incubator::Editor::GizmoAxis::X);
                     if (!xSeg)
                     {
                         std::cerr << "Missing translate X gizmo axis\n";
                         result = 1;
                         writeDone = true;
                         session.requestExit();
                         return;
                     }
                     const glm::vec2 xMid = (xSeg->start + xSeg->end) * 0.5f;
                     editor.input(session, extent, makeViewportInput(region, xMid, true, true, false));
                     editor.input(session, extent,
                                makeViewportInput(region, xMid + glm::vec2(80.0f, 0.0f), true, false, false));
                     editor.input(session, extent,
                                makeViewportInput(region, xMid + glm::vec2(80.0f, 0.0f), false, false, true));
                     const auto posAfterTranslate = session.scene().lookup(tea)->transform.position();
                     if (posAfterTranslate.x <= 0.15f)
                     {
                         std::cerr << "Gizmo translate did not move entity\n";
                         result = 1;
                     }

                     // 2. 视口 Gizmo 旋转（Z 轴圆环）并验证 Undo / Redo 闭环
                     editor.controller().setGizmoMode(Incubator::Editor::GizmoMode::Rotate);
                     const auto rotGizmo =
                         Incubator::Editor::projectGizmo(session.scene(), tea, editor.controller().gizmoMode(), extent, region);
                     const auto zRingSeg = findAxisSegment(rotGizmo, Incubator::Editor::GizmoAxis::Z);
                     if (!zRingSeg)
                     {
                         std::cerr << "Missing rotate Z gizmo ring\n";
                         result = 1;
                         writeDone = true;
                         session.requestExit();
                         return;
                     }
                     const glm::vec2 zRingPt = (zRingSeg->start + zRingSeg->end) * 0.5f;
                     const glm::vec2 zRingTangent = glm::normalize(zRingSeg->end - zRingSeg->start);
                     editor.input(session, extent, makeViewportInput(region, zRingPt, true, true, false));
                     editor.input(session, extent,
                                makeViewportInput(region, zRingPt + zRingTangent * 60.0f, true, false, false));
                     editor.input(session, extent,
                                makeViewportInput(region, zRingPt + zRingTangent * 60.0f, false, false, true));
                     const auto rotAfterDrag = session.scene().lookup(tea)->transform.rotation();
                     if (std::abs(rotAfterDrag.w) >= 0.999f || !editor.controller().undo(session) ||
                         std::abs(session.scene().lookup(tea)->transform.rotation().w) < 0.999f ||
                         !editor.controller().redo(session) ||
                         std::abs(glm::dot(session.scene().lookup(tea)->transform.rotation(), rotAfterDrag)) < 0.9999f)
                     {
                         std::cerr << "Gizmo rotate undo/redo roundtrip failed\n";
                         result = 1;
                     }

                     // 3. 视口 Gizmo 缩放（局部 X 轴）
                     editor.controller().setGizmoMode(Incubator::Editor::GizmoMode::Scale);
                     const auto scaleGizmo =
                         Incubator::Editor::projectGizmo(session.scene(), tea, editor.controller().gizmoMode(), extent, region);
                     const auto scaleXSeg = findAxisSegment(scaleGizmo, Incubator::Editor::GizmoAxis::X);
                     if (!scaleXSeg)
                     {
                         std::cerr << "Missing scale X gizmo axis\n";
                         result = 1;
                         writeDone = true;
                         session.requestExit();
                         return;
                     }
                     const glm::vec2 scaleXMid = (scaleXSeg->start + scaleXSeg->end) * 0.5f;
                     const glm::vec2 scaleXDir = glm::normalize(scaleXSeg->end - scaleXSeg->start);
                     editor.input(session, extent, makeViewportInput(region, scaleXMid, true, true, false));
                     editor.input(session, extent,
                                makeViewportInput(region, scaleXMid + scaleXDir * 70.0f, true, false, false));
                     editor.input(session, extent,
                                makeViewportInput(region, scaleXMid + scaleXDir * 70.0f, false, false, true));
                     const auto finalTeaTransform = session.scene().lookup(tea)->transform;
                     if (std::abs(finalTeaTransform.scale().x - (-0.1f)) <= 0.01f)
                     {
                         std::cerr << "Gizmo scale did not update entity scale\n";
                         result = 1;
                     }

                     // 4. 复制、临时删除与 Undo/Redo、空实体及隔离目录新模型导入共享
                     editor.controller().select(session, tea);
                     const auto teaCopy = editor.controller().duplicateSelected(session);
                     if (!teaCopy.valid())
                     {
                         std::cerr << "Duplicate failed\n";
                         result = 1;
                     }
                     const auto temp = editor.controller().createEntity(session);
                     editor.controller().select(session, temp);
                     editor.controller().deleteSelected(session);
                     if (!editor.controller().undo(session) || !session.scene().lookup(temp) || !editor.controller().redo(session) ||
                         session.scene().lookup(temp))
                     {
                         std::cerr << "Delete undo/redo failed\n";
                         result = 1;
                     }
                     session.scene().createEntity({}, Incubator::Scene::Transform({5, 6, 7}), false, "空 ### 对象");
                     std::filesystem::create_directories("assets/models/restart-import");
                     std::filesystem::copy_file("assets/models/utah_teapot/utah_teapot.obj",
                                                "assets/models/restart-import/sculpture.obj",
                                                std::filesystem::copy_options::overwrite_existing);
                     if (!editor.controller().addModel(session, "models/restart-import/sculpture.obj") ||
                         !editor.controller().addModel(session, "models/restart-import/sculpture.obj"))
                     {
                         std::cerr << editor.controller().message();
                         result = 1;
                     }
                     // 将 Avocado（scene.entityAt(0)）切换为 PBR 着色模式以验证跨进程持久化恢复。
                     editor.controller().select(session, session.scene().entityAt(0).id);
                     if (!editor.controller().setEntityShading(session, Incubator::Render::ShadingMode::Pbr))
                     {
                         std::cerr << "Failed to switch Avocado shading to PBR: " << editor.controller().message() << "\n";
                         result = 1;
                     }
                     session.scene().setCamera(Incubator::Scene::Camera({1, 2, 8}, {1, 0, 0, 0}, {0.9f, 0.2f, 90}));
                     session.scene().setLighting({{0, -2, -3}, {0.2f, 0.6f, 0.8f}, 2, 0.3f});
                     session.scene().setDisplay({Incubator::Render::ToneMappingMode::Off, 2.25f});
                     session.clearColor() = {0.2f, 0.3f, 0.4f, 0.5f};

                     {
                         std::ofstream expectedOut(expectedPath);
                         expectedOut << std::setprecision(9) << finalTeaTransform.position().x << ' '
                                     << finalTeaTransform.position().y << ' ' << finalTeaTransform.position().z << ' '
                                     << finalTeaTransform.rotation().w << ' ' << finalTeaTransform.rotation().x << ' '
                                     << finalTeaTransform.rotation().y << ' ' << finalTeaTransform.rotation().z << ' '
                                     << finalTeaTransform.scale().x << ' ' << finalTeaTransform.scale().y << ' '
                                     << finalTeaTransform.scale().z << '\n';
                     }
                     if (!editor.controller().save(session, argv[2]) || editor.controller().isDirty())
                     {
                         std::cerr << editor.controller().message();
                         result = 1;
                     }
                     else
                     {
                         std::ifstream savedIn(argv[2]);
                         const std::string json((std::istreambuf_iterator<char>(savedIn)),
                                                std::istreambuf_iterator<char>());
                         if (json.find("\"version\"") == std::string::npos ||
                             json.find("\"dirty\"") != std::string::npos ||
                             json.find("\"undo") != std::string::npos || json.find("\"redo") != std::string::npos ||
                             json.find("\"gizmo") != std::string::npos)
                         {
                             std::cerr << "Saved JSON contaminated with editor state\n";
                             result = 1;
                         }
                     }
                     writeDone = true;
                     session.requestExit();
                 },
                 [&](auto& session) { editor.ui(session); },
                 [&](auto& session) { editor.controller().cancelInteraction(session); },
                 [&](auto& session, auto extent, const auto& input) { editor.input(session, extent, input); },
                 [&](auto& session) { editor.layout(session); },
                 [&](auto& session) { editor.controller().requestClose(session); }});

        if ((mode == "write" || mode == "write-hierarchy" || v15CrossMode) && !writeDone)
        {
            std::cerr << "Write pass did not complete\n";
            result = 1;
        }
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what();
        return 1;
    }
    std::cout << mode << (result == 0 ? " succeeded\n" : " failed\n");
    return result;
}
