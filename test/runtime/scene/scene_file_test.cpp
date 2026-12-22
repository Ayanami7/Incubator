#include "runtime/scene/scene_file.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/scene/detail/scene_file_lights.h"
#include "runtime/scene/scene.h"
#include "runtime/scene/scene_frame.h"
#include "runtime/scene/scene_rebuild.h"

namespace
{
    using namespace Incubator;
    namespace Fio = Incubator::FileIO;
    Scene::SceneDescription sample()
    {
        Scene::SceneDescription d;
        Model::PrepareOptions o{
            Render::TextureMipMode::FullChain,
            {Render::TextureFilter::Linear, Render::TextureFilter::Nearest, Render::MipFilter::Linear},
            Render::ShadingMode::Lambert};
        d.entities.push_back({Model::ModelReference("models/兔子/模型.gltf", o),
                              Scene::Transform({1.25f, -2, 3}, {2, 1, 0, 3}, {0, -2, 4}), false});
        d.entities.push_back({std::nullopt, Scene::Transform{}, true});
        d.entities[0].name = "兔子 ## 中文";
        d.entities[1].name = "### 空实体";
        d.camera = Scene::Camera({3, 4, 5}, {2, 0, 1, 3}, {0.9f, 0.2f, 200});
        d.lighting = {{0, -2, -4}, {0.2f, 0.5f, 0.8f}, 2.25f, 0.3f};
        d.display = {Render::ToneMappingMode::Off, 1.5f};
        d.clearColor = {0.1f, 0.2f, 0.3f, 0.4f};
        return d;
    }
    void compare(const Scene::SceneDescription& a, const Scene::SceneDescription& b)
    {
        ASSERT_EQ(a.entities.size(), b.entities.size());
        for (size_t i = 0; i < a.entities.size(); ++i)
        {
            EXPECT_EQ(a.entities[i].model, b.entities[i].model);
            EXPECT_EQ(a.entities[i].visible, b.entities[i].visible);
            EXPECT_EQ(a.entities[i].name, b.entities[i].name);
            EXPECT_EQ(a.entities[i].parent, b.entities[i].parent);
            EXPECT_EQ(a.entities[i].materialOverrides, b.entities[i].materialOverrides);
            EXPECT_EQ(a.entities[i].transform.position(), b.entities[i].transform.position());
            EXPECT_EQ(a.entities[i].transform.scale(), b.entities[i].transform.scale());
            EXPECT_NEAR(std::abs(glm::dot(a.entities[i].transform.rotation(), b.entities[i].transform.rotation())), 1,
                        1e-5);
        }
        EXPECT_EQ(a.camera.position(), b.camera.position());
        EXPECT_NEAR(std::abs(glm::dot(a.camera.rotation(), b.camera.rotation())), 1, 1e-5);
        EXPECT_FLOAT_EQ(a.camera.perspective().verticalFov, b.camera.perspective().verticalFov);
        EXPECT_FLOAT_EQ(a.camera.perspective().nearPlane, b.camera.perspective().nearPlane);
        EXPECT_FLOAT_EQ(a.camera.perspective().farPlane, b.camera.perspective().farPlane);
        EXPECT_EQ(a.lighting, b.lighting);
        EXPECT_EQ(a.display, b.display);
        EXPECT_EQ(a.shadows, b.shadows);
        EXPECT_EQ(a.iblEnabled, b.iblEnabled);
        EXPECT_EQ(a.fxaaEnabled, b.fxaaEnabled);
        EXPECT_EQ(a.clearColor, b.clearColor);
    }
    TEST(SceneFileTest, RoundTripAndAllOptions)
    {
        auto d = sample();
        compare(d, Scene::decodeScene(Scene::encodeScene(d)));
        for (auto mip : {Render::TextureMipMode::BaseLevel, Render::TextureMipMode::FullChain})
            for (auto min : {Render::TextureFilter::Nearest, Render::TextureFilter::Linear})
                for (auto mag : {Render::TextureFilter::Nearest, Render::TextureFilter::Linear})
                    for (auto filter :
                         {Render::MipFilter::BaseLevel, Render::MipFilter::Nearest, Render::MipFilter::Linear})
                        for (auto shade : {Render::ShadingMode::Unlit, Render::ShadingMode::Lambert})
                        {
                            d.entities[0].model =
                                Model::ModelReference("models/a.gltf", {mip, {min, mag, filter}, shade});
                            compare(d, Scene::decodeScene(Scene::encodeScene(d)));
                        }
        d.entities.clear();
        compare(d, Scene::decodeScene(Scene::encodeScene(d)));
    }
    TEST(SceneFileTest, RejectsInvalidJsonWithContext)
    {
        const auto valid = Scene::encodeScene(sample());
        auto check = [&](std::string json, std::string_view context) {
            try
            {
                (void)Scene::decodeScene(json);
                FAIL() << "accepted " << json;
            }
            catch (const Error::Exception& e)
            {
                EXPECT_EQ(e.code(), Error::Code::IO);
                EXPECT_NE(e.message().find(context), std::string::npos) << e.message();
            }
        };
        auto replace = [&](std::string from, std::string to) {
            auto text = valid;
            auto at = text.find(from);
            EXPECT_NE(at, std::string::npos);
            if (at != std::string::npos)
                text.replace(at, from.size(), to);
            return text;
        };
        check(replace("\"version\": 1", "\"version\": 2"), "version");
        check(replace("\"version\": 1", "\"version\": 1.0"), "version");
        check(replace("\"minorVersion\": 6", "\"minorVersion\": 8"), "minorVersion");
        check(replace("\"minorVersion\": 6", "\"minorVersion\": -1"), "minorVersion");
        check(replace("\"minorVersion\": 6", "\"minorVersion\": 1.0"), "minorVersion");
        check(replace("\"visible\": false", "\"visible\": 0"), "visible");
        check(replace("\"name\": \"兔子 ## 中文\"", "\"name\": 42"), "entities[0].name");
        check(replace("\"name\": \"兔子 ## 中文\"", "\"name\": \"bad\\u0000name\""), "entities[0].name");
        auto legacy = valid;
        const auto nameAt = legacy.find("\"name\": \"兔子 ## 中文\",");
        ASSERT_NE(nameAt, std::string::npos);
        legacy.erase(nameAt, std::string("\"name\": \"兔子 ## 中文\",").size());
        EXPECT_TRUE(Scene::decodeScene(legacy).entities[0].name.empty());
        auto invalid = sample();
        invalid.entities[0].name = std::string("\xff", 1);
        EXPECT_THROW(Scene::encodeScene(invalid), Error::Exception);
        check(replace("\"mipMode\": \"fullChain\"", "\"mipMode\": \"other\""), "mipMode");
        check(replace("\"path\": \"models/兔子/模型.gltf\"", "\"path\": \"bad\\u0000path\""), "path");
        check(replace("\"clearColor\"", "\"missing\""), "clearColor");
        check(valid + "{}", "JSON");
        check(valid.substr(0, valid.size() - 1), "JSON");
        check(std::string("\xff", 1), "JSON");
        const std::string simple =
            R"({"version":1,"entities":[],"camera":{"position":[0,0,0],"rotation":[0,0,0,1],"perspective":{"verticalFov":0.8,"nearPlane":0.1,"farPlane":10}},"lighting":{"direction":[0,0,-1],"color":[1,1,1],"intensity":1,"ambient":0.1},"display":{"toneMapping":"reinhard","exposureEv":0},"clearColor":[0,0,0,1]})";
        auto bad = [&](std::string from, std::string to, std::string_view field) {
            auto text = simple;
            const auto at = text.find(from);
            ASSERT_NE(at, std::string::npos);
            text.replace(at, from.size(), to);
            check(text, field);
        };
        bad("[0,0,0]", "[0,0]", "position");
        bad("[0,0,0,1]", "[0,0,0,0]", "camera");
        bad("\"verticalFov\":0.8", "\"verticalFov\":1e100", "verticalFov");
        bad("\"direction\":[0,0,-1]", "\"direction\":[0,0,0]", "lighting");
        bad("\"display\":{\"toneMapping\":\"reinhard\",\"exposureEv\":0},", "", "display");
        bad("\"toneMapping\":\"reinhard\",", "", "display.toneMapping");
        bad(",\"exposureEv\":0", "", "display.exposureEv");
        bad("\"toneMapping\":\"reinhard\"", "\"toneMapping\":\"aces\"", "display.toneMapping");
        bad("\"exposureEv\":0", "\"exposureEv\":\"0\"", "display.exposureEv");
        bad("\"exposureEv\":0", "\"exposureEv\":1e100", "display.exposureEv");
        bad("\"exposureEv\":0", "\"exposureEv\":-8.1", "display.exposureEv");
        bad("\"exposureEv\":0", "\"exposureEv\":8.1", "display.exposureEv");
        bad("\"clearColor\":[0,0,0,1]", "\"clearColor\":[0,0,0,2]", "clearColor");
        auto unknown = valid;
        unknown.insert(1, "\"extra\": true,");
        compare(sample(), Scene::decodeScene(unknown));
    }
    struct State
    {
        std::string data;
        size_t pos = 0;
        size_t chunk = 3;
        bool zero = false, failRead = false, failWrite = false, failFlush = false, stopAfterChunk = false;
        int opens = 0;
    };
    class Handle final : public Fio::FileHandle
    {
    public:
        explicit Handle(State& state) : s(state) {}
        bool isValid() const override
        {
            return true;
        }
        size_t read(std::span<uint8_t> out) override
        {
            if (s.failRead)
                throw Error::Exception(Error::Code::IO, "read failure");
            if (s.zero)
                return 0;
            auto n = std::min({out.size(), s.chunk, s.data.size() - s.pos});
            std::copy_n(s.data.data() + s.pos, n, out.data());
            s.pos += n;
            return n;
        }
        size_t write(std::span<const uint8_t> in) override
        {
            if (s.failWrite)
                throw Error::Exception(Error::Code::IO, "write failure");
            if (s.zero || (s.stopAfterChunk && !s.data.empty()))
                return 0;
            auto n = std::min(in.size(), s.chunk);
            s.data.append(reinterpret_cast<const char*>(in.data()), n);
            return n;
        }
        size_t seek(int64_t, Fio::SeekOrigin) override
        {
            return 0;
        }
        uint64_t tell() const override
        {
            return s.pos;
        }
        uint64_t size() const override
        {
            return s.data.size();
        }
        void close() override {}
        void flush() override
        {
            if (s.failFlush)
                throw Error::Exception(Error::Code::IO, "flush failure");
        }

    private:
        State& s;
    };
    class MemoryIO final : public Fio::FileIO
    {
    public:
        State state;
        std::optional<State> temporary;
        bool failReplace = false;
        bool exists(const std::filesystem::path&) override
        {
            return false;
        }
        uint64_t getFileSize(const std::filesystem::path&) override
        {
            return 0;
        }
        bool remove(const std::filesystem::path& path) override
        {
            EXPECT_EQ(path, "save.tmp");
            return std::exchange(temporary, std::nullopt).has_value();
        }
        std::pair<std::filesystem::path, std::unique_ptr<Fio::FileHandle>> createTemporarySibling(
            const std::filesystem::path&) override
        {
            EXPECT_FALSE(temporary.has_value());
            ++state.opens;
            temporary = state;
            temporary->data.clear();
            return {"save.tmp", std::make_unique<Handle>(*temporary)};
        }
        void replaceFile(const std::filesystem::path& source, const std::filesystem::path& target) override
        {
            EXPECT_EQ(source, "save.tmp");
            EXPECT_EQ(target, Utils::Utf8::toFsPath("场景.json"));
            if (failReplace)
                throw Error::Exception(Error::Code::IO, "replace failure");
            state.data = std::move(temporary->data);
            temporary.reset();
        }
        std::vector<Fio::DirectoryEntry> listDirectory(const std::filesystem::path&) override
        {
            throw Error::Exception(Error::Code::IO, "Memory scene IO does not enumerate directories");
        }
        bool directoryExists(const std::filesystem::path&) override
        {
            return false;
        }
        bool createDirectory(const std::filesystem::path&) override
        {
            return false;
        }
        bool removeDirectory(const std::filesystem::path&) override
        {
            return false;
        }
        std::unique_ptr<Fio::FileHandle> open(const std::filesystem::path&, Fio::OpenMode mode, Fio::ShareMode) override
        {
            ++state.opens;
            state.pos = 0;
            if (Fio::hasFlag(mode, Fio::OpenMode::Truncate))
                state.data.clear();
            return std::make_unique<Handle>(state);
        }
    };
    TEST(SceneFileTest, ShortIoAndFailures)
    {
        MemoryIO io;
        const auto d = sample();
        Scene::writeScene(io, "场景.json", d);
        compare(d, Scene::readScene(io, "场景.json"));
        io.state.zero = true;
        EXPECT_THROW(Scene::readScene(io, "场景.json"), Error::Exception);
        EXPECT_THROW(Scene::writeScene(io, "场景.json", d), Error::Exception);
        io.state.zero = false;
        const auto original = io.state.data;
        io.state.failRead = true;
        EXPECT_THROW(Scene::readScene(io, "场景.json"), Error::Exception);
        io.state.failRead = false;
        io.state.failWrite = true;
        EXPECT_THROW(Scene::writeScene(io, "场景.json", d), Error::Exception);
        io.state.failWrite = false;
        Scene::SceneDescription replacement;
        for (bool* failure : {&io.state.stopAfterChunk, &io.state.failFlush, &io.failReplace})
        {
            *failure = true;
            EXPECT_THROW(Scene::writeScene(io, "场景.json", replacement), Error::Exception);
            *failure = false;
            EXPECT_FALSE(io.temporary.has_value());
            EXPECT_EQ(io.state.data, original);
            compare(d, Scene::readScene(io, "场景.json"));
        }
        auto invalid = d;
        invalid.lighting.direction = {0, 0, 0};
        const auto opens = io.state.opens;
        try
        {
            Scene::writeScene(io, "场景.json", invalid);
            FAIL();
        }
        catch (const Error::Exception& e)
        {
            EXPECT_EQ(e.code(), Error::Code::CONFIG);
        }
        EXPECT_EQ(io.state.opens, opens);
    }
    TEST(SceneFileTest, RealUnicodeFileCreateAndOverwrite)
    {
        auto io = Fio::createPlatformFileIO();
        const auto cwd = std::filesystem::current_path();
        const auto p = cwd / Utils::Utf8::toFsPath("scene 测试 😀.json");
        const auto name = Utils::Utf8::toUtf8String(p);
        Scene::writeScene(*io, name, sample());
        compare(sample(), Scene::readScene(*io, name));
        Scene::SceneDescription empty;
        Scene::writeScene(*io, name, empty);
        compare(empty, Scene::readScene(*io, name));
        EXPECT_EQ(std::filesystem::current_path(), cwd);
        EXPECT_TRUE(io->remove(p));
    }

    TEST(SceneFileTest, DeployedFixturesDecodeAndReportFieldContext)
    {
        auto io = Fio::createPlatformFileIO();
        const auto base = std::filesystem::path(SCENE_FIXTURE_DIR);
        const auto loaded = Scene::readScene(*io, Utils::Utf8::toUtf8String(base / "serialization.json"));
        ASSERT_EQ(loaded.entities.size(), 2u);
        ASSERT_TRUE(loaded.entities[0].model);
        EXPECT_EQ(loaded.entities[0].model->path(), "models/兔子/模型.gltf");
        EXPECT_FALSE(loaded.entities[1].model);
        try
        {
            (void)Scene::readScene(*io, Utils::Utf8::toUtf8String(base / "invalid-camera.json"));
            FAIL() << "accepted invalid fixture";
        }
        catch (const Error::Exception& e)
        {
            EXPECT_EQ(e.code(), Error::Code::IO);
            EXPECT_NE(e.message().find("camera"), std::string::npos);
            EXPECT_NE(e.message().find("invalid-camera.json"), std::string::npos);
        }
    }

    TEST(SceneFileTest, RoundTripsPbrShadingAndRejectsInvalidShading)
    {
        auto d = sample();
        d.entities[0].model = Model::ModelReference(
            "models/avocado/glTF/Avocado.gltf",
            {Render::TextureMipMode::FullChain,
             {Render::TextureFilter::Linear, Render::TextureFilter::Linear, Render::MipFilter::Linear},
             Render::ShadingMode::Pbr});
        const std::string encoded = Scene::encodeScene(d);
        EXPECT_NE(encoded.find("\"pbr\""), std::string::npos);
        const auto decoded = Scene::decodeScene(encoded);
        compare(d, decoded);
        ASSERT_TRUE(decoded.entities[0].model.has_value());
        EXPECT_EQ(decoded.entities[0].model->options().shading, Render::ShadingMode::Pbr);

        std::string invalid = encoded;
        const size_t pos = invalid.find("\"pbr\"");
        ASSERT_NE(pos, std::string::npos);
        invalid.replace(pos, 5, "\"phong\"");
        EXPECT_THROW((void)Scene::decodeScene(invalid), Error::Exception);
    }

    TEST(SceneFileTest, RoundTripsDisplaySettingsAndReadsUpdatedBuiltinAssets)
    {
        auto d = sample();
        for (const auto& display :
             std::array<Render::DisplaySettings, 4>{{{Render::ToneMappingMode::Off, -3.25f},
                                                     {Render::ToneMappingMode::Off, 8.0f},
                                                     {Render::ToneMappingMode::Reinhard, -8.0f},
                                                     {Render::ToneMappingMode::Reinhard, 2.5f}}})
        {
            d.display = display;
            compare(d, Scene::decodeScene(Scene::encodeScene(d)));
        }

        auto io = Fio::createPlatformFileIO();
        const auto scenes = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "scenes";
        for (const char* name : {"mixed.json", "shadows.json"})
        {
            const auto path = scenes / name;
            ASSERT_TRUE(std::filesystem::exists(path)) << path;
            const auto loaded = Scene::readScene(*io, Utils::Utf8::toUtf8String(path));
            EXPECT_EQ(loaded.display, (Render::DisplaySettings{Render::ToneMappingMode::Reinhard, 0.0f}));
            EXPECT_EQ(loaded.shadows, Scene::defaultSceneShadows());
            EXPECT_FALSE(loaded.iblEnabled);
            EXPECT_FALSE(loaded.fxaaEnabled);
        }
        {
            const auto showcasePath = scenes / "pbr-showcase.json";
            ASSERT_TRUE(std::filesystem::exists(showcasePath));
            const auto showcase = Scene::readScene(*io, Utils::Utf8::toUtf8String(showcasePath));
            ASSERT_EQ(showcase.entities.size(), 3u);
            EXPECT_EQ(showcase.entities[0].name, "Avocado Cut");
            EXPECT_EQ(showcase.entities[1].name, "Avocado Peel");
            EXPECT_EQ(showcase.entities[2].name, "Ground");
            for (const auto& entity : showcase.entities)
            {
                EXPECT_FALSE(entity.parent.has_value());
                ASSERT_TRUE(entity.model.has_value());
                EXPECT_EQ(entity.model->options().mipMode, Render::TextureMipMode::FullChain);
                EXPECT_EQ(entity.model->options().sampler.minFilter, Render::TextureFilter::Linear);
                EXPECT_EQ(entity.model->options().sampler.magFilter, Render::TextureFilter::Linear);
                EXPECT_EQ(entity.model->options().sampler.mipFilter, Render::MipFilter::Linear);
                EXPECT_EQ(entity.model->options().shading, Render::ShadingMode::Pbr);
            }
            EXPECT_EQ(showcase.display.toneMapping, Render::ToneMappingMode::Reinhard);
            EXPECT_FLOAT_EQ(showcase.display.exposureEv, 0.15f);
        }
    }

    TEST(SceneFileTest, HierarchyVersion2RoundTripForwardParentDuplicateNamesAndInvalidParentErrors)
    {
        // 构造父节点在子节点之后且包含重名实体的 v2 场景，验证往返、重建及世界姿态保持。
        Scene::Scene source;
        source.setDisplay({Render::ToneMappingMode::Off, 1.25f});
        const auto child = source.createEntity({}, Scene::Transform({1.0f, 0.0f, 0.0f}), true, "Node");
        const auto parent = source.createEntity(
            {}, Scene::Transform({0.0f, 2.0f, 0.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 1, 0))), true,
            "Node");
        ASSERT_TRUE(source.setParent(child, parent));
        const auto expectedWorld = *source.worldMatrix(child);

        auto desc = Scene::captureScene(source, {0.2f, 0.3f, 0.4f, 1.0f});
        ASSERT_EQ(desc.entities[0].parent, 1u);
        ASSERT_FALSE(desc.entities[1].parent.has_value());

        const std::string json = Scene::encodeScene(desc);
        EXPECT_NE(json.find("\"version\": 1"), std::string::npos);
        EXPECT_NE(json.find("\"minorVersion\": 6"), std::string::npos);
        const auto decoded = Scene::decodeScene(json);
        compare(desc, decoded);

        int resolveCalls = 0;
        const auto rebuilt = Scene::rebuildScene(decoded, [&](const Model::ModelReference&) {
            ++resolveCalls;
            return std::shared_ptr<const Model::PreparedModel>{};
        });
        EXPECT_EQ(resolveCalls, 0);
        ASSERT_EQ(rebuilt.scene->entityCount(), 2u);
        EXPECT_EQ(rebuilt.scene->entityAt(0).name, "Node");
        EXPECT_EQ(rebuilt.scene->entityAt(1).name, "Node");
        EXPECT_EQ(rebuilt.scene->entityAt(0).parent, rebuilt.scene->entityAt(1).id);
        EXPECT_FALSE(rebuilt.scene->entityAt(1).parent.valid());
        const auto rebuiltWorld = *rebuilt.scene->worldMatrix(rebuilt.scene->entityAt(0).id);
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                EXPECT_NEAR(rebuiltWorld[c][r], expectedWorld[c][r], 1e-5f);
        EXPECT_EQ(rebuilt.scene->display(), (Render::DisplaySettings{Render::ToneMappingMode::Off, 1.25f}));

        // 验证 v2 缺失 parent、非整数、越界、自指及循环均报 entities[i].parent 错误。
        const auto expectBadJson = [&](std::string text, std::string_view expectedField) {
            try
            {
                (void)Scene::decodeScene(text);
                FAIL() << "accepted invalid hierarchy JSON";
            }
            catch (const Error::Exception& e)
            {
                EXPECT_EQ(e.code(), Error::Code::IO);
                EXPECT_NE(e.message().find(expectedField), std::string::npos) << e.message();
            }
        };
        auto replaceFirst = [&](std::string text, std::string_view from, std::string_view to) {
            const auto pos = text.find(from);
            EXPECT_NE(pos, std::string::npos);
            if (pos != std::string::npos)
                text.replace(pos, from.size(), to);
            return text;
        };
        expectBadJson(replaceFirst(json, "\"parent\": 1,", ""), "entities[0].parent");
        expectBadJson(replaceFirst(json, "\"parent\": 1", "\"parent\": 1.5"), "entities[0].parent");
        expectBadJson(replaceFirst(json, "\"parent\": 1", "\"parent\": \"1\""), "entities[0].parent");
        expectBadJson(replaceFirst(json, "\"parent\": 1", "\"parent\": -1"), "entities[0].parent");
        expectBadJson(replaceFirst(json, "\"parent\": 1", "\"parent\": 99"), "entities[0].parent");
        expectBadJson(replaceFirst(json, "\"parent\": 1", "\"parent\": 0"), "entities[0].parent");
        expectBadJson(replaceFirst(json, "\"parent\": null", "\"parent\": 0"), "entities[0].parent");

        // 直接重建遇到非法层级应在解析模型前失败。
        auto invalidDesc = desc;
        invalidDesc.entities[0].model = Model::ModelReference("models/a.gltf");
        invalidDesc.entities[1].parent = 0u;
        EXPECT_FALSE(invalidDesc.valid());
        int badResolveCalls = 0;
        try
        {
            (void)Scene::rebuildScene(invalidDesc, [&](const Model::ModelReference&) {
                ++badResolveCalls;
                return std::shared_ptr<const Model::PreparedModel>{};
            });
            FAIL() << "accepted invalid hierarchy description";
        }
        catch (const Error::Exception& e)
        {
            EXPECT_EQ(e.code(), Error::Code::CONFIG);
            EXPECT_NE(e.message().find("entities[0].parent"), std::string::npos) << e.message();
        }
        EXPECT_EQ(badResolveCalls, 0);
    }

    TEST(SceneFileTest, MaterialOverrideVersion12RoundTripCompatibilityAndValidation)
    {
        auto d = sample();
        // encodeScene 统一写出 minorVersion: 6。
        const std::string json11 = Scene::encodeScene(d);
        EXPECT_NE(json11.find("\"minorVersion\": 6"), std::string::npos);
        EXPECT_EQ(json11.find("materialOverrides"), std::string::npos);

        // 为首个有模型的实体增加材质槽覆盖及父子关系，验证写出 1.2 并完整往返。
        d.entities[1].parent = 0u;
        d.entities[0].materialOverrides.push_back({
            0u,
            {0.9f, 0.35f, 0.2f},
            Render::MaterialParameterMode::FixedValue,
            0.125f,
            Render::MaterialParameterMode::FixedValue,
            0.95f,
            true,
        });
        d.entities[0].materialOverrides.push_back({
            2u,
            {0.4f, 0.7f, 1.0f},
            Render::MaterialParameterMode::TextureFactor,
            0.65f,
            Render::MaterialParameterMode::TextureFactor,
            0.0f,
        });

        const std::string json12 = Scene::encodeScene(d);
        EXPECT_NE(json12.find("\"version\": 1"), std::string::npos);
        EXPECT_NE(json12.find("\"minorVersion\": 6"), std::string::npos);
        EXPECT_NE(json12.find("\"materialOverrides\""), std::string::npos);
        EXPECT_NE(json12.find("\"doubleSided\": true"), std::string::npos);
        const auto decoded12 = Scene::decodeScene(json12);
        compare(d, decoded12);
        EXPECT_EQ(decoded12.entities[0].materialOverrides[0].doubleSided, std::optional<bool>(true));
        EXPECT_EQ(decoded12.entities[0].materialOverrides[1].doubleSided, std::nullopt);
        {
            std::string badDoubleSided = json12;
            const auto dsPos = badDoubleSided.find("\"doubleSided\": true");
            ASSERT_NE(dsPos, std::string::npos);
            badDoubleSided.replace(dsPos, std::string_view("\"doubleSided\": true").size(),
                                   "\"doubleSided\": \"yes\"");
            EXPECT_THROW((void)Scene::decodeScene(badDoubleSided), Error::Exception);
        }

        // 1.2 文件中无 materialOverrides 字段的实体也应默认无覆盖。
        {
            const auto pos = json12.find("\"parent\": 0");
            ASSERT_NE(pos, std::string::npos);
            EXPECT_EQ(d.entities[1].materialOverrides.size(), 0u);
        }

        // 旧 1.0 / 1.1 文件读取时按无覆盖恢复。
        const std::string legacy10 = R"({
  "version": 1,
  "entities": [{"model": null, "transform": {"position": [0,0,0], "rotation": [0,0,0,1], "scale": [1,1,1]}, "visible": true}],
  "camera": {"position": [0,0,6], "rotation": [0,0,0,1], "perspective": {"verticalFov": 0.7853982, "nearPlane": 0.1, "farPlane": 100}},
  "lighting": {"direction": [0,0,-1], "color": [1,1,1], "intensity": 1, "ambient": 0.1},
  "display": {"toneMapping": "reinhard", "exposureEv": 0},
  "clearColor": [0.1, 0.2, 0.3, 1]
})";
        const auto decoded10 = Scene::decodeScene(legacy10);
        ASSERT_EQ(decoded10.entities.size(), 1u);
        EXPECT_TRUE(decoded10.entities[0].materialOverrides.empty());
        EXPECT_EQ(decoded10.shadows, Scene::defaultSceneShadows());
        EXPECT_FALSE(decoded10.iblEnabled);
        EXPECT_FALSE(decoded10.fxaaEnabled);

        // 非法材质覆盖字段拒绝验证：重复槽位、非法枚举、超界值与无模型实体的覆盖。
        const auto expectInvalid = [&](std::string text, std::string_view expected) {
            try
            {
                (void)Scene::decodeScene(text);
                FAIL() << "accepted invalid 1.2 scene JSON";
            }
            catch (const Error::Exception& e)
            {
                EXPECT_EQ(e.code(), Error::Code::IO);
                EXPECT_NE(e.message().find(expected), std::string::npos) << e.message();
            }
        };
        auto replaceFirst = [&](std::string text, std::string_view from, std::string_view to) {
            const auto at = text.find(from);
            EXPECT_NE(at, std::string::npos);
            if (at != std::string::npos)
                text.replace(at, from.size(), to);
            return text;
        };
        expectInvalid(replaceFirst(json12, "\"materialSlot\": 2", "\"materialSlot\": 0"), "materialSlot");
        expectInvalid(replaceFirst(json12, "\"roughnessMode\": \"fixed\"", "\"roughnessMode\": \"auto\""),
                      "roughnessMode");
        expectInvalid(replaceFirst(json12, "\"metallicMode\": \"fixed\"", "\"metallicMode\": \"blend\""),
                      "metallicMode");
        expectInvalid(replaceFirst(json12, "\"roughness\": 0.125", "\"roughness\": 1.5"), "materialOverrides");

        auto invalidDesc = d;
        invalidDesc.entities[1].materialOverrides.push_back({0u});
        EXPECT_FALSE(invalidDesc.valid());
        EXPECT_THROW((void)Scene::encodeScene(invalidDesc), Error::Exception);
    }

    TEST(SceneFileTest, SceneVersion14UsesOnlyNewFieldsAndValidatesRoundTrip)
    {
        const auto isVersion = [](const std::string& json, int minor) {
            return json.find("\"minorVersion\": " + std::to_string(minor)) != std::string::npos;
        };
        auto d = sample();
        const auto old11 = Scene::encodeScene(d);
        EXPECT_TRUE(isVersion(old11, 6));
        EXPECT_TRUE(Scene::decodeScene(old11).environmentPath.empty());
        d.entities[0].materialOverrides.push_back({0u, {0.8f, 0.5f, 0.3f}});
        EXPECT_TRUE(isVersion(Scene::encodeScene(d), 6));
        Scene::LightComponent spot;
        spot.type = Render::LocalLightType::Spot;
        d.entities.push_back({std::nullopt, Scene::Transform{}, true, "Spot", std::nullopt, {}, spot});
        const auto old13 = Scene::encodeScene(d);
        EXPECT_TRUE(isVersion(old13, 6));
        const auto restored13 = Scene::decodeScene(old13);
        EXPECT_FALSE(restored13.entities.back().light->castShadow);
        EXPECT_EQ(restored13.display, d.display);

        const auto expectRoundTrip = [&](const Scene::SceneDescription& input) {
            const auto json = Scene::encodeScene(input);
            EXPECT_TRUE(isVersion(json, 6));
            const auto output = Scene::decodeScene(json);
            compare(input, output);
            EXPECT_EQ(output.environmentPath, input.environmentPath);
            return json;
        };
        auto pathOnly = d;
        pathOnly.environmentPath = "environments/夜景.hdr";
        expectRoundTrip(pathOnly);
        auto settingsOnly = d;
        settingsOnly.display.ssaoBias = 0.125f;
        expectRoundTrip(settingsOnly);
        d.entities.back().light->castShadow = true;
        expectRoundTrip(d);

        d.environmentPath = pathOnly.environmentPath;
        d.display.ssaoEnabled = true;
        d.display.ssaoRadius = 1.5f;
        d.display.ssaoBias = 0.125f;
        d.display.ssaoIntensity = 2.5f;
        const auto json = expectRoundTrip(d);
        const auto reject = [&](std::string_view field, std::string_view input, std::string_view replacement) {
            auto invalid = json;
            const auto at = invalid.find(input);
            ASSERT_NE(at, std::string::npos);
            invalid.replace(at, input.size(), replacement);
            try
            {
                (void)Scene::decodeScene(invalid);
                FAIL() << "Invalid scene 1.4 was accepted";
            }
            catch (const Error::Exception& ex)
            {
                EXPECT_EQ(ex.code(), Error::Code::IO);
                EXPECT_NE(ex.message().find(field), std::string::npos);
            }
        };
        reject("display.environmentPath", "\"environments/夜景.hdr\"", "\"../outside.hdr\"");
        reject("display.environmentPath", "\"environments/夜景.hdr\"", "\"E:/outside.hdr\"");
        reject("display.environmentPath", "\"environments/夜景.hdr\"", "true");
        reject("display.ssaoEnabled", "\"ssaoEnabled\": true", "\"ssaoEnabled\": 1");
        reject("display", "\"ssaoRadius\": 1.5", "\"ssaoRadius\": 5.1");
        reject("display", "\"ssaoBias\": 0.125", "\"ssaoBias\": -0.1");
        reject("display", "\"ssaoIntensity\": 2.5", "\"ssaoIntensity\": 4.1");
        reject("castShadow", "\"castShadow\": true", "\"castShadow\": 1");
        d.environmentPath = "/outside.hdr";
        EXPECT_THROW(Scene::encodeScene(d), Error::Exception);
    }

    TEST(SceneFileTest, SceneVersion13LocalLightsAndPostprocessRoundTripAndValidation)
    {
        auto d = sample();
        // 统一写出 minorVersion: 6，且 lighting 不再包含旧 localLights 数组。
        const std::string baselineJson = Scene::encodeScene(d);
        EXPECT_NE(baselineJson.find("\"minorVersion\": 6"), std::string::npos);
        EXPECT_EQ(baselineJson.find("localLights"), std::string::npos);

        auto displayOnly = d;
        displayOnly.display = {Render::ToneMappingMode::AcesFilmic, 0.5f, true, true, 1.4f, 0.85f};
        const std::string displayJson = Scene::encodeScene(displayOnly);
        EXPECT_NE(displayJson.find("\"minorVersion\": 6"), std::string::npos);
        EXPECT_NE(displayJson.find("\"toneMapping\": \"aces\""), std::string::npos);
        compare(displayOnly, Scene::decodeScene(displayJson));

        // 1.6 携带实体 light 组件与 1.2 材质覆盖完整往返，并拒绝同文件携带旧 localLights 数组。
        d.entities[0].materialOverrides.push_back({0u, {0.8f, 0.5f, 0.3f}});
        d.display = {Render::ToneMappingMode::AcesFilmic, -0.75f, true, true, 1.25f, 0.5f};
        Scene::LightComponent point;
        point.type = Render::LocalLightType::Point;
        point.enabled = true;
        point.color = {1.0f, 0.75f, 0.35f};
        point.intensity = 9.5f;
        point.range = 12.0f;
        Scene::LightComponent spot;
        spot.type = Render::LocalLightType::Spot;
        spot.enabled = false;
        spot.color = {0.3f, 0.7f, 1.0f};
        spot.intensity = 15.0f;
        spot.range = 18.0f;
        spot.innerConeAngle = 0.25f;
        spot.outerConeAngle = 0.75f;
        d.entities.push_back({std::nullopt, Scene::Transform({1.5f, 3.0f, -0.5f}), true, "Point", std::nullopt, {},
                              point});
        d.entities.push_back({std::nullopt, Scene::Transform({-2.0f, 4.0f, 1.5f}), true, "Spot", std::nullopt, {},
                              spot});

        const std::string json16 = Scene::encodeScene(d);
        EXPECT_NE(json16.find("\"minorVersion\": 6"), std::string::npos);
        EXPECT_NE(json16.find("\"materialOverrides\""), std::string::npos);
        EXPECT_EQ(json16.find("\"localLights\""), std::string::npos);
        compare(d, Scene::decodeScene(json16));

        const auto expectInvalid = [&](std::string text, std::string_view expected) {
            try
            {
                (void)Scene::decodeScene(text);
                FAIL() << "accepted invalid 1.6 scene JSON";
            }
            catch (const Error::Exception& e)
            {
                EXPECT_EQ(e.code(), Error::Code::IO);
                EXPECT_NE(e.message().find(expected), std::string::npos) << e.message();
            }
        };
        auto replaceFirst = [&](std::string text, std::string_view from, std::string_view to) {
            const auto at = text.find(from);
            EXPECT_NE(at, std::string::npos);
            if (at != std::string::npos)
                text.replace(at, from.size(), to);
            return text;
        };

        expectInvalid(replaceFirst(json16, "\"type\": \"point\"", "\"type\": \"area\""), "type");
        expectInvalid(replaceFirst(json16, "\"range\": 12.0", "\"range\": 0.0"), "entities[2].light");
        expectInvalid(replaceFirst(json16, "\"innerConeAngle\": 0.25", "\"innerConeAngle\": 0.9"),
                      "entities[3].light");
        expectInvalid(replaceFirst(json16, "\"bloomThreshold\": 1.25", "\"bloomThreshold\": -0.5"), "display");
        expectInvalid(replaceFirst(json16, "\"bloomIntensity\": 0.5", "\"bloomIntensity\": 5.0"), "display");
        expectInvalid(replaceFirst(json16, "\"ambient\": 0.30000001192092896",
                                   "\"ambient\": 0.30000001192092896, \"localLights\": []"),
                      "lighting.localLights");

        auto tooManyLights = d;
        while (tooManyLights.entities.size() < Render::MAX_LOCAL_LIGHTS + 3u)
            tooManyLights.entities.push_back({std::nullopt, Scene::Transform{}, true, "Extra", std::nullopt, {}, point});
        EXPECT_THROW((void)Scene::encodeScene(tooManyLights), Error::Exception);
    }

    TEST(SceneFileTest, SceneVersion15RenderSettingsCompatibilityRoundTripAndValidation)
    {
        const auto hasMinor = [](const std::string& json, int minor) {
            return json.find("\"minorVersion\": " + std::to_string(minor)) != std::string::npos;
        };

        // 1. 读入 1.0–1.4 旧版文件不修改磁盘内容，并还原旧应用实际生效值（开启阴影且 depthBias = 0.003）。
        auto io = Fio::createPlatformFileIO();
        const auto fixturesDir = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "scenes";
        for (const char* legacyFile : {"mixed.json", "shadows.json", "pbr-showcase.json", "lighting-showcase.json"})
        {
            const auto path = fixturesDir / legacyFile;
            ASSERT_TRUE(std::filesystem::exists(path)) << path;
            const auto timeBefore = std::filesystem::last_write_time(path);
            const auto loaded = Scene::readScene(*io, Utils::Utf8::toUtf8String(path));
            EXPECT_EQ(loaded.shadows, Scene::defaultSceneShadows()) << legacyFile;
            EXPECT_FALSE(loaded.iblEnabled) << legacyFile;
            EXPECT_FALSE(loaded.fxaaEnabled) << legacyFile;
            EXPECT_EQ(std::filesystem::last_write_time(path), timeBefore) << legacyFile;
        }

        // 2. 缺省渲染参数统一写出 minorVersion: 6，且不含旧 localLights 数组。
        auto base = sample();
        const std::string baseJson = Scene::encodeScene(base);
        EXPECT_TRUE(hasMinor(baseJson, 6));
        EXPECT_EQ(baseJson.find("\"localLights\""), std::string::npos);

        // 3. 显式关闭阴影及使用结构体默认偏移写出 1.6 并支持捕获/重建往返相等。
        auto disabledShadow = base;
        disabledShadow.shadows = Render::ShadowSettings{};  // enabled=false, depthBias=0.001
        const std::string disabledJson = Scene::encodeScene(disabledShadow);
        EXPECT_TRUE(hasMinor(disabledJson, 6));
        const auto decodedDisabled = Scene::decodeScene(disabledJson);
        compare(disabledShadow, decodedDisabled);
        auto disabledLogical = decodedDisabled;
        disabledLogical.entities[0].model.reset();
        const auto rebuiltLogical = Scene::rebuildScene(disabledLogical, {});
        compare(disabledLogical, Scene::captureScene(*rebuiltLogical.scene, rebuiltLogical.clearColor));

        // 4. 覆盖全量 ShadowSettings 参数、IBL 与 FXAA 开关并检查不保存派生矩阵字段。
        auto full = disabledLogical;
        full.iblEnabled = true;
        full.fxaaEnabled = true;
        full.shadows.enabled = true;
        full.shadows.center = {1.5f, -0.5f, 2.25f};
        full.shadows.halfExtent = {14.0f, 10.5f};
        full.shadows.nearPlane = 0.25f;
        full.shadows.farPlane = 42.0f;
        full.shadows.depthBias = 0.0045f;
        full.shadows.resolution = 2048u;
        full.shadows.normalBias = 0.025f;
        full.shadows.fitToBounds = true;
        full.shadows.cascadeCount = 3u;
        full.shadows.cascadeSplitLambda = 0.72f;
        full.shadows.maxDistance = 85.0f;
        full.shadows.cascadeBlendRatio = 0.25f;
        full.shadows.spotShadowResolution = 1024u;
        full.shadows.spotShadowDepthBias = 0.0035f;
        full.shadows.spotShadowNormalBias = 0.05f;
        full.display.ssaoEnabled = true;
        full.environmentPath = "environments/studio.hdr";
        Scene::LightComponent spot;
        spot.type = Render::LocalLightType::Spot;
        spot.castShadow = true;
        full.entities.push_back({std::nullopt, Scene::Transform{}, true, "Spot", std::nullopt, {}, spot});

        const std::string fullJson = Scene::encodeScene(full);
        EXPECT_TRUE(hasMinor(fullJson, 6));
        EXPECT_EQ(fullJson.find("viewProjection"), std::string::npos);
        EXPECT_EQ(fullJson.find("cascadeViewProjections"), std::string::npos);
        EXPECT_EQ(fullJson.find("cascadeSplits"), std::string::npos);
        const auto decodedFull = Scene::decodeScene(fullJson);
        compare(full, decodedFull);
        const auto rebuiltFull = Scene::rebuildScene(decodedFull, {});
        compare(full, Scene::captureScene(*rebuiltFull.scene, rebuiltFull.clearColor));

        // 5. 无效分辨率、类型错误、不支持版本校验及失败不覆盖既有文档验证。
        const auto rejectDecode = [&](std::string text, std::string_view expectedContext) {
            try
            {
                (void)Scene::decodeScene(text);
                FAIL() << "accepted invalid 1.5 JSON (" << expectedContext << ")";
            }
            catch (const Error::Exception& e)
            {
                EXPECT_EQ(e.code(), Error::Code::IO);
                EXPECT_NE(e.message().find(expectedContext), std::string::npos) << e.message();
            }
        };
        auto replaceFirst = [&](std::string text, std::string_view from, std::string_view to) {
            const auto at = text.find(from);
            EXPECT_NE(at, std::string::npos) << from;
            if (at != std::string::npos)
                text.replace(at, from.size(), to);
            return text;
        };
        auto replaceObjectBlock = [&](std::string text, std::string_view prefix, std::string_view replacement) {
            const auto start = text.find(prefix);
            EXPECT_NE(start, std::string::npos) << prefix;
            if (start == std::string::npos)
                return text;
            const auto openBrace = text.find('{', start);
            EXPECT_NE(openBrace, std::string::npos) << prefix;
            if (openBrace == std::string::npos)
                return text;
            int depth = 0;
            size_t end = openBrace;
            for (; end < text.size(); ++end)
            {
                if (text[end] == '{')
                    ++depth;
                else if (text[end] == '}' && --depth == 0)
                    break;
            }
            EXPECT_EQ(depth, 0) << prefix;
            if (depth == 0)
                text.replace(start, end - start + 1, replacement);
            return text;
        };
        auto replaceFieldValue = [&](std::string text, std::string_view key, std::string_view newValue) {
            const auto keyPos = text.find(key);
            EXPECT_NE(keyPos, std::string::npos) << key;
            if (keyPos == std::string::npos)
                return text;
            const auto colon = text.find(':', keyPos + key.size());
            EXPECT_NE(colon, std::string::npos) << key;
            if (colon == std::string::npos)
                return text;
            size_t valStart = colon + 1;
            while (valStart < text.size() && (text[valStart] == ' ' || text[valStart] == '\t'))
                ++valStart;
            const size_t valEnd = text.find_first_of(",\r\n}", valStart);
            EXPECT_NE(valEnd, std::string::npos) << key;
            if (valEnd != std::string::npos)
                text.replace(valStart, valEnd - valStart, newValue);
            return text;
        };

        rejectDecode(replaceFirst(fullJson, "\"minorVersion\": 6", "\"minorVersion\": 8"), "minorVersion");
        rejectDecode(replaceFirst(fullJson, "\"minorVersion\": 6", "\"minorVersion\": 99"), "minorVersion");
        rejectDecode(replaceFirst(fullJson, "\"iblEnabled\": true", "\"iblEnabled\": 1"), "display.iblEnabled");
        rejectDecode(replaceFirst(fullJson, "\"fxaaEnabled\": true", "\"fxaaEnabled\": \"true\""), "display.fxaaEnabled");
        rejectDecode(replaceObjectBlock(fullJson, "\"shadows\": {", "\"shadows\": []"), "shadows");
        rejectDecode(replaceFirst(fullJson, "\"resolution\": 2048", "\"resolution\": 1000"), "shadows");
        rejectDecode(replaceFirst(fullJson, "\"resolution\": 2048", "\"resolution\": 256"), "shadows");
        rejectDecode(replaceFirst(fullJson, "\"resolution\": 2048", "\"resolution\": 8192"), "shadows");
        rejectDecode(replaceFirst(fullJson, "\"resolution\": 2048", "\"resolution\": 1024.5"), "shadows.resolution");
        rejectDecode(replaceFirst(fullJson, "\"resolution\": 2048", "\"resolution\": -1024"), "shadows.resolution");
        rejectDecode(replaceFirst(fullJson, "\"resolution\": 2048", "\"resolution\": \"2048\""), "shadows.resolution");
        rejectDecode(replaceFirst(fullJson, "\"spotShadowResolution\": 1024", "\"spotShadowResolution\": 128"),
                     "shadows");
        rejectDecode(replaceFirst(fullJson, "\"spotShadowResolution\": 1024", "\"spotShadowResolution\": 4096"),
                     "shadows");
        rejectDecode(replaceFirst(fullJson, "\"spotShadowResolution\": 1024", "\"spotShadowResolution\": 512.5"),
                     "shadows.spotShadowResolution");
        rejectDecode(replaceFirst(fullJson, "\"cascadeCount\": 3", "\"cascadeCount\": 5"), "shadows");
        rejectDecode(replaceFirst(fullJson, "\"cascadeCount\": 3", "\"cascadeCount\": 0"), "shadows");
        rejectDecode(replaceFirst(fullJson, "\"farPlane\": 42.0", "\"farPlane\": 0.1"), "shadows");
        rejectDecode(replaceFieldValue(fullJson, "\"depthBias\"", "-0.001"), "shadows");
        rejectDecode(replaceFirst(fullJson, "\"cascadeBlendRatio\": 0.25", "\"cascadeBlendRatio\": 0.6"), "shadows");
        rejectDecode(replaceFirst(fullJson, "\"halfExtent\": [\n            14.0,\n            10.5\n        ]", "\"halfExtent\": [0.0, 5.0]"),
                     "shadows");

        // 写出失败时不得覆盖磁盘上已有合法文件。
        const auto reviewDir = std::filesystem::current_path() / "review/scene-file-v15";
        std::filesystem::create_directories(reviewDir);
        const auto targetFile = reviewDir / "protected.json";
        const auto targetUtf8 = Utils::Utf8::toUtf8String(targetFile);
        Scene::writeScene(*io, targetUtf8, full);
        const std::string savedBefore = Scene::encodeScene(Scene::readScene(*io, targetUtf8));
        auto invalidDesc = full;
        invalidDesc.shadows.resolution = 1000u;
        EXPECT_THROW(Scene::writeScene(*io, targetUtf8, invalidDesc), Error::Exception);
        const std::string savedAfter = Scene::encodeScene(Scene::readScene(*io, targetUtf8));
        EXPECT_EQ(savedAfter, savedBefore);
    }

    TEST(SceneFileTest, LegacyLocalLightsConvertToRootEntitiesAndMatchExtractedLighting)
    {
        auto io = Fio::createPlatformFileIO();
        const auto fixturesDir = Utils::Utf8::toFsPath(RUNTIME_TEST_ASSET_DIR) / "scenes";

        // 1. 已迁为 1.6 的 lighting-showcase.json 读取为 6 个实体（含 2 盏实体灯）且旧数组为空。
        auto showcase = Scene::readScene(*io, Utils::Utf8::toUtf8String(fixturesDir / "lighting-showcase.json"));
        EXPECT_TRUE(showcase.lighting.localLights.empty());
        ASSERT_EQ(showcase.entities.size(), 6u);
        EXPECT_TRUE(showcase.entities[4].light.has_value());
        EXPECT_TRUE(showcase.entities[5].light.has_value());

        // 1b. 旧 1.5 描述中的 localLights 转换为无父级实体后，提取结果与原灯一致。
        auto legacy = sample();
        Render::LocalLight p1;
        p1.type = Render::LocalLightType::Point;
        p1.position = {-1.8f, 1.1f, 1.2f};
        p1.color = {1.0f, 0.52f, 0.18f};
        p1.intensity = 10.0f;
        p1.range = 6.5f;
        Render::LocalLight s2;
        s2.type = Render::LocalLightType::Spot;
        s2.position = {2.1f, 2.3f, 1.3f};
        s2.direction = {-0.45f, -0.82f, -0.35f};
        s2.color = {0.25f, 0.68f, 1.0f};
        s2.intensity = 16.0f;
        s2.range = 8.5f;
        s2.innerConeAngle = 0.28f;
        s2.outerConeAngle = 0.62f;
        s2.castShadow = true;
        legacy.lighting.localLights = {p1, s2};
        EXPECT_FALSE(legacy.valid());
        EXPECT_THROW(Scene::encodeScene(legacy), Error::Exception);
        EXPECT_THROW(Scene::rebuildScene(legacy, {}), Error::Exception);
        const auto originalLights = legacy.lighting.localLights;
        const size_t originalEntityCount = legacy.entities.size();
        const auto originalParents = [&] {
            std::vector<std::optional<size_t>> parents;
            for (const auto& e : legacy.entities)
                parents.push_back(e.parent);
            return parents;
        }();
        Scene::Detail::convertLegacyLocalLightsToEntities(legacy);
        ASSERT_TRUE(legacy.valid());
        EXPECT_TRUE(legacy.lighting.localLights.empty());
        ASSERT_EQ(legacy.entities.size(), originalEntityCount + originalLights.size());
        for (size_t i = 0; i < originalEntityCount; ++i)
            EXPECT_EQ(legacy.entities[i].parent, originalParents[i]);

        // 去掉模型引用后直接用 rebuildScene + extractSceneLighting 校验姿态与全部灯光参数。
        for (auto& e : legacy.entities)
        {
            e.model.reset();
            e.materialOverrides.clear();
        }
        const auto rebuilt = Scene::rebuildScene(legacy, {});
        const auto extracted = Scene::extractSceneLighting(*rebuilt.scene);
        ASSERT_EQ(extracted.localLights.size(), originalLights.size());
        for (size_t k = 0; k < originalLights.size(); ++k)
        {
            const auto& src = originalLights[k];
            const auto& dst = extracted.localLights[k];
            const auto& entity = legacy.entities[originalEntityCount + k];
            const std::string expectedPrefix =
                src.type == Render::LocalLightType::Spot ? "Spot Light " : "Point Light ";
            EXPECT_EQ(entity.name, expectedPrefix + std::to_string(k + 1));
            EXPECT_FALSE(entity.parent.has_value());
            EXPECT_EQ(entity.transform.scale(), glm::vec3(1.0f));
            EXPECT_EQ(dst.type, src.type);
            EXPECT_EQ(dst.enabled, src.enabled);
            EXPECT_NEAR(glm::length(dst.position - src.position), 0.0f, 1e-5f);
            EXPECT_NEAR(glm::length(dst.direction - glm::normalize(src.direction)), 0.0f, 1e-5f);
            EXPECT_EQ(dst.color, src.color);
            EXPECT_FLOAT_EQ(dst.intensity, src.intensity);
            EXPECT_FLOAT_EQ(dst.range, src.range);
            EXPECT_FLOAT_EQ(dst.innerConeAngle, src.innerConeAngle);
            EXPECT_FLOAT_EQ(dst.outerConeAngle, src.outerConeAngle);
            EXPECT_EQ(dst.castShadow, src.castShadow);
        }

        // 2. 覆盖同向、反向、竖直朝向与斜向。
        for (const glm::vec3 dir :
             std::array<glm::vec3, 5>{{{0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, -1, 0}, {2, -3, 1}}})
        {
            const glm::quat q = Scene::Detail::rotationFromNegativeZ(dir);
            const glm::vec3 rotated = q * glm::vec3(0, 0, -1);
            EXPECT_NEAR(glm::length(rotated - glm::normalize(dir)), 0.0f, 1e-5f);
        }

        // 3. 无灯旧场景（mixed.json）转换后实体数量不变。
        auto mixed = Scene::readScene(*io, Utils::Utf8::toUtf8String(fixturesDir / "mixed.json"));
        const size_t mixedCount = mixed.entities.size();
        Scene::Detail::convertLegacyLocalLightsToEntities(mixed);
        EXPECT_EQ(mixed.entities.size(), mixedCount);
        EXPECT_TRUE(mixed.lighting.localLights.empty());
    }

    TEST(SceneFileTest, EntityLightJsonRoundTripAndLegacyConversionValidation)
    {
        // 1. 实体 light JSON 往返不含位置与方向，保留全部字段。
        Scene::LightComponent spot;
        spot.type = Render::LocalLightType::Spot;
        spot.enabled = false;
        spot.color = {0.25f, 0.5f, 0.75f};
        spot.intensity = 6.5f;
        spot.range = 18.0f;
        spot.innerConeAngle = 0.2f;
        spot.outerConeAngle = 0.55f;
        spot.castShadow = true;
        const std::string json = Scene::Detail::encodeEntityLightJson(spot);
        EXPECT_NE(json.find("\"spot\""), std::string::npos);
        EXPECT_EQ(json.find("\"position\""), std::string::npos);
        EXPECT_EQ(json.find("\"direction\""), std::string::npos);
        const auto decoded = Scene::Detail::decodeEntityLightJson(json, "entities[0].light");
        EXPECT_EQ(decoded, spot);

        // 非法 light JSON 报错附带字段路径。
        try
        {
            (void)Scene::Detail::decodeEntityLightJson(
                R"({"type":"spot","enabled":true,"color":[1,1,1],"intensity":1,"range":0,"innerConeAngle":0.1,"outerConeAngle":0.3})",
                "entities[2].light");
            FAIL() << "Expected invalid light JSON to throw";
        }
        catch (const Error::Exception& e)
        {
            EXPECT_EQ(e.code(), Error::Code::IO);
            EXPECT_NE(e.message().find("entities[2].light"), std::string::npos);
        }

        // 2. 先校验旧父级索引，避免越界索引误指新追加的灯光实体。
        Scene::SceneDescription badParent;
        badParent.entities.push_back({std::nullopt, Scene::Transform{}, true, "BadChild", 1u});
        badParent.lighting.localLights.push_back(Render::LocalLight{});
        try
        {
            Scene::Detail::convertLegacyLocalLightsToEntities(badParent);
            FAIL() << "Expected out-of-range parent index to throw";
        }
        catch (const Error::Exception& e)
        {
            EXPECT_EQ(e.code(), Error::Code::IO);
            EXPECT_NE(e.message().find("entities[0].parent"), std::string::npos);
        }
        EXPECT_EQ(badParent.entities.size(), 1u);

        // 3. 拒绝超限灯数与无模型材质覆盖。
        Scene::SceneDescription tooMany;
        tooMany.entities.push_back({std::nullopt, Scene::Transform{}, true, "Host", std::nullopt, {}, spot});
        tooMany.lighting.localLights.resize(Render::MAX_LOCAL_LIGHTS);
        EXPECT_THROW(Scene::Detail::convertLegacyLocalLightsToEntities(tooMany), Error::Exception);

        Scene::SceneDescription badOverride;
        badOverride.entities.push_back({std::nullopt, Scene::Transform{}, true, "NoModel", std::nullopt,
                                        {Scene::MaterialOverride{}}});
        EXPECT_FALSE(badOverride.valid());

        // 4. 空对象、组合对象及带父级灯光经 rebuildScene / captureScene 往返两次无重复灯或父级漂移。
        Scene::SceneDescription hierarchy;
        hierarchy.entities.push_back({std::nullopt, Scene::Transform({1, 2, 3}), true, "Rig"});
        hierarchy.entities.push_back({std::nullopt, Scene::Transform({0, 1, 0}), true, "Lamp", 0u, {}, spot});
        hierarchy.display.toneMapping = Render::ToneMappingMode::AcesFilmic;
        hierarchy.environmentPath = "hdri/studio.hdr";
        const auto firstPass = Scene::rebuildScene(hierarchy, {});
        const auto firstCap = Scene::captureScene(*firstPass.scene, firstPass.clearColor);
        const auto secondPass = Scene::rebuildScene(firstCap, {});
        const auto secondCap = Scene::captureScene(*secondPass.scene, secondPass.clearColor);
        ASSERT_EQ(secondCap.entities.size(), 2u);
        EXPECT_TRUE(secondCap.lighting.localLights.empty());
        EXPECT_EQ(secondCap.entities[1].parent, 0u);
        EXPECT_EQ(secondCap.entities[1].light, spot);
        EXPECT_EQ(secondCap.display.toneMapping, Render::ToneMappingMode::AcesFilmic);
        EXPECT_EQ(secondCap.environmentPath, "hdri/studio.hdr");
    }
}  // namespace
