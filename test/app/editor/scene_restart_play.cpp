#include "app/editor/ui/editor_view.h"

#include <GLFW/glfw3.h>
#include <imgui_internal.h>
#include <spdlog/sinks/ostream_sink.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"
#include "test/support/script_fixture.h"

namespace
{
    using namespace Incubator;
    namespace fs = std::filesystem;

    void check(bool condition, const char* message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    const Scene::Transform LOCAL_CAMERA({0, 2, 5}, glm::angleAxis(glm::radians(-20.0f), glm::vec3(1, 0, 0)));

    void writeScene(Editor::EditorApp& app, Editor::EditorController& controller, const std::string& path)
    {
        const auto cube = controller.createPrimitive(app, Editor::PrimitiveKind::Cube);
        check(cube.valid(), "Cube creation failed");
        Scene::MaterialOverride material;
        material.materialSlot = 0;
        material.color = {0.8f, 0.2f, 0.1f};
        check(controller.setMaterialOverride(app, material), "Material override failed");
        auto& edits = controller.operations();
        check(edits.setEntityLight(app.scene(), app.clearColor(), cube, {}), "Light attachment failed");
        Incubator::Test::writeTestScript(app.assetSource().root(), "scripts/player.lua", R"lua(
local Player = {}
function Player:start(entity)
    self.speed = 3
end
function Player:update(dt)
    local x, z = Input.movement()
    self.entity:translate(x * self.speed * dt, 0, z * self.speed * dt)
end
return Player
)lua");
        Incubator::Test::writeTestScript(app.assetSource().root(), "scripts/spin.lua", R"lua(
local Spin = {}
function Spin:update(dt)
    self.entity:rotateY(dt)
end
return Spin
)lua");
        check(edits.setEntityScript(app.scene(), app.clearColor(), cube, "scripts/player.lua"),
              "Script attachment failed");
        const auto spinner = controller.createPrimitive(app, Editor::PrimitiveKind::Cube);
        check(spinner.valid(), "Spinner creation failed");
        check(edits.setTransform(app.scene(), app.clearColor(), Scene::Transform({3, 0, 0})),
              "Spinner transform failed");
        check(edits.setEntityScript(app.scene(), app.clearColor(), spinner, "scripts/spin.lua"),
              "Spinner script attachment failed");
        const auto camera = edits.createCamera(app.scene(), app.clearColor());
        check(controller.setParent(app, camera, cube), "Camera parenting failed");
        check(edits.setTransform(app.scene(), app.clearColor(), LOCAL_CAMERA), "Camera transform failed");
        check(controller.save(app, path), "Play scene save failed");
    }

    void press(const char* panel, const char* button)
    {
        auto* window = ImGui::FindWindowByName(panel);
        check(window != nullptr, panel);
        auto& ctx = *ImGui::GetCurrentContext();
        ctx.NavActivateId = ctx.NavActivateDownId = window->GetID(button);
    }

    void verifyRestart(Editor::EditorApp& app, Editor::EditorView& view, const std::string& path)
    {
        auto& controller = view.controller();
        auto& edits = controller.operations();
        const auto readFile = [&] {
            std::ifstream stream(Utils::Utf8::toFsPath(path), std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(stream), {});
        };
        const auto saved = readFile();
        check(!saved.empty(), "Missing saved play scene");
        const auto nextProject = fs::current_path() / "next-project";
        fs::create_directories(nextProject / "assets");
        fs::create_directories(nextProject / "scenes");
        auto* window = static_cast<GLFWwindow*>(app.window().getNativeHandle());
        const auto focus = glfwSetWindowFocusCallback(window, nullptr);
        glfwSetWindowFocusCallback(window, focus);
        check(focus != nullptr, "Missing focus callback");
        std::weak_ptr<const Model::PreparedModel> model;
        std::weak_ptr<const Model::PreparedMaterialOverride> material;
        Scene::EntityId cube, previousCopy;
        glm::vec3 start{}, moved{}, observer{};
        Render::FrameExtent originalExtent{};
        uint64_t revision = 0;
        int frame = 0;
        long modelRefs = 0, materialRefs = 0;
        uint32_t meshes = 0;
        double round1Dist = 0.0, round1Dt = 0.0;
        double round2Dist = 0.0, round2Dt = 0.0;
        Editor::Callbacks callbacks;
        callbacks.initialize = [&](auto& session) {
            Editor::EditorLaunchConfig launch;
            launch.projectRoot = fs::current_path();
            launch.startupScene = path;
            view.initialize(session, launch);
            const auto& scene = session.scene();
            check(scene.entityCount() == 3 && scene.primaryCamera().has_value(), "Camera missing after restart");
            const auto root = scene.entityAt(0);
            const auto spinner = scene.entityAt(1);
            const auto child = scene.entityAt(2);
            check(child.parent == root.id && child.camera && child.camera->primary &&
                      child.transform.matrix() == LOCAL_CAMERA.matrix(), "Child camera lost on reopen");
            check(root.model && root.light && root.script && root.materialOverrides.size() == 1 &&
                      root.materialOverrides.front().compiled, "Cube components missing after restart");
            check(spinner.model && spinner.script && spinner.script->path == "scripts/spin.lua",
                  "Spinner components missing after restart");
            model = root.model;
            material = root.materialOverrides.front().compiled;
            cube = root.id;
            start = root.transform.position();
            observer = scene.camera().position();
            controller.select(cube);
            check(controller.renameEntity(session, cube, "Unsaved player"), "Rename failed");
            check(controller.setVisible(session, cube, false) && controller.undo(session), "Redo setup failed");
            revision = edits.currentRevision();
        };
        callbacks.beginFrame = [&](auto& session) {
            ++frame;
            if (frame == 23 || frame == 24)
                focus(window, frame == 23 ? GLFW_FALSE : GLFW_TRUE);
            auto* game = view.beginFrame(session);
            const bool running = (frame >= 4 && frame <= 9) || (frame >= 12 && frame <= 19) ||
                                 (frame >= 22 && frame <= 25);
            check(bool(game) == running, "Unexpected Play state");
            if (frame == 3)
            {
                modelRefs = model.use_count();
                materialRefs = material.use_count();
                meshes = session.gpuMemoryStats().meshCount;
            }
            if (game)
            {
                const auto& scene = game->scene();
                const auto root = scene.entityAt(0);
                const auto spinner = scene.entityAt(1);
                const auto child = scene.entityAt(2);
                check(root.name == "Unsaved player" && root.model == model.lock() &&
                          root.materialOverrides.front().compiled == material.lock() &&
                          session.gpuMemoryStats().meshCount == meshes, "Play reloaded scene or duplicated GPU models");
                check(child.parent == root.id && child.transform.matrix() == LOCAL_CAMERA.matrix() &&
                          scene.camera().position() == root.transform.position() + LOCAL_CAMERA.position(),
                      "Child camera did not follow the player");
                if (frame == 4 || frame == 12 || frame == 22)
                {
                    check(root.id != previousCopy && root.id != cube && root.transform.position() == start,
                          "Previous session leaked into Play");
                    previousCopy = root.id;
                }
                if (frame == 6)
                {
                    moved = root.transform.position();
                    round1Dist = static_cast<double>(start.z - moved.z);
                    check(moved.z < start.z, "W did not move the player");
                    check(round1Dt > 0.0 && std::abs((round1Dist / round1Dt) - 3.0) < 0.1,
                          "Round 1 did not run at speed 3");
                    check(std::abs(glm::dot(spinner.transform.rotation(), glm::quat(1, 0, 0, 0))) < 0.999999f,
                          "Spinner did not rotate during Play");
                    // 运行期间在外部将速度改为 6，本轮应保持原速 3。
                    Incubator::Test::writeTestScript(session.assetSource().root(), "scripts/player.lua", R"lua(
local Player = {}
function Player:start(entity)
    self.speed = 6
end
function Player:update(dt)
    local x, z = Input.movement()
    self.entity:translate(x * self.speed * dt, 0, z * self.speed * dt)
end
return Player
)lua");
                }
                if (frame == 7 || frame == 8)
                    check(game->paused() && root.transform.position() == moved, "Pause changed position");
                if (frame == 9)
                    check(!game->paused() && root.transform.position() == moved, "Resume consumed idle time");
                if (frame == 14)
                {
                    round2Dist = static_cast<double>(start.z - root.transform.position().z);
                    check(round2Dt > 0.0 && std::abs((round2Dist / round2Dt) - 6.0) < 0.1,
                          "Round 2 did not reload speed 6");
                }
                if ((frame >= 16 && frame <= 19) || frame >= 24)
                    check(game->paused(), "Unavailable window did not keep Play paused");
            }
            if (frame == 10 || frame == 20 || frame == 26)
            {
                check(model.use_count() == modelRefs && material.use_count() == materialRefs,
                      "Stop retained model or material ownership");
                const auto& scene = session.scene();
                check(scene.lookup(cube)->transform.position() == start && scene.camera().position() == observer &&
                          scene.primaryCamera() && controller.selected() == cube && controller.isDirty() &&
                          edits.currentRevision() == revision && edits.canRedo() && readFile() == saved,
                      "Stop changed editing state or saved document");
            }
            return game;
        };
        callbacks.update = [&](auto& session, const auto&) {
            if (frame == 5 || frame == 6)
                ImGui::GetIO().AddKeyEvent(ImGuiKey_W, frame == 5);
            if (frame == 13 || frame == 14)
                ImGui::GetIO().AddKeyEvent(ImGuiKey_W, frame == 13);
            if (frame == 15 || frame == 16)
            {
                const bool minimize = frame == 15;
                if (minimize)
                {
                    originalExtent = session.sceneExtent();
                    glfwIconifyWindow(window);
                }
                else
                    glfwRestoreWindow(window);
                for (int i = 0; i < 100 && session.window().isIconified() != minimize; ++i)
                    glfwWaitEventsTimeout(0.005);
                check(session.window().isIconified() == minimize, "Window did not change iconic state");
                if (!minimize)
                    glfwSetWindowSize(window, 800, 480);
            }
            if (frame == 27)
            {
                check(controller.redo(session) && !session.scene().lookup(cube)->visible &&
                          controller.undo(session) && session.scene().lookup(cube)->visible, "History lost after Play");
                check(controller.requestSwitchProject(session, nextProject) &&
                          controller.pendingAction() == Editor::PendingAction::SwitchProject, "Missing dirty guard");
                controller.discardPendingAction(session);
            }
            if (frame == 30)
            {
                check(session.assetSource().root() == nextProject / "assets" && model.expired() && material.expired() &&
                          readFile() == saved, "Project switch retained old Play resources or changed the file");
                session.requestExit();
            }
        };
        callbacks.layout = [&](auto& session) {
            if (frame == 3 || frame == 11 || frame == 21)
                press("##toolbar", "Play");
            if (frame == 6)
                press("##play", "Pause");
            if (frame == 8)
                press("##play", "Resume");
            if (frame == 9 || frame == 19 || frame == 25)
                press("##play", "Stop");
            view.layout(session);
            if (frame == 18)
                check(session.sceneExtent().width && session.sceneExtent() != originalExtent, "Viewport not rebuilt");
        };
        callbacks.input = [&](auto& session, auto extent, const auto& input) {
            if (frame == 5)
                round1Dt = session.lastFrameTime().deltaSeconds();
            if (frame == 13)
                round2Dt = session.lastFrameTime().deltaSeconds();
            view.input(session, extent, input);
        };
        callbacks.ui = [&](auto& session) { view.ui(session); };
        callbacks.cancelInteraction = [&](auto& session) { view.cancelInteraction(session); };
        callbacks.closeRequested = [&](auto& session) { view.requestClose(session); };
        app.run(std::move(callbacks));
        check(frame == 30, "Unexpected early shutdown");
    }
}  // namespace

int runPlayRestart(bool write, const char* sceneFile)
{
    using namespace Incubator;
    const auto path = Utils::Utf8::toUtf8String(fs::absolute(sceneFile));
    std::ostringstream log;
    auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(log);
    sink->set_pattern("%l|%v");
    for (const auto* name : {"render", "render.vulkan"})
        Log::Registry::get(name).addSink(sink);
    {
        App::SessionOptions options;
        options.window.visible = !write;
        options.window.width = 960;
        options.window.height = 640;
        options.validation = Render::RendererValidationMode::Required;
        options.engineAssetRoot = Utils::Utf8::toUtf8String(Utils::Utf8::toFsPath(TEST_APP_DIR) / "assets");
        Editor::EditorApp app(options, fs::current_path() / "play-config");
        Editor::EditorView view;
        if (write)
        {
            view.initialize(app, "");
            writeScene(app, view.controller(), path);
        }
        else
            verifyRestart(app, view, path);
    }
    Log::Registry::reset();
    const auto messages = log.str();
    if (messages.find("validation: enabled") == std::string::npos || messages.find("warning|") != std::string::npos ||
        messages.find("error|") != std::string::npos)
        throw std::runtime_error(messages);
    std::cout << (write ? "write-play" : "read-play") << " succeeded\n";
    return 0;
}
