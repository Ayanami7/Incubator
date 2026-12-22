#include <GLFW/glfw3.h>
#include <gtest/gtest.h>
#include <imgui_internal.h>
#include <spdlog/sinks/ostream_sink.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "app/common/startup_config.h"
#include "examples/demo/showcase.h"
#include "runtime/core/log/logger.h"
#ifdef _WIN32
#include <cstdlib>
#endif
#include "runtime/core/utils/utf8.h"
#include "runtime/resource/resource_manager.h"
#include "runtime/resource/resource_registry.h"
#include "test/support/window_capture.h"

namespace
{
    using namespace Incubator;
    namespace fs = std::filesystem;

    class DemoShowcaseTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            previous_ = fs::current_path();
            const auto sandbox =
                previous_ / "review/demo-showcase" / ::testing::UnitTest::GetInstance()->current_test_info()->name();
            fs::remove_all(sandbox);
            fs::create_directories(sandbox);
            fs::copy(Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR), sandbox / "assets",
                     fs::copy_options::recursive);
            fs::current_path(sandbox);
            auto& manager = Resource::ResourceManager::instance();
            manager.reset();
            Resource::ResourceRegistry::instance().clear();
            manager.bindAssetSource(nullptr);
            Log::Registry::reset();
            auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(messages_);
            sink->set_pattern("%l|%v");
            for (const auto* name : {"render", "render.vulkan"})
                Log::Registry::get(name).addSink(sink);
        }
        void TearDown() override
        {
            EXPECT_FALSE(Resource::ResourceRegistry::instance().hasLiveResources());
            EXPECT_TRUE(Resource::ResourceManager::instance().loadersEmpty());
            EXPECT_EQ(Resource::ResourceManager::instance().assetSource(), nullptr);
            EXPECT_NE(messages_.str().find("validation: enabled"), std::string::npos);
            EXPECT_EQ(messages_.str().find("warning|"), std::string::npos) << messages_.str();
            EXPECT_EQ(messages_.str().find("error|"), std::string::npos) << messages_.str();
            Log::Registry::reset();
            Resource::ResourceRegistry::instance().clear();
            fs::current_path(previous_);
        }
        App::SessionOptions options(bool visible = false)
        {
            App::SessionOptions result;
            result.window.width = 800;
            result.window.height = 600;
            result.window.visible = visible;
            result.validation = Render::RendererValidationMode::Required;
            return result;
        }
        fs::path previous_;
        std::ostringstream messages_;
    };

    TEST_F(DemoShowcaseTest, StaticSceneCameraLightingAndShadowControlsKeepModelSharing)
    {
        Demo::DemoApp app(options());
        auto showcase = std::make_shared<Demo::Showcase>();
        auto callbacks = Demo::makeCallbacks("assets/scenes/shadows.json");
        callbacks.initialize = [showcase](auto& session) { showcase->initialize(session, "assets/scenes/shadows.json"); };
        callbacks.layout = [showcase](auto& session) { showcase->layout(session); };
        callbacks.input = [showcase](auto& session, auto extent, const auto& input) {
            showcase->input(session, extent, input);
        };
        callbacks.cancelInteraction = [showcase](auto&) { showcase->cancelInteraction(); };
        int updates = 0, uiFrames = 0;
        std::vector<std::shared_ptr<const Model::PreparedModel>> models;
        callbacks.update = [&](auto& session, const auto&) {
            if (++updates == 7)
                session.requestExit();
        };
        callbacks.ui = [&](auto& session) {
            ++uiFrames;
            const auto& scene = session.scene();
            ASSERT_EQ(scene.entityCount(), 3u);
            if (models.empty())
                for (size_t index = 0; index < scene.entityCount(); ++index)
                    models.push_back(scene.entityAt(index).model);
            const auto camera = session.scene().camera();
            App::UiInput input;
            input.scroll.y = 1;
            showcase->input(session, session.sceneExtent(), input);
            EXPECT_NE(session.scene().camera().position(), camera.position());
            showcase->resetCamera(session);
            EXPECT_EQ(session.scene().camera().position(), camera.position());
            auto light = session.scene().lighting();
            light.intensity = 0.75f;
            session.scene().setLighting(light);
            auto shadows = session.scene().shadows();
            shadows.enabled = (uiFrames % 2) != 0;
            shadows.depthBias = 0.002f;
            session.scene().setShadows(shadows);
            if (uiFrames == 3)
            {
                auto* controls = ImGui::FindWindowByName("Demo controls");
                ASSERT_NE(controls, nullptr);
                controls->StateStorage.SetInt(controls->GetID("Shadow bias"), 1);
            }
            showcase->ui(session);
            EXPECT_EQ(ImGui::FindWindowByName("Objects"), nullptr);
            EXPECT_EQ(ImGui::FindWindowByName("Properties"), nullptr);
            EXPECT_FLOAT_EQ(session.scene().lighting().intensity, 0.75f);
            for (size_t i = 0; i < models.size(); ++i)
                EXPECT_EQ(scene.entityAt(i).model, models[i]);
        };
        app.run(std::move(callbacks));
        EXPECT_FALSE(Resource::ResourceRegistry::instance()
                         .lookup(Resource::ResourceType::SHADER, "shaders/fxaa.frag.spv")
                         .valid());
        EXPECT_GE(uiFrames, 5);
        for (const auto& model : models)
            EXPECT_FALSE(model->meshes()[0].valid());
    }

    TEST_F(DemoShowcaseTest, ViewportRestoresAfterMinimizeAndDoesNotWriteEditorLayout)
    {
        fs::path realUserConfig;
#ifdef _WIN32
        if (const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA"))
            realUserConfig = fs::path(localAppData) / "Incubator";
#endif
        std::error_code ec;
        const fs::path realLayout = realUserConfig / "layout.ini";
        const fs::path realRecent = realUserConfig / "recent.txt";
        const bool hadRealLayout = !realUserConfig.empty() && fs::exists(realLayout, ec);
        const bool hadRealRecent = !realUserConfig.empty() && fs::exists(realRecent, ec);
        const auto layoutTime = hadRealLayout ? std::optional(fs::last_write_time(realLayout, ec)) : std::nullopt;
        const auto recentTime = hadRealRecent ? std::optional(fs::last_write_time(realRecent, ec)) : std::nullopt;

        {
            std::ofstream editorLayout("incubator-editor-layout.ini");
            editorLayout << "editor layout sentinel";
        }
        Demo::DemoApp app(options(true));
        auto callbacks = Demo::makeCallbacks("assets/scenes/shadows.json");
        int updates = 0;
        callbacks.update = [&](auto& session, const auto&) {
            auto* window = static_cast<GLFWwindow*>(session.window().getNativeHandle());
            ++updates;
            if (updates == 2)
                glfwIconifyWindow(window);
            if (updates == 5)
            {
                EXPECT_TRUE(session.window().isIconified());
                glfwRestoreWindow(window);
                glfwSetWindowSize(window, 960, 540);
            }
            if (updates >= 8)
            {
                EXPECT_FALSE(session.window().isIconified());
                EXPECT_GT(session.sceneExtent().width, 800u);
                session.requestExit();
            }
        };
        const auto ui = callbacks.ui;
        callbacks.ui = [&](auto& session) {
            EXPECT_EQ(ImGui::GetIO().IniFilename, nullptr);
            ui(session);
            glfwWaitEventsTimeout(0.02);
        };
        app.run(std::move(callbacks));
        std::ifstream input("incubator-editor-layout.ini");
        std::string saved;
        std::getline(input, saved);
        EXPECT_EQ(saved, "editor layout sentinel");
        EXPECT_FALSE(fs::exists("incubator-editor-recent.txt"));
        if (!realUserConfig.empty())
        {
            EXPECT_EQ(fs::exists(realLayout, ec), hadRealLayout);
            EXPECT_EQ(fs::exists(realRecent, ec), hadRealRecent);
            if (hadRealLayout && layoutTime)
                EXPECT_EQ(fs::last_write_time(realLayout, ec), *layoutTime);
            if (hadRealRecent && recentTime)
                EXPECT_EQ(fs::last_write_time(realRecent, ec), *recentTime);
        }
    }

    TEST_F(DemoShowcaseTest, FailedInitializationAndCallbackExceptionCloseOwnedSession)
    {
        Demo::DemoApp app(options());
        EXPECT_THROW(app.run(Demo::makeCallbacks("missing-scene.json")), Error::Exception);
        EXPECT_FALSE(app.isOpen());
    }

    TEST_F(DemoShowcaseTest, LoadsBuiltInStudioTemplateReadOnlyWithoutTouchingUserData)
    {
        const fs::path appDir = Utils::Utf8::toFsPath(TEST_APP_DIR);
        const fs::path studioTemplate = appDir / "assets/templates/studio";
        const fs::path templateScene = studioTemplate / "scenes/studio.json";
        ASSERT_TRUE(fs::is_regular_file(templateScene));
        const auto templateTimeBefore = fs::last_write_time(templateScene);

        fs::path realUserConfig;
#ifdef _WIN32
        if (const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA"))
            realUserConfig = fs::path(localAppData) / "Incubator";
#endif
        std::error_code ec;
        const bool hadUserConfig = !realUserConfig.empty() && fs::exists(realUserConfig, ec);

        auto cfg = options();
        cfg.window.width = 1280;
        cfg.window.height = 720;
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(appDir / "assets");
        cfg.projectAssetRoot =
            Utils::Utf8::toUtf8String(App::deriveProjectRootFromSceneFile(templateScene) / "assets");

        Demo::DemoApp app(cfg);
        auto callbacks = Demo::makeCallbacks(Utils::Utf8::toUtf8String(templateScene));
        int frames = 0;
        callbacks.update = [&](auto& session, const auto&) {
            if (++frames >= 5)
            {
                EXPECT_EQ(session.scene().entityCount(), 5u);
                EXPECT_EQ(session.scene().lightCount(), 2u);
                EXPECT_TRUE(session.scene().iblEnabled());
                EXPECT_TRUE(session.scene().fxaaEnabled());
                EXPECT_TRUE(session.shadowSettings().enabled);
                const auto captured = session.renderer().captureLastSceneViewport();
                ASSERT_TRUE(captured.has_value());
                EXPECT_GT(captured->extent.width, 0u);
                EXPECT_GT(captured->extent.height, 0u);
                WindowCapture::save(
                    {int(captured->extent.width), int(captured->extent.height), captured->rgba8},
                    "review/demo-studio-1280x720.ppm");
                session.requestExit();
            }
        };
        app.run(std::move(callbacks));
        EXPECT_GE(frames, 4);
        EXPECT_TRUE(fs::is_regular_file(fs::current_path() / "review/demo-studio-1280x720.ppm"));
        EXPECT_EQ(fs::last_write_time(templateScene), templateTimeBefore);
        if (!realUserConfig.empty() && !hadUserConfig)
            EXPECT_FALSE(fs::exists(realUserConfig, ec));
    }

    TEST_F(DemoShowcaseTest, MissingTemplateSceneLogsErrorThrowsAndLeavesUserDataUntouched)
    {
        std::ostringstream demoMessages;
        auto demoSink = std::make_shared<spdlog::sinks::ostream_sink_mt>(demoMessages);
        demoSink->set_pattern("%l|%v");
        auto demoLogger = Log::Registry::get("demo");
        demoLogger.addSink(demoSink);

        fs::path realUserConfig;
        fs::path realDocumentsStudio;
#ifdef _WIN32
        if (const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA"))
            realUserConfig = fs::path(localAppData) / "Incubator";
        if (const wchar_t* userProfile = _wgetenv(L"USERPROFILE"))
            realDocumentsStudio = fs::path(userProfile) / "Documents" / "Incubator" / "Studio";
#endif
        std::error_code ec;
        const bool hadUserConfig = !realUserConfig.empty() && fs::exists(realUserConfig, ec);
        const bool hadStudioDoc = !realDocumentsStudio.empty() && fs::exists(realDocumentsStudio, ec);

        const fs::path appDir = Utils::Utf8::toFsPath(TEST_APP_DIR);
        const fs::path missingTemplate = fs::current_path() / "missing_templates/studio/scenes/studio.json";
        auto cfg = options();
        cfg.engineAssetRoot = Utils::Utf8::toUtf8String(appDir / "assets");
        cfg.projectAssetRoot = Utils::Utf8::toUtf8String(missingTemplate.parent_path().parent_path() / "assets");

        {
            Demo::DemoApp app(cfg);
            EXPECT_THROW(app.run(Demo::makeCallbacks(Utils::Utf8::toUtf8String(missingTemplate))), Error::Exception);
            EXPECT_FALSE(app.isOpen());
        }

        EXPECT_NE(demoMessages.str().find("error|"), std::string::npos) << demoMessages.str();
        EXPECT_NE(demoMessages.str().find("missing; Demo cannot start"), std::string::npos) << demoMessages.str();
        if (!realUserConfig.empty() && !hadUserConfig)
            EXPECT_FALSE(fs::exists(realUserConfig, ec));
        if (!realDocumentsStudio.empty() && !hadStudioDoc)
            EXPECT_FALSE(fs::exists(realDocumentsStudio, ec));
    }
}  // namespace
