#include "runtime/scene/scene_file.h"
#include "runtime/scene/scene_rebuild.h"

#include <gtest/gtest.h>

#include <glm/gtc/constants.hpp>
#include <limits>

#include "runtime/core/error/error.h"

namespace
{
    using namespace Incubator;

    TEST(SceneGameCameraTest, HiddenCameraUsesWorldOriginAndPureRotation)
    {
        Scene::Scene scene;
        scene.setCamera(Scene::Camera({0, 0, 8}));
        const auto yaw = glm::angleAxis(0.7f, glm::vec3(0, 1, 0));
        const auto pitch = glm::angleAxis(-0.4f, glm::vec3(1, 0, 0));
        const Scene::Transform local({1, 2, 3}, pitch, {-1, 2, 1});
        const Scene::Transform base({3, 4, 5}, yaw, {-2, 3, 0.5f});
        const auto child = scene.createEntity({}, local, false);
        const auto parent = scene.createEntity({}, base);
        ASSERT_TRUE(scene.setParent(child, parent));
        ASSERT_TRUE(scene.setLight(child, {}));
        const Scene::Perspective projection{1.1f, 0.2f, 90.0f};
        ASSERT_TRUE(scene.setCameraComponent(child, {projection, true}));
        const auto camera = scene.primaryCamera();
        ASSERT_TRUE(camera);
        const glm::vec3 expected(base.matrix() * glm::vec4(local.position(), 1));
        EXPECT_LT(glm::distance(camera->position(), expected), 1e-5f);
        EXPECT_NEAR(std::abs(glm::dot(camera->rotation(), yaw * pitch)), 1.0f, 1e-5f);
        EXPECT_EQ(camera->perspective(), projection);
        EXPECT_EQ(scene.camera().position(), glm::vec3(0, 0, 8));
        ASSERT_TRUE(scene.setTransform(parent, Scene::Transform{}));
        EXPECT_EQ(scene.primaryCamera()->position(), local.position());
    }

    TEST(SceneGameCameraTest, SwitchDuplicateRestoreAndRemovalKeepAtMostOnePrimary)
    {
        Scene::Scene scene;
        const auto a = scene.createEntity();
        const auto b = scene.createEntity();
        EXPECT_FALSE(scene.primaryCamera());
        ASSERT_TRUE(scene.setCameraComponent(a, {{}, true}));
        ASSERT_TRUE(scene.setCameraComponent(b, {}));
        const auto snapshot = scene.captureEntities();
        ASSERT_TRUE(scene.setCameraComponent(b, {{}, true}));
        EXPECT_FALSE(scene.lookup(a)->camera->primary);
        EXPECT_TRUE(scene.lookup(b)->camera->primary);
        const auto copy = scene.duplicateEntity(b);
        ASSERT_TRUE(scene.lookup(copy)->camera);
        EXPECT_FALSE(scene.lookup(copy)->camera->primary);
        EXPECT_TRUE(scene.lookup(b)->camera->primary);
        ASSERT_TRUE(scene.setCameraComponent(b, {}));
        EXPECT_FALSE(scene.primaryCamera());

        scene.restoreEntities(snapshot);
        EXPECT_TRUE(scene.lookup(a)->camera->primary);
        EXPECT_FALSE(scene.lookup(b)->camera->primary);
        auto bad = snapshot;
        bad[1].camera->primary = true;
        EXPECT_THROW(scene.restoreEntities(bad), Error::Exception);
        bad[1].camera->primary = false;
        bad[1].camera->perspective.nearPlane = 0;
        EXPECT_THROW(scene.restoreEntities(bad), Error::Exception);
        EXPECT_TRUE(scene.lookup(a)->camera->primary);
        EXPECT_EQ(scene.lookup(b)->camera, snapshot[1].camera);

        ASSERT_TRUE(scene.removeCameraComponent(a));
        EXPECT_FALSE(scene.primaryCamera());
        ASSERT_TRUE(scene.setCameraComponent(a, {{}, true}));
        ASSERT_TRUE(scene.destroyEntity(a));
        EXPECT_FALSE(scene.primaryCamera());
        EXPECT_FALSE(scene.setCameraComponent(a, {{}, true}));
        EXPECT_FALSE(scene.removeCameraComponent(a));
    }

    TEST(SceneGameCameraTest, InvalidProjectionCannotReplacePrimary)
    {
        Scene::Scene scene;
        const auto first = scene.createEntity();
        const auto second = scene.createEntity();
        ASSERT_TRUE(scene.setCameraComponent(first, {{}, true}));
        const auto inf = std::numeric_limits<float>::infinity();
        for (const auto p : {Scene::Perspective{0, 1, 10}, Scene::Perspective{glm::pi<float>(), 1, 10},
                             Scene::Perspective{1, 0, 10}, Scene::Perspective{1, 1, 1},
                             Scene::Perspective{1, 2, 1}, Scene::Perspective{1, 1, inf}})
        {
            EXPECT_THROW(scene.setCameraComponent(second, {p, true}), Error::Exception);
            EXPECT_FALSE(scene.lookup(second)->camera);
            EXPECT_TRUE(scene.lookup(first)->camera->primary);
        }
    }

    TEST(SceneGameCameraTest, EntityCameraRoundTripPreservesHierarchyAndObserver)
    {
        Scene::Scene scene;
        scene.setCamera(Scene::Camera({3, 1, 9}));
        const auto child = scene.createEntity({}, Scene::Transform({0, 1, 3}));
        const auto parent = scene.createEntity({}, Scene::Transform({2, 0, 1}));
        ASSERT_TRUE(scene.setParent(child, parent));
        ASSERT_TRUE(scene.setLight(parent, {}));
        const auto encode = [&] { return Scene::encodeScene(Scene::captureScene(scene, {0, 0, 0, 1})); };
        const auto previous = encode();
        EXPECT_NE(previous.find("\"minorVersion\": 6"), std::string::npos);
        EXPECT_FALSE(Scene::decodeScene(previous).entities.at(0).camera);
        ASSERT_TRUE(scene.setCameraComponent(parent, {}));
        EXPECT_NE(encode().find("\"minorVersion\": 7"), std::string::npos);
        ASSERT_TRUE(scene.setCameraComponent(child, {{0.8f, 0.15f, 70.0f}, true}));
        const auto decoded = Scene::decodeScene(encode());
        auto rebuilt = Scene::rebuildScene(decoded, {});
        ASSERT_EQ(rebuilt.scene->entityCount(), 2u);
        EXPECT_EQ(rebuilt.scene->entityAt(0).parent, rebuilt.scene->entityAt(1).id);
        EXPECT_EQ(rebuilt.scene->entityAt(1).light, scene.lookup(parent)->light);
        EXPECT_EQ(rebuilt.scene->camera().position(), scene.camera().position());
        ASSERT_TRUE(rebuilt.scene->primaryCamera());
        EXPECT_EQ(rebuilt.scene->primaryCamera()->position(), glm::vec3(2, 1, 4));
        EXPECT_EQ(rebuilt.scene->primaryCamera()->perspective(), scene.primaryCamera()->perspective());
        ASSERT_TRUE(scene.removeCameraComponent(child));
        ASSERT_TRUE(scene.removeCameraComponent(parent));
        EXPECT_EQ(encode(), previous);
    }

    TEST(SceneGameCameraTest, RejectsInvalidDescriptionsAndReportsEntityPathOnRead)
    {
        Scene::SceneDescription description;
        description.entities.resize(2);
        description.entities[0].camera = Scene::CameraComponent{{}, true};
        description.entities[1].camera = Scene::CameraComponent{};
        const auto text = Scene::encodeScene(description);
        const auto reject = [&](const std::string& from, const std::string& to, const char* field) {
            auto json = text;
            const auto at = json.find(from);
            ASSERT_NE(at, std::string::npos);
            json.replace(at, from.size(), to);
            try
            {
                (void)Scene::decodeScene(json);
                FAIL() << field;
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::IO);
                EXPECT_NE(error.message().find(field), std::string::npos) << error.message();
            }
        };
        reject("\"primary\": false", "\"primary\": true", "entities[1].camera.primary");
        reject("\"farPlane\": 100", "\"farPlane\": 0", "entities[0].camera.perspective");
        reject("\"primary\": true", "\"primary\": 1", "entities[0].camera.primary");
        const auto rejectDescription = [&](const char* field) {
            EXPECT_FALSE(description.valid());
            EXPECT_THROW(Scene::rebuildScene(description, {}), Error::Exception);
            try
            {
                (void)Scene::encodeScene(description);
                FAIL() << field;
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::CONFIG);
                EXPECT_NE(error.message().find(field), std::string::npos) << error.message();
            }
        };
        description.entities[1].camera->primary = true;
        rejectDescription("entities[1].camera.primary");
        description.entities[1].camera = Scene::CameraComponent{{1, 2, 1}, false};
        rejectDescription("entities[1].camera.perspective");
    }
}  // namespace
