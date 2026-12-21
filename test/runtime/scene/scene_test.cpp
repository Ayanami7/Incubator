#include "runtime/scene/scene.h"

#include <gtest/gtest.h>

#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

#include "runtime/core/error/error.h"
#include "runtime/scene/scene_description.h"
#include "runtime/scene/scene_rebuild.h"

namespace
{
    using Incubator::Scene::Camera;
    using Incubator::Scene::Entity;
    using Incubator::Scene::EntityId;
    using Incubator::Scene::EntitySnapshot;
    using Incubator::Scene::Scene;
    using Incubator::Scene::Transform;

    TEST(SceneTest, EnvironmentPathNormalizesAndSurvivesCaptureAndRebuild)
    {
        Scene scene;
        scene.setEnvironmentPath("Environments/./夜景.HDR");
        EXPECT_EQ(scene.environmentPath(), "environments/夜景.hdr");
        for (const std::string_view invalid : {"../a.hdr", "x/../../a.hdr", "/a.hdr", "C:a.hdr", "C:/a.hdr",
                                               "\\\\server\\a.hdr", "env.hdr/", ".", "\xff"})
        {
            EXPECT_THROW(scene.setEnvironmentPath(invalid), Incubator::Error::Exception);
            EXPECT_EQ(scene.environmentPath(), "environments/夜景.hdr");
        }
        const auto snapshot = Incubator::Scene::captureScene(scene, {0, 0, 0, 1});
        ASSERT_TRUE(snapshot.valid());
        EXPECT_EQ(snapshot.environmentPath, scene.environmentPath());
        const auto rebuilt = Incubator::Scene::rebuildScene(snapshot, {});
        EXPECT_EQ(rebuilt.scene->environmentPath(), scene.environmentPath());
        scene.setEnvironmentPath("");
        EXPECT_TRUE(scene.environmentPath().empty());
    }

    TEST(ScenePickingTest, EmptyOrModelFreeSceneHasNoHit)
    {
        Scene scene;
        EXPECT_FALSE(scene.pick({800, 600}, {0.5f, 0.5f}));
        scene.createEntity();
        EXPECT_FALSE(scene.pick(Incubator::Math::LineSegment{{0, 0, 1}, {0, 0, -1}}));
        EXPECT_FALSE(scene.pick({0, 600}, {0.5f, 0.5f}));
        EXPECT_FALSE(scene.pick({800, 600}, {-0.01f, 0.5f}));
        EXPECT_FALSE(scene.pick({800, 600}, {0.5f, std::numeric_limits<float>::quiet_NaN()}));
    }

    TEST(SceneNamesTest, ValidatesAndPreservesNamesThroughCaptureAndRebuild)
    {
        Scene scene;
        const auto first = scene.createEntity({}, Transform{}, false, "兔子 ##名称");
        const auto second = scene.createEntity({}, Transform{}, true, "兔子 ##名称");
        EXPECT_TRUE(scene.setName(second, "### 空格"));
        EXPECT_THROW(scene.setName(first, std::string("bad\0name", 8)), Incubator::Error::Exception);
        EXPECT_THROW(scene.setName(first, std::string("\xff", 1)), Incubator::Error::Exception);
        EXPECT_EQ(scene.find(first)->name, "兔子 ##名称");
        EXPECT_FALSE(scene.setName(EntityId{}, "ignored"));
        const auto captured = Incubator::Scene::captureScene(scene, {0, 0, 0, 1});
        auto restored = Incubator::Scene::rebuildScene(captured, {});
        ASSERT_EQ(restored.scene->entities().size(), 2u);
        EXPECT_EQ(restored.scene->entities()[0].name, "兔子 ##名称");
        EXPECT_FALSE(restored.scene->entities()[0].visible);
        EXPECT_EQ(restored.scene->entities()[1].name, "### 空格");
        EXPECT_NE(restored.scene->entities()[0].id, first);
    }

    static_assert(!std::is_copy_constructible_v<Scene> && !std::is_copy_assignable_v<Scene>);
    static_assert(!std::is_move_constructible_v<Scene> && !std::is_move_assignable_v<Scene>);
    static_assert(std::is_same_v<decltype(std::declval<Scene&>().find(EntityId{})), const Entity*>);
    static_assert(std::is_same_v<decltype(std::declval<Scene&>().entities()), std::span<const Entity>>);
    static_assert(std::is_same_v<decltype(std::declval<const Scene&>().captureEntities()), std::vector<EntitySnapshot>>);
    static_assert(std::is_same_v<decltype(std::declval<Scene&>().camera()), const Camera&>);
    static_assert(std::is_same_v<decltype(std::declval<Scene&>().lighting()), const Incubator::Render::Lighting&>);

    std::vector<EntityId> ids(const Scene& scene)
    {
        std::vector<EntityId> result;
        for (const auto& entity : scene.entities())
            result.push_back(entity.id);
        return result;
    }

    TEST(SceneDescriptionTest, CapturesAllLogicalEntitiesAndIndependentEnvironment)
    {
        using namespace Incubator;
        Scene scene;
        const Incubator::Scene::SceneDescription defaults;
        EXPECT_TRUE(defaults.valid());
        EXPECT_TRUE(defaults.entities.empty());
        EXPECT_EQ(defaults.clearColor, (std::array<float, 4>{0.12f, 0.16f, 0.22f, 1}));
        EXPECT_TRUE(Incubator::Scene::captureScene(scene, defaults.clearColor).entities.empty());
        const Transform first({1000, -2, 3}, {2, 0, 0, 2}, {-2, 0, 3});
        const auto id = scene.createEntity({}, first, false);
        scene.createEntity({}, Transform({1, 2, 3}));
        const Camera camera({4, 5, 6}, {2, 0, 2, 0}, {0.8f, 0.2f, 42});
        scene.setCamera(camera);
        const Render::Lighting lighting{{0, -4, -2}, {0.2f, 0.4f, 0.8f}, 2, 0.3f};
        scene.setLighting(lighting);
        const std::array<float, 4> color{0.2f, 0.3f, 0.4f, 0.5f};
        const auto captured = Incubator::Scene::captureScene(scene, color);
        ASSERT_EQ(captured.entities.size(), 2u);
        EXPECT_FALSE(captured.entities[0].model);
        EXPECT_FALSE(captured.entities[0].visible);
        EXPECT_EQ(captured.entities[0].transform.position(), first.position());
        EXPECT_EQ(captured.entities[0].transform.rotation(), first.rotation());
        EXPECT_EQ(captured.entities[0].transform.scale(), glm::vec3(-2, 0, 3));
        EXPECT_EQ(captured.entities[1].transform.position(), glm::vec3(1, 2, 3));
        EXPECT_EQ(captured.camera.position(), camera.position());
        EXPECT_EQ(captured.camera.rotation(), camera.rotation());
        EXPECT_FLOAT_EQ(captured.camera.perspective().verticalFov, 0.8f);
        EXPECT_FLOAT_EQ(captured.camera.perspective().nearPlane, 0.2f);
        EXPECT_FLOAT_EQ(captured.camera.perspective().farPlane, 42);
        EXPECT_EQ(captured.lighting, lighting);
        EXPECT_EQ(captured.clearColor, color);
        scene.setTransform(id, Transform{});
        scene.setCamera(Camera{});
        scene.setLighting({});
        scene.clear();
        EXPECT_EQ(captured.entities[0].transform.position(), first.position());
        EXPECT_EQ(captured.camera.position(), camera.position());
        EXPECT_EQ(captured.lighting, lighting);
    }

    TEST(SceneDescriptionTest, RejectsInvalidBackgroundAndReportsInvalidMutableValues)
    {
        using namespace Incubator;
        Scene scene;
        for (float value : {-0.01f, 1.01f, std::numeric_limits<float>::infinity(),
                            std::numeric_limits<float>::quiet_NaN()})
        {
            auto color = std::array<float, 4>{0, 0, 0, 1};
            color[3] = value;
            try
            {
                (void)Incubator::Scene::captureScene(scene, color);
                FAIL() << "Invalid background accepted";
            }
            catch (const Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Error::Code::CONFIG);
            }
        }
        Incubator::Scene::SceneDescription description;
        description.lighting.direction = {0, 0, 0};
        EXPECT_FALSE(description.valid());
        description.lighting = {};
        description.display.exposureEv = 9.0f;
        EXPECT_FALSE(description.valid());
        description.display = {};
        description.clearColor[0] = -1;
        EXPECT_FALSE(description.valid());
    }

    TEST(SceneDescriptionTest, RebuildPreservesValuesAndDoesNotPublishOnFailure)
    {
        using namespace Incubator;
        Scene old;
        const auto oldId = old.createEntity({}, Transform({3, 4, 5}, {2, 0, 1, 0}, {-1, 0, 2}), false);
        old.createEntity();
        old.setCamera(Camera({2, 3, 4}, {1, 0, 1, 0}, {0.9f, 0.2f, 20}));
        old.setLighting({{0, -3, -2}, {0.3f, 0.6f, 0.8f}, 2, 0.4f});
        old.setDisplay({Render::ToneMappingMode::Off, -2.5f});
        auto input = Incubator::Scene::captureScene(old, {0.2f, 0.3f, 0.4f, 0.5f});
        const auto rebuilt = Incubator::Scene::rebuildScene(input, {});
        ASSERT_EQ(rebuilt.scene->entities().size(), 2u);
        EXPECT_NE(rebuilt.scene->entities()[0].id, oldId);
        EXPECT_FALSE(rebuilt.scene->entities()[0].visible);
        EXPECT_EQ(rebuilt.scene->entities()[0].transform.matrix(), input.entities[0].transform.matrix());
        EXPECT_EQ(rebuilt.scene->camera().position(), input.camera.position());
        EXPECT_EQ(rebuilt.scene->camera().rotation(), input.camera.rotation());
        EXPECT_FLOAT_EQ(rebuilt.scene->camera().perspective().farPlane, 20);
        EXPECT_EQ(rebuilt.scene->lighting(), input.lighting);
        EXPECT_EQ(rebuilt.scene->display(), input.display);
        EXPECT_EQ(rebuilt.clearColor, input.clearColor);
        const auto again = Incubator::Scene::captureScene(*rebuilt.scene, rebuilt.clearColor);
        EXPECT_EQ(again.entities[0].transform.matrix(), input.entities[0].transform.matrix());
        EXPECT_FALSE(again.entities[0].model);

        input.entities[0].model = Model::ModelReference("models/test.gltf");
        int calls = 0;
        auto nullResolver = [&](const Model::ModelReference&) -> std::shared_ptr<const Model::PreparedModel> {
            ++calls;
            return {};
        };
        input.clearColor[0] = -1;
        EXPECT_THROW(Incubator::Scene::rebuildScene(input, nullResolver), Error::Exception);
        EXPECT_EQ(calls, 0);
        input.clearColor[0] = 0.2f;
        EXPECT_THROW(Incubator::Scene::rebuildScene(input, nullResolver), Error::Exception);
        EXPECT_EQ(calls, 1);
        EXPECT_EQ(old.find(oldId)->transform.position(), glm::vec3(3, 4, 5));
        EXPECT_FALSE(old.find(oldId)->visible);
        EXPECT_THROW(Incubator::Scene::rebuildScene(input, {}), Error::Exception);
        const Incubator::Scene::SceneDescription empty;
        EXPECT_TRUE(Incubator::Scene::rebuildScene(empty, {}).scene->entities().empty());
    }

    TEST(SceneEntityCpuTest, DefaultsAndLogicalEntitiesOwnIndependentValues)
    {
        Scene scene;
        EXPECT_TRUE(scene.entities().empty());
        EXPECT_FALSE(EntityId{}.valid());
        EXPECT_EQ(scene.find({}), nullptr);
        EXPECT_EQ(scene.camera().matrices({800, 600}).view, glm::mat4(1));
        const auto first = scene.createEntity();
        Transform input({1, 2, 3}, {1, 0, 0, 1}, {2, -3, 0});
        const auto second = scene.createEntity({}, input, false);
        ASSERT_TRUE(first.valid());
        ASSERT_TRUE(second.valid());
        EXPECT_NE(first, second);
        ASSERT_NE(scene.find(first), nullptr);
        ASSERT_NE(scene.find(second), nullptr);
        EXPECT_EQ(scene.find(first)->id, first);
        EXPECT_EQ(scene.find(first)->transform.matrix(), glm::mat4(1));
        EXPECT_TRUE(scene.find(first)->visible);
        EXPECT_EQ(scene.find(first)->model, nullptr);
        EXPECT_EQ(scene.find(second)->transform.matrix(), input.matrix());
        EXPECT_FALSE(scene.find(second)->visible);
        EXPECT_EQ(scene.find(second)->model, nullptr);
        input.setPosition({9, 9, 9});
        EXPECT_EQ(scene.find(second)->transform.position(), glm::vec3(1, 2, 3));
    }

    TEST(SceneEntityCpuTest, DuplicateCopiesValuesWithNewIdentityAndRejectsMissingSource)
    {
        Scene scene;
        const Transform transform({1, 2, 3}, glm::angleAxis(0.7f, glm::vec3(0, 1, 0)), {-2, 0, 4});
        const auto source = scene.createEntity({}, transform, false, "同名 ##");
        const auto other = scene.createEntity({}, Transform{}, true, "同名 ##");
        EXPECT_FALSE(scene.duplicateEntity({}).valid());
        const auto duplicate = scene.duplicateEntity(source);
        ASSERT_TRUE(duplicate.valid());
        EXPECT_NE(duplicate, source);
        ASSERT_NE(scene.find(source), nullptr);
        ASSERT_NE(scene.find(duplicate), nullptr);
        EXPECT_EQ(scene.find(source)->name, "同名 ##");
        EXPECT_EQ(scene.find(duplicate)->name, scene.find(source)->name);
        EXPECT_EQ(scene.find(duplicate)->transform.matrix(), transform.matrix());
        EXPECT_FALSE(scene.find(duplicate)->visible);
        EXPECT_FALSE(scene.find(duplicate)->model);
        EXPECT_EQ(scene.find(other)->name, "同名 ##");
        ASSERT_TRUE(scene.destroyEntity(source));
        EXPECT_FALSE(scene.duplicateEntity(source).valid());
        EXPECT_EQ(scene.entities().size(), 2u);
        EXPECT_NE(scene.find(duplicate), nullptr);
    }

    TEST(SceneEntityCpuTest, MutationsPreserveCreationOrderAndOtherEntityState)
    {
        Scene scene;
        const auto first = scene.createEntity();
        const auto second = scene.createEntity();
        const auto third = scene.createEntity();
        Transform moved({1, 2, 3}, {1, 0, 0, 1}, {2, 3, 4});
        ASSERT_TRUE(scene.setTransform(second, moved));
        ASSERT_TRUE(scene.setVisible(second, false));
        ASSERT_TRUE(scene.setModel(second, {}));
        EXPECT_EQ(ids(scene), (std::vector{first, second, third}));
        EXPECT_EQ(scene.find(second)->transform.matrix(), moved.matrix());
        EXPECT_FALSE(scene.find(second)->visible);
        for (const auto id : {first, third})
        {
            EXPECT_EQ(scene.find(id)->transform.matrix(), glm::mat4(1));
            EXPECT_TRUE(scene.find(id)->visible);
            EXPECT_EQ(scene.find(id)->model, nullptr);
        }
        ASSERT_TRUE(scene.setVisible(second, true));
        EXPECT_TRUE(scene.find(second)->visible);
    }

    TEST(SceneEntityCpuTest, DeletionClearAndContainerGrowthPreserveIdsWithoutReuse)
    {
        Scene scene;
        const auto first = scene.createEntity();
        const auto middle = scene.createEntity();
        const auto last = scene.createEntity();
        ASSERT_TRUE(scene.destroyEntity(middle));
        EXPECT_EQ(scene.find(middle), nullptr);
        EXPECT_FALSE(scene.destroyEntity(middle));
        const auto added = scene.createEntity();
        EXPECT_NE(added, middle);
        EXPECT_EQ(ids(scene), (std::vector{first, last, added}));
        // vector 扩容后按 ID 重新获取实体，不要保留先前借用的指针或视图。
        for (int count = 0; count < 32; ++count)
            scene.createEntity();
        EXPECT_EQ(scene.find(first)->id, first);
        EXPECT_EQ(scene.find(last)->id, last);
        EXPECT_EQ(scene.find(added)->id, added);
        const auto old = ids(scene);
        scene.clear();
        EXPECT_TRUE(scene.entities().empty());
        const auto fresh = scene.createEntity();
        for (const auto id : old)
        {
            EXPECT_EQ(scene.find(id), nullptr);
            EXPECT_NE(fresh, id);
        }
        EXPECT_NE(fresh, middle);
        EXPECT_EQ(ids(scene), (std::vector{fresh}));
        ASSERT_TRUE(scene.destroyEntity(fresh));
        EXPECT_TRUE(scene.entities().empty());
        scene.clear();
    }

    TEST(SceneEntityCpuTest, MissingDeletedClearedAndForeignIdsCannotModifyAnotherEntity)
    {
        Scene scene;
        Scene other;
        const auto live = scene.createEntity();
        const auto foreign = other.createEntity();
        const auto deleted = scene.createEntity();
        ASSERT_TRUE(scene.destroyEntity(deleted));
        const auto cleared = other.createEntity();
        other.clear();
        const auto otherLive = other.createEntity();
        EXPECT_NE(live, otherLive);
        EXPECT_EQ(other.find(live), nullptr);
        for (const auto id : {EntityId{}, foreign, deleted, cleared, otherLive})
        {
            EXPECT_EQ(scene.find(id), nullptr);
            EXPECT_FALSE(scene.setTransform(id, Transform({9, 9, 9})));
            EXPECT_FALSE(scene.setVisible(id, false));
            EXPECT_FALSE(scene.setModel(id, {}));
            EXPECT_FALSE(scene.destroyEntity(id));
            EXPECT_EQ(ids(scene), (std::vector{live}));
            EXPECT_EQ(scene.find(live)->transform.matrix(), glm::mat4(1));
            EXPECT_TRUE(scene.find(live)->visible);
            EXPECT_EQ(scene.find(live)->model, nullptr);
        }
        EXPECT_FALSE(other.setVisible(live, false));
        EXPECT_FALSE(other.destroyEntity(live));
        EXPECT_TRUE(other.find(otherLive)->visible);
    }

    TEST(SceneEntityCpuTest, SceneDestructionAndInterleavedCreationDoNotReuseIdentities)
    {
        std::vector<EntityId> old;
        {
            Scene first;
            Scene second;
            old = {first.createEntity(), second.createEntity(), first.createEntity(), second.createEntity()};
            for (size_t index = 1; index < old.size(); ++index)
                EXPECT_GT(old[index].value(), old[index - 1].value());
        }
        Scene fresh;
        const auto id = fresh.createEntity();
        EXPECT_GT(id.value(), old.back().value());
        for (const auto previous : old)
        {
            EXPECT_EQ(fresh.find(previous), nullptr);
            EXPECT_FALSE(fresh.destroyEntity(previous));
        }
        EXPECT_EQ(ids(fresh), (std::vector{id}));
    }

    TEST(SceneEntityCpuTest, LightingValidationPreservesOwnedValueAndClearKeepsIt)
    {
        using Incubator::Render::Lighting;
        Scene scene;
        EXPECT_EQ(scene.lighting().direction, glm::vec3(0, 0, -1));
        EXPECT_EQ(scene.lighting().color, glm::vec3(1));
        EXPECT_EQ(scene.lighting().intensity, 1);
        EXPECT_EQ(scene.lighting().ambient, 0.1f);
        EXPECT_TRUE(scene.lighting().valid());
        Lighting input{{0, 0, -5}, {0.25f, 0.5f, 1}, 0, 0.8f};
        const auto expected = input;
        scene.setLighting(input);
        input.direction = {2, 0, 0};
        EXPECT_EQ(scene.lighting(), expected);

        std::vector<Lighting> invalids;
        auto zero = expected;
        zero.direction = glm::vec3(0);
        invalids.push_back(zero);
        for (const float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                    -std::numeric_limits<float>::infinity()})
        {
            for (int axis = 0; axis < 3; ++axis)
            {
                auto direction = expected;
                direction.direction[axis] = invalid;
                invalids.push_back(direction);
                auto color = expected;
                color.color[axis] = invalid;
                invalids.push_back(color);
            }
            auto intensity = expected;
            intensity.intensity = invalid;
            invalids.push_back(intensity);
            auto ambient = expected;
            ambient.ambient = invalid;
            invalids.push_back(ambient);
        }
        for (const float outside : {-0.1f, 1.1f})
        {
            for (int axis = 0; axis < 3; ++axis)
            {
                auto color = expected;
                color.color[axis] = outside;
                invalids.push_back(color);
            }
            auto ambient = expected;
            ambient.ambient = outside;
            invalids.push_back(ambient);
        }
        auto negative = expected;
        negative.intensity = -0.1f;
        invalids.push_back(negative);
        for (const auto& invalid : invalids)
        {
            EXPECT_FALSE(invalid.valid());
            try
            {
                scene.setLighting(invalid);
                FAIL() << "Invalid scene lighting was accepted";
            }
            catch (const Incubator::Error::Exception& error)
            {
                EXPECT_EQ(error.code(), Incubator::Error::Code::CONFIG);
            }
            EXPECT_EQ(scene.lighting(), expected);
        }
        scene.createEntity();
        scene.clear();
        EXPECT_TRUE(scene.entities().empty());
        EXPECT_EQ(scene.lighting(), expected);
        Scene fresh;
        EXPECT_EQ(fresh.lighting(), Lighting{});
    }

    TEST(SceneEntityCpuTest, CameraReplacementOwnsItsValueAndSurvivesClear)
    {
        Scene scene;
        Scene other;
        Camera camera({1, 2, 3}, {1, 0, 1, 0}, {glm::radians(60.0f), 0.5f, 20});
        const auto expected = camera.matrices({800, 600});
        scene.setCamera(camera);
        camera.setPosition({9, 9, 9});
        const auto old = scene.createEntity();
        scene.clear();
        EXPECT_EQ(scene.find(old), nullptr);
        EXPECT_TRUE(scene.entities().empty());
        EXPECT_EQ(scene.camera().position(), glm::vec3(1, 2, 3));
        EXPECT_EQ(scene.camera().matrices({800, 600}).view, expected.view);
        EXPECT_EQ(scene.camera().matrices({800, 600}).projection, expected.projection);
        EXPECT_EQ(other.camera().position(), glm::vec3(0));
        EXPECT_EQ(other.camera().matrices({800, 600}).view, glm::mat4(1));
        scene.createEntity();
        EXPECT_EQ(scene.camera().matrices({800, 600}).view, expected.view);
    }

    TEST(SceneEntityCpuTest, RestoreEntitiesPreservesIdentitiesRejectsInvalidInputAndAdvancesAllocator)
    {
        Scene scene;
        const auto first = scene.createEntity({}, Transform({1, 2, 3}), true, "实体一");
        const auto second = scene.createEntity({}, Transform({4, 5, 6}), false, "实体二");
        const auto snapshot = scene.captureEntities();

        // 破坏性清空后还原：原始 ID、列表顺序和字段完整恢复。
        scene.clear();
        EXPECT_TRUE(scene.entities().empty());
        scene.restoreEntities(snapshot);
        ASSERT_EQ(scene.entities().size(), 2u);
        EXPECT_EQ(scene.entities()[0].id, first);
        EXPECT_EQ(scene.entities()[0].name, "实体一");
        EXPECT_EQ(scene.entities()[0].transform.position(), glm::vec3(1, 2, 3));
        EXPECT_EQ(scene.entities()[1].id, second);
        EXPECT_FALSE(scene.entities()[1].visible);

        // 还原后新建与复制实体 ID 严格大于已还原的最大 ID，绝不冲突。
        const auto created = scene.createEntity();
        const auto duplicated = scene.duplicateEntity(first);
        EXPECT_GT(created.value(), second.value());
        EXPECT_GT(duplicated.value(), created.value());

        // 非法还原输入（无效 ID、重复 ID、非法名称）抛出 CONFIG 且不破坏既有实体。
        const auto before = scene.entities().size();
        auto invalidId = snapshot;
        invalidId[0].id = EntityId{};
        EXPECT_THROW(scene.restoreEntities(invalidId), Incubator::Error::Exception);
        EXPECT_EQ(scene.entities().size(), before);

        auto duplicateId = snapshot;
        duplicateId[1].id = first;
        EXPECT_THROW(scene.restoreEntities(duplicateId), Incubator::Error::Exception);
        EXPECT_EQ(scene.entities().size(), before);

        auto badName = snapshot;
        badName[0].name = std::string("\xff", 1);
        EXPECT_THROW(scene.restoreEntities(badName), Incubator::Error::Exception);
        EXPECT_EQ(scene.entities().size(), before);

        // 空列表还原等同于清空实体集合。
        scene.restoreEntities({});
        EXPECT_TRUE(scene.entities().empty());
    }

    TEST(SceneEntityCpuTest, HierarchyWorldMatrixReparentDuplicateDeleteAndCycleGuards)
    {
        Scene scene;
        Scene other;
        const auto foreign = other.createEntity();

        const Transform rootTx({2.0f, 0.0f, -1.0f}, glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 1, 0)),
                               {1.0f, 1.0f, 1.0f});
        const Transform midTx({1.0f, 2.0f, 0.0f}, {1, 0, 0, 0}, {2.0f, 0.5f, 3.0f});
        const Transform leafTx({0.5f, -1.0f, 4.0f});

        const auto root = scene.createEntity({}, rootTx, true, "Root");
        const auto mid = scene.createEntity({}, midTx, true, "Mid");
        const auto leaf = scene.createEntity({}, leafTx, true, "Leaf");

        ASSERT_TRUE(scene.setParent(mid, root));
        ASSERT_TRUE(scene.setParent(leaf, mid));
        EXPECT_TRUE(scene.hasChildren(root));
        EXPECT_TRUE(scene.hasChildren(mid));
        EXPECT_FALSE(scene.hasChildren(leaf));
        EXPECT_EQ(scene.find(mid)->transform.matrix(), midTx.matrix());
        EXPECT_EQ(scene.find(leaf)->transform.matrix(), leafTx.matrix());

        const auto expectMatNear = [](const glm::mat4& a, const glm::mat4& b) {
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    EXPECT_NEAR(a[c][r], b[c][r], 1e-5f);
        };
        const auto expectedLeaf = rootTx.matrix() * midTx.matrix() * leafTx.matrix();
        ASSERT_TRUE(scene.worldMatrix(leaf).has_value());
        expectMatNear(*scene.worldMatrix(leaf), expectedLeaf);

        // 修改父级影响后代；修改子级局部值不改变父级。
        const Transform movedRoot({-3.0f, 1.0f, 2.0f}, rootTx.rotation(), rootTx.scale());
        ASSERT_TRUE(scene.setTransform(root, movedRoot));
        expectMatNear(*scene.worldMatrix(leaf), movedRoot.matrix() * midTx.matrix() * leafTx.matrix());
        const Transform movedLeaf({9.0f, 8.0f, 7.0f});
        ASSERT_TRUE(scene.setTransform(leaf, movedLeaf));
        expectMatNear(*scene.worldMatrix(root), movedRoot.matrix());

        // 重复设置同一父级无副作用；无效父级、跨场景父级、自挂接和循环均拒绝且保持原关系。
        EXPECT_TRUE(scene.setParent(leaf, mid));
        EXPECT_FALSE(scene.setParent(root, root));
        EXPECT_FALSE(scene.setParent(root, foreign));
        EXPECT_TRUE(scene.setParent(root, EntityId{}));
        EXPECT_FALSE(scene.setParent(root, mid));
        EXPECT_FALSE(scene.setParent(root, leaf));
        EXPECT_FALSE(scene.setParent(EntityId{}, root));
        EXPECT_EQ(scene.find(root)->parent, EntityId{});
        EXPECT_EQ(scene.find(mid)->parent, root);
        EXPECT_EQ(scene.find(leaf)->parent, mid);

        // 复制保留同一父级但不连带子树；有子级不可单独删除。
        const auto midCopy = scene.duplicateEntity(mid);
        ASSERT_TRUE(midCopy.valid());
        EXPECT_EQ(scene.find(midCopy)->parent, root);
        EXPECT_FALSE(scene.hasChildren(midCopy));
        EXPECT_FALSE(scene.destroyEntity(root));
        EXPECT_FALSE(scene.destroyEntity(mid));
        EXPECT_TRUE(scene.destroyEntity(midCopy));

        // 解除挂接保留局部值。
        ASSERT_TRUE(scene.setParent(leaf, EntityId{}));
        EXPECT_EQ(scene.find(leaf)->parent, EntityId{});
        EXPECT_EQ(scene.find(leaf)->transform.matrix(), movedLeaf.matrix());
        expectMatNear(*scene.worldMatrix(leaf), movedLeaf.matrix());
        EXPECT_FALSE(scene.hasChildren(mid));
        EXPECT_TRUE(scene.destroyEntity(mid));
        EXPECT_TRUE(scene.destroyEntity(root));

        scene.clear();
        EXPECT_TRUE(scene.entities().empty());
        EXPECT_FALSE(scene.worldMatrix(leaf).has_value());
    }

    TEST(SceneEntityCpuTest, RestoreEntitiesValidatesParentOrderAndRejectsCyclesWithoutMutation)
    {
        Scene scene;
        const auto child = scene.createEntity({}, Transform({1, 0, 0}), true, "Child");
        const auto parent = scene.createEntity({}, Transform({0, 2, 0}), true, "Parent");
        ASSERT_TRUE(scene.setParent(child, parent));

        const auto snapshot = scene.captureEntities();
        ASSERT_TRUE(scene.setName(child, "Changed"));
        ASSERT_TRUE(scene.setVisible(child, false));
        ASSERT_TRUE(scene.setTransform(child, Transform({7, 8, 9})));
        ASSERT_TRUE(scene.setParent(child, {}));
        ASSERT_TRUE(scene.destroyEntity(parent));
        ASSERT_TRUE(scene.destroyEntity(child));
        ASSERT_EQ(snapshot.size(), 2u);
        EXPECT_EQ(snapshot[0].name, "Child");
        EXPECT_TRUE(snapshot[0].visible);
        EXPECT_EQ(snapshot[0].transform.position(), glm::vec3(1, 0, 0));
        EXPECT_EQ(snapshot[0].parent, parent);
        scene.restoreEntities(snapshot);
        ASSERT_EQ(scene.entities().size(), 2u);
        EXPECT_EQ(scene.entities()[0].id, child);
        EXPECT_EQ(scene.entities()[0].parent, parent);
        EXPECT_EQ(scene.entities()[1].id, parent);
        EXPECT_EQ(scene.entities()[1].parent, EntityId{});

        // 缺失父级、自指、循环均抛出异常且保持原有实体列表。
        {
            auto missingParent = snapshot;
            const auto extra = scene.createEntity();
            EXPECT_GT(extra.value(), parent.value());
            missingParent[0].parent = extra;
            EXPECT_THROW(scene.restoreEntities(missingParent), Incubator::Error::Exception);
            EXPECT_EQ(scene.entities().size(), 3u);
        }
        {
            auto selfParent = snapshot;
            selfParent[1].parent = parent;
            EXPECT_THROW(scene.restoreEntities(selfParent), Incubator::Error::Exception);
            EXPECT_EQ(scene.entities().size(), 3u);
        }
        {
            auto cycle = snapshot;
            cycle[1].parent = child;
            EXPECT_THROW(scene.restoreEntities(cycle), Incubator::Error::Exception);
            EXPECT_EQ(scene.entities().size(), 3u);
        }
    }

    TEST(SceneEntityCpuTest, IndexedLookupStaysConsistentAcrossCreateDestroyReparentAndRestore)
    {
        Scene scene;
        std::vector<EntityId> created;
        for (int i = 0; i < 8; ++i)
        {
            created.push_back(scene.createEntity({}, Transform({static_cast<float>(i), 0.0f, 0.0f}), true,
                                                 "Entity-" + std::to_string(i)));
        }
        // 构建跨索引层级：Entity-7 -> Entity-1 -> Entity-4
        ASSERT_TRUE(scene.setParent(created[4], created[1]));
        ASSERT_TRUE(scene.setParent(created[7], created[4]));

        // 删除头部、中间和尾部无子级实体，验证索引重排与创建顺序维持一致。
        EXPECT_TRUE(scene.destroyEntity(created[0]));
        EXPECT_TRUE(scene.destroyEntity(created[3]));
        EXPECT_TRUE(scene.destroyEntity(created[6]));
        EXPECT_EQ(ids(scene), (std::vector{created[1], created[2], created[4], created[5], created[7]}));
        EXPECT_EQ(scene.find(created[0]), nullptr);
        EXPECT_EQ(scene.find(created[3]), nullptr);
        EXPECT_EQ(scene.find(created[6]), nullptr);
        for (const auto id : {created[1], created[2], created[4], created[5], created[7]})
        {
            const auto* entity = scene.find(id);
            ASSERT_NE(entity, nullptr);
            EXPECT_EQ(entity->id, id);
        }

        // 在被删除移位后重新挂接并验证世界矩阵及失败回滚后的索引稳定性。
        ASSERT_TRUE(scene.setParent(created[5], created[2]));
        ASSERT_TRUE(scene.setName(created[7], "UpdatedLeaf"));
        EXPECT_EQ(scene.find(created[7])->name, "UpdatedLeaf");
        ASSERT_TRUE(scene.worldMatrix(created[7]).has_value());
        EXPECT_FLOAT_EQ((*scene.worldMatrix(created[7]))[3][0], 1.0f + 4.0f + 7.0f);
        EXPECT_FLOAT_EQ((*scene.worldMatrix(created[5]))[3][0], 2.0f + 5.0f);

        const auto snapshot = scene.captureEntities();
        auto broken = snapshot;
        broken[0].id = EntityId{};
        EXPECT_THROW(scene.restoreEntities(broken), Incubator::Error::Exception);
        // 失败恢复后原索引和查找仍完整有效，删除后继新增也持续对齐。
        EXPECT_EQ(scene.find(created[7])->name, "UpdatedLeaf");
        EXPECT_TRUE(scene.destroyEntity(created[5]));
        EXPECT_FALSE(scene.destroyEntity(created[4]));
        const auto tail = scene.createEntity({}, Transform({10.0f, 0.0f, 0.0f}), true, "Tail");
        ASSERT_NE(scene.find(tail), nullptr);
        EXPECT_EQ(scene.entities().back().id, tail);

        scene.restoreEntities(snapshot);
        EXPECT_EQ(scene.find(tail), nullptr);
        EXPECT_EQ(ids(scene), (std::vector{created[1], created[2], created[4], created[5], created[7]}));
        EXPECT_FLOAT_EQ((*scene.worldMatrix(created[5]))[3][0], 2.0f + 5.0f);

        scene.clear();
        EXPECT_TRUE(scene.entities().empty());
        for (const auto id : created)
            EXPECT_EQ(scene.find(id), nullptr);
    }

    TEST(SceneTest, RenderSettingsValidationPreservesPreviousValuesAndSurvivesClear)
    {
        using namespace Incubator;
        Scene scene;
        EXPECT_EQ(scene.shadows(), Incubator::Scene::defaultSceneShadows());
        EXPECT_FALSE(scene.iblEnabled());
        EXPECT_FALSE(scene.fxaaEnabled());

        Render::ShadowSettings custom;
        custom.enabled = false;
        custom.center = {1.0f, 2.0f, 3.0f};
        custom.halfExtent = {12.0f, 8.0f};
        custom.nearPlane = 0.2f;
        custom.farPlane = 45.0f;
        custom.depthBias = 0.002f;
        custom.resolution = 2048u;
        custom.normalBias = 0.015f;
        custom.fitToBounds = true;
        custom.cascadeCount = 3u;
        custom.cascadeSplitLambda = 0.75f;
        custom.maxDistance = 90.0f;
        custom.cascadeBlendRatio = 0.2f;
        custom.spotShadowResolution = 1024u;
        custom.spotShadowDepthBias = 0.003f;
        custom.spotShadowNormalBias = 0.04f;
        scene.setShadows(custom);
        scene.setIblEnabled(true);
        scene.setFxaaEnabled(true);
        EXPECT_EQ(scene.shadows(), custom);
        EXPECT_TRUE(scene.iblEnabled());
        EXPECT_TRUE(scene.fxaaEnabled());

        for (const auto& invalid : {
                 [] { Render::ShadowSettings s; s.resolution = 1000u; return s; }(),
                 [] { Render::ShadowSettings s; s.resolution = 256u; return s; }(),
                 [] { Render::ShadowSettings s; s.spotShadowResolution = 4096u; return s; }(),
                 [] { Render::ShadowSettings s; s.cascadeCount = 5u; return s; }(),
                 [] { Render::ShadowSettings s; s.nearPlane = 10.0f; s.farPlane = 5.0f; return s; }(),
                 [] { Render::ShadowSettings s; s.depthBias = -0.001f; return s; }(),
                 [] { Render::ShadowSettings s; s.spotShadowNormalBias = -0.01f; return s; }(),
             })
        {
            EXPECT_FALSE(invalid.valid());
            EXPECT_THROW(scene.setShadows(invalid), Error::Exception);
            EXPECT_EQ(scene.shadows(), custom);
        }

        scene.createEntity({}, Transform{}, true, "Prop");
        scene.clear();
        EXPECT_EQ(scene.shadows(), custom);
        EXPECT_TRUE(scene.iblEnabled());
        EXPECT_TRUE(scene.fxaaEnabled());
    }
}  // namespace
