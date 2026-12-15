#include "app/common/app_session.h"

#include <gtest/gtest.h>
#include <spdlog/sinks/ostream_sink.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <vector>

#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/model/model_manager.h"
#include "runtime/model/model_reference.h"
#include "runtime/model/prepared_model.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/loader/float_texture_resource.h"
#include "runtime/resource/loader/texture_resource.h"
#include "runtime/resource/resource_manager.h"
#include "runtime/resource/resource_registry.h"
#include "support/hdr_fixture.h"

namespace
{
    using namespace Incubator;
    namespace fs = std::filesystem;

    void writeBinary(const fs::path& path, const std::vector<uint8_t>& bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    }

    void writeText(const fs::path& path, std::string_view text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        ASSERT_TRUE(output.good());
    }

    class AppSessionAssetRootsTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            previousCwd_ = fs::current_path();
            sandbox_ = fs::temp_directory_path() /
                       ("incubator-app-session-" +
                        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::remove_all(sandbox_);
            emptyCwd_ = sandbox_ / "empty-cwd";
            fs::create_directories(emptyCwd_);
            fs::current_path(emptyCwd_);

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
            fs::current_path(previousCwd_);
            std::error_code ec;
            fs::remove_all(sandbox_, ec);
        }

        fs::path previousCwd_;
        fs::path sandbox_;
        fs::path emptyCwd_;
        std::ostringstream messages_;
    };

    TEST_F(AppSessionAssetRootsTest, IsolatesEngineAndProjectAssetRootsAcrossSequentialSessions)
    {
        const fs::path fixtureAssets = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR);
        const fs::path engineRoot = sandbox_ / "engine-assets";
        const fs::path projectA = sandbox_ / "project-a/assets";
        const fs::path projectB = sandbox_ / "project-b/assets";

        fs::create_directories(emptyCwd_ / "assets");
        fs::copy(fixtureAssets / "fonts", emptyCwd_ / "assets/fonts", fs::copy_options::recursive);

        fs::create_directories(engineRoot / "textures");
        fs::create_directories(engineRoot / "models");
        fs::copy(fixtureAssets / "shaders", engineRoot / "shaders", fs::copy_options::recursive);
        fs::copy(fixtureAssets / "ibl", engineRoot / "ibl", fs::copy_options::recursive);
        fs::copy_file(fixtureAssets / "textures/reference_rgba.png", engineRoot / "textures/only_engine.png");
        fs::copy_file(fixtureAssets / "models/shadows/caster.obj", engineRoot / "models/only_engine.obj");

        const auto writeTexturedProp = [](const fs::path& root, float extent) {
            writeText(root / "models/prop.mtl", "newmtl prop_mat\nKd 1.0 1.0 1.0\nmap_Kd ../textures/shared.png\n");
            writeText(root / "models/prop.obj",
                      "mtllib prop.mtl\n"
                      "usemtl prop_mat\n"
                      "v 0 0 0\n"
                      "v " +
                          std::to_string(extent) +
                          " 0 0\n"
                          "v 0 " +
                          std::to_string(extent) +
                          " 0\n"
                          "vt 0 0\nvt 1 0\nvt 0 1\n"
                          "vn 0 0 1\n"
                          "f 1/1/1 2/2/1 3/3/1\n");
        };

        fs::create_directories(projectA / "textures");
        fs::create_directories(projectA / "models");
        fs::copy_file(fixtureAssets / "textures/reference_rgba.png", projectA / "textures/shared.png");
        fs::copy_file(fixtureAssets / "textures/reference_rgba.png", projectA / "textures/only_a.png");
        writeTexturedProp(projectA, 2.0f);
        fs::copy_file(fixtureAssets / "models/shadows/caster.obj", projectA / "models/only_a.obj");
        writeBinary(projectA / "env/custom.hdr", Incubator::Test::makeHdrFixture({160, 40, 20, 128}, {20, 40, 80, 128}));
        // 项目根同名冲突文件不得干扰引擎内置 IBL 和 Shader。
        writeText(projectA / "ibl/studio_irradiance.ktx", "invalid-project-ibl");
        writeText(projectA / "shaders/forward.vert.spv", "invalid-project-shader");

        fs::create_directories(projectB / "textures");
        fs::create_directories(projectB / "models");
        fs::copy_file(fixtureAssets / "textures/direction_rgba.png", projectB / "textures/shared.png");
        writeTexturedProp(projectB, 0.5f);
        writeBinary(projectB / "env/custom.hdr", Incubator::Test::makeHdrFixture({20, 80, 180, 128}, {10, 30, 60, 128}));

        auto makeOptions = [&](const fs::path& projectRoot) {
            App::SessionOptions options;
            options.window.width = 640;
            options.window.height = 480;
            options.window.visible = false;
            options.validation = Render::RendererValidationMode::Required;
            options.engineAssetRoot = Utils::Utf8::toUtf8String(engineRoot);
            options.projectAssetRoot = Utils::Utf8::toUtf8String(projectRoot);
            return options;
        };

        std::vector<uint8_t> projectAPixels;
        {
            App::AppSession sessionA("SessionA", makeOptions(projectA), FileIO::createPlatformFileIO());
            EXPECT_EQ(sessionA.engineAssetSource().root(), engineRoot.lexically_normal());
            EXPECT_EQ(sessionA.assetSource().root(), projectA.lexically_normal());

            {
                const auto sharedHold = Resource::ResourceManager::instance().hold<Resource::TextureResource>(
                    Resource::ResourceType::TEXTURE, "textures/shared.png");
                ASSERT_TRUE(sharedHold);
                projectAPixels = sharedHold.get<Resource::TextureResource>()->pixels();
                EXPECT_FALSE(projectAPixels.empty());
            }

            // 引擎只读通道与项目纹理互不干扰，且项目缺失文件不回退到引擎根。
            EXPECT_FALSE(Resource::ResourceManager::instance().hold<Resource::TextureResource>(
                Resource::ResourceType::TEXTURE, "textures/only_engine.png"));
            {
                Model::ModelManager models(sessionA.renderer());
                auto propA = models.resolve(Model::ModelReference("models/prop.obj"));
                ASSERT_NE(propA, nullptr);
                ASSERT_TRUE(propA->bounds().has_value());
                EXPECT_FLOAT_EQ(propA->bounds()->max.x, 2.0f);
                sessionA.scene().createEntity(std::move(propA));
                EXPECT_THROW(models.resolve(Model::ModelReference("models/only_engine.obj")), Error::Exception);
            }

            sessionA.scene().setIblEnabled(true);
            sessionA.scene().setEnvironmentPath("");
            App::SessionCallbacks<App::AppSession> callbacks;
            int frames = 0;
            callbacks.update = [&](auto& app, const auto&) {
                ++frames;
                if (frames == 1)
                {
                    app.scene().setEnvironmentPath("env/custom.hdr");
                }
                else if (frames >= 3)
                {
                    app.window().setShouldClose(true);
                }
            };
            sessionA.run(sessionA, callbacks);
            EXPECT_GE(frames, 3);
        }

        // 不清空 ResourceRegistry，连续切换新项目根并验证无旧项目资产残留或回退。
        {
            App::AppSession sessionB("SessionB", makeOptions(projectB), FileIO::createPlatformFileIO());
            EXPECT_EQ(sessionB.engineAssetSource().root(), engineRoot.lexically_normal());
            EXPECT_EQ(sessionB.assetSource().root(), projectB.lexically_normal());

            {
                const auto sharedHold = Resource::ResourceManager::instance().hold<Resource::TextureResource>(
                    Resource::ResourceType::TEXTURE, "textures/shared.png");
                ASSERT_TRUE(sharedHold);
                EXPECT_NE(sharedHold.get<Resource::TextureResource>()->pixels(), projectAPixels);
            }

            EXPECT_FALSE(Resource::ResourceManager::instance().hold<Resource::TextureResource>(
                Resource::ResourceType::TEXTURE, "textures/only_a.png"));
            EXPECT_FALSE(Resource::ResourceManager::instance().hold<Resource::TextureResource>(
                Resource::ResourceType::TEXTURE, "textures/only_engine.png"));
            {
                Model::ModelManager models(sessionB.renderer());
                auto propB = models.resolve(Model::ModelReference("models/prop.obj"));
                ASSERT_NE(propB, nullptr);
                ASSERT_TRUE(propB->bounds().has_value());
                EXPECT_FLOAT_EQ(propB->bounds()->max.x, 0.5f);
                sessionB.scene().createEntity(std::move(propB));
                EXPECT_THROW(models.resolve(Model::ModelReference("models/only_a.obj")), Error::Exception);
                EXPECT_THROW(models.resolve(Model::ModelReference("models/only_engine.obj")), Error::Exception);
            }

            sessionB.scene().setIblEnabled(true);
            sessionB.scene().setEnvironmentPath("");
            App::SessionCallbacks<App::AppSession> callbacks;
            int frames = 0;
            callbacks.update = [&](auto& app, const auto&) {
                ++frames;
                if (frames == 1)
                {
                    app.scene().setEnvironmentPath("env/custom.hdr");
                }
                else if (frames >= 3)
                {
                    app.window().setShouldClose(true);
                }
            };
            sessionB.run(sessionB, callbacks);
            EXPECT_GE(frames, 3);
        }
    }
}  // namespace
