#include "runtime/scene/scene.h"

#include <gtest/gtest.h>

#include <array>

#include "runtime/core/error/error.h"
#include "runtime/scene/scene_description.h"

namespace
{
    using Incubator::Scene::EntityId;
    using Incubator::Scene::Scene;
    using Incubator::Scene::Transform;

    TEST(SceneEcsTest, MiddleRemovalAndSlotReusePreserveOrderHierarchyAndIdentity)
    {
        Scene scene;
        const auto a = scene.createEntity({}, Transform({1, 0, 0}), true, "A");
        const auto b = scene.createEntity();
        const auto c = scene.createEntity({}, Transform({0, 2, 0}), true, "C");
        const auto d = scene.createEntity({}, Transform({0, 0, 3}), false, "D");
        ASSERT_TRUE(scene.setParent(d, a));
        ASSERT_TRUE(scene.setParent(c, d));
        ASSERT_TRUE(scene.destroyEntity(b));
        const auto e = scene.createEntity({}, Transform{}, true, "E");
        EXPECT_NE(e, b);
        const std::array order{a, c, d, e};
        const auto check = [&] {
            ASSERT_EQ(scene.entityCount(), order.size());
            for (size_t i = 0; i < order.size(); ++i)
                EXPECT_EQ(scene.entityAt(i).id, order[i]);
            EXPECT_FALSE(scene.lookup(b));
            EXPECT_FALSE(scene.setVisible(b, false));
            EXPECT_TRUE(scene.lookup(e)->visible);
            EXPECT_FALSE(scene.lookup(d)->visible);
            EXPECT_EQ(scene.lookup(d)->name, "D");
            EXPECT_FALSE(scene.lookup(d)->model);
            EXPECT_TRUE(scene.lookup(d)->materialOverrides.empty());
            EXPECT_TRUE(scene.hasChildren(a));
            EXPECT_TRUE(scene.hasChildren(d));
            EXPECT_FALSE(scene.hasChildren({}));
            EXPECT_FALSE(scene.destroyEntity(d));
            EXPECT_FALSE(scene.setParent(a, c));
            EXPECT_EQ(scene.lookup(c)->parent, d);
            ASSERT_TRUE(scene.worldMatrix(c));
            EXPECT_EQ(glm::vec3((*scene.worldMatrix(c))[3]), glm::vec3(1, 2, 3));
            const auto file = Incubator::Scene::captureScene(scene, {0, 0, 0, 1});
            EXPECT_EQ(file.entities[1].parent, 2u);
            EXPECT_EQ(file.entities[2].parent, 0u);
        };
        check();
        const auto snapshot = scene.captureEntities();
        scene.clear();
        scene.restoreEntities(snapshot);
        check();
        EXPECT_GT(scene.createEntity().value(), e.value());
    }

    TEST(SceneEcsTest, RestoreRejectsForeignAndSubstitutedIdentitiesBeforeReplacingTheScene)
    {
        Scene source;
        Scene target;
        const auto foreign = source.createEntity();
        const auto local = target.createEntity();
        const auto incoming = source.captureEntities();
        EXPECT_THROW(target.restoreEntities(incoming), Incubator::Error::Exception);
        auto mixed = target.captureEntities();
        mixed.push_back(incoming.front());
        EXPECT_THROW(target.restoreEntities(mixed), Incubator::Error::Exception);
        mixed.pop_back();
        mixed.front().id = foreign;
        EXPECT_THROW(target.restoreEntities(mixed), Incubator::Error::Exception);
        ASSERT_EQ(target.entityCount(), 1u);
        EXPECT_EQ(target.entityAt(0).id, local);
        EXPECT_FALSE(target.lookup(foreign));
        source.clear();
        source.restoreEntities(incoming);
        EXPECT_TRUE(source.lookup(foreign));
    }

    TEST(SceneEcsTest, FailedRestorePreservesComponentsAndClearKeepsSceneSettings)
    {
        Scene scene;
        Scene other;
        const auto root = scene.createEntity();
        const auto external = other.createEntity();
        EXPECT_FALSE(scene.lookup(external));
        EXPECT_FALSE(other.destroyEntity(root));
        EXPECT_FALSE(scene.setParent(root, external));
        const auto child = scene.createEntity({}, Transform({2, 0, 0}), false, "Child");
        ASSERT_TRUE(scene.setParent(child, root));
        const auto copy = scene.duplicateEntity(child);
        ASSERT_TRUE(scene.lookup(copy));
        EXPECT_EQ(scene.lookup(copy)->parent, root);
        EXPECT_FALSE(scene.lookup(copy)->visible);
        ASSERT_TRUE(scene.setName(copy, "Copy"));
        auto invalid = scene.captureEntities();
        invalid[0].parent = copy;
        EXPECT_THROW(scene.restoreEntities(invalid), Incubator::Error::Exception);
        invalid[0].parent = {};
        invalid.back().materialOverrides.emplace_back();
        EXPECT_THROW(scene.restoreEntities(invalid), Incubator::Error::Exception);
        ASSERT_EQ(scene.entityCount(), 3u);
        EXPECT_EQ(scene.lookup(child)->name, "Child");
        EXPECT_EQ(scene.lookup(copy)->name, "Copy");
        EXPECT_FALSE(scene.lookup(root)->parent.valid());
        EXPECT_TRUE(scene.lookup(copy)->materialOverrides.empty());

        scene.setEnvironmentPath("sky.hdr");
        scene.setFxaaEnabled(true);
        scene.clear();
        EXPECT_EQ(scene.entityCount(), 0u);
        EXPECT_EQ(scene.environmentPath(), "sky.hdr");
        EXPECT_TRUE(scene.fxaaEnabled());
        EXPECT_GT(scene.createEntity().value(), copy.value());
        for (const EntityId id : {root, child, copy})
            EXPECT_FALSE(scene.lookup(id));
        EXPECT_TRUE(other.lookup(external));
    }

    TEST(SceneEcsTest, EmptyEntitySupportsRepeatedDetachAndHierarchyRoundTrip)
    {
        Scene scene;
        const auto parent = scene.createEntity({}, Transform({1, 2, 3}), true, "EmptyParent");
        const auto child = scene.createEntity({}, Transform({4, 5, 6}), true, "EmptyChild");
        ASSERT_TRUE(scene.setParent(child, parent));
        EXPECT_TRUE(scene.setModel(parent, {}));
        EXPECT_TRUE(scene.setModel(parent, {}));
        EXPECT_FALSE(scene.setModel({}, {}));
        EXPECT_FALSE(scene.clearMaterialOverride(parent, 0));
        EXPECT_FALSE(scene.clearMaterialOverrides(parent));
        EXPECT_FALSE(scene.setReloadedModel(parent, {}, {}));
        EXPECT_THROW(scene.setMaterialOverride(parent, {}), Incubator::Error::Exception);

        const auto parentCopy = scene.duplicateEntity(parent);
        ASSERT_TRUE(scene.lookup(parentCopy));
        EXPECT_EQ(scene.lookup(parentCopy)->name, "EmptyParent");
        EXPECT_FALSE(scene.lookup(parentCopy)->model);
        EXPECT_TRUE(scene.lookup(parentCopy)->materialOverrides.empty());
        ASSERT_TRUE(scene.setTransform(parent, Transform({10, 0, 0})));
        EXPECT_EQ(glm::vec3((*scene.worldMatrix(child))[3]), glm::vec3(14, 5, 6));

        const auto file = Incubator::Scene::captureScene(scene, {0, 0, 0, 1});
        ASSERT_EQ(file.entities.size(), 3u);
        EXPECT_FALSE(file.entities[0].model);
        EXPECT_EQ(file.entities[1].parent, 0u);
        const auto snapshot = scene.captureEntities();
        scene.clear();
        scene.restoreEntities(snapshot);
        ASSERT_EQ(scene.entityCount(), 3u);
        EXPECT_EQ(scene.entityAt(0).id, parent);
        EXPECT_EQ(scene.entityAt(1).id, child);
        EXPECT_EQ(scene.entityAt(2).id, parentCopy);
        EXPECT_EQ(scene.lookup(child)->parent, parent);
        EXPECT_FALSE(scene.lookup(parent)->model);
        EXPECT_TRUE(scene.lookup(parent)->materialOverrides.empty());
    }

    TEST(SceneEcsTest, LightComponentLifecycleCapacityAndRestoreValidation)
    {
        using Incubator::Render::LocalLightType;
        using Incubator::Render::MAX_LOCAL_LIGHTS;
        using Incubator::Scene::LightComponent;

        Scene scene;
        Scene other;
        const auto external = other.createEntity();
        const auto parent = scene.createEntity({}, Transform({1, 0, 0}), true, "Rig");
        const auto child = scene.createEntity({}, Transform({0, 2, 0}), false, "Spot");
        ASSERT_TRUE(scene.setParent(child, parent));

        EXPECT_EQ(scene.lightCount(), 0u);
        EXPECT_TRUE(scene.canAddLights(MAX_LOCAL_LIGHTS));
        EXPECT_FALSE(scene.canAddLights(MAX_LOCAL_LIGHTS + 1));
        EXPECT_FALSE(scene.setLight({}, LightComponent{}));
        EXPECT_FALSE(scene.setLight(external, LightComponent{}));
        EXPECT_FALSE(scene.removeLight({}));
        EXPECT_FALSE(scene.removeLight(child));

        // 点光源保留 castShadow 与锥角等参数；非法参数拒绝且不改变场景。
        LightComponent point;
        point.type = LocalLightType::Point;
        point.enabled = false;
        point.castShadow = true;
        point.innerConeAngle = 0.2f;
        point.outerConeAngle = 0.5f;
        EXPECT_TRUE(point.valid());
        LightComponent invalid = point;
        invalid.range = 0.0f;
        EXPECT_THROW(scene.setLight(child, invalid), Incubator::Error::Exception);
        invalid = point;
        invalid.innerConeAngle = 0.6f;
        EXPECT_THROW(scene.setLight(child, invalid), Incubator::Error::Exception);
        EXPECT_EQ(scene.lightCount(), 0u);

        // 禁用且隐藏的灯仍计入容量；复制保留父级且修改副本不污染原件。
        ASSERT_TRUE(scene.setLight(child, point));
        ASSERT_EQ(scene.lightCount(), 1u);
        const auto copy = scene.duplicateEntity(child);
        ASSERT_TRUE(scene.lookup(copy));
        EXPECT_EQ(scene.lookup(copy)->parent, parent);
        EXPECT_EQ(scene.lookup(copy)->light, point);
        EXPECT_EQ(scene.lightCount(), 2u);
        LightComponent modified = point;
        modified.intensity = 9.0f;
        modified.type = LocalLightType::Spot;
        ASSERT_TRUE(scene.setLight(copy, modified));
        EXPECT_EQ(scene.lookup(child)->light->intensity, point.intensity);
        EXPECT_EQ(scene.lookup(child)->light->type, LocalLightType::Point);
        EXPECT_TRUE(scene.lookup(child)->light->castShadow);

        // 填满 MAX_LOCAL_LIGHTS 后允许更新已有灯，但拒绝新增与复制。
        std::vector<EntityId> fillers;
        while (scene.lightCount() < MAX_LOCAL_LIGHTS)
        {
            const auto id = scene.createEntity();
            ASSERT_TRUE(scene.setLight(id, LightComponent{}));
            fillers.push_back(id);
        }
        const size_t fullCount = scene.entityCount();
        EXPECT_FALSE(scene.canAddLights(1));
        EXPECT_TRUE(scene.canAddLights(0));
        modified.intensity = 12.0f;
        EXPECT_TRUE(scene.setLight(copy, modified));
        EXPECT_EQ(scene.lookup(copy)->light->intensity, 12.0f);
        const auto spare = scene.createEntity();
        EXPECT_THROW(scene.setLight(spare, LightComponent{}), Incubator::Error::Exception);
        EXPECT_THROW(scene.duplicateEntity(copy), Incubator::Error::Exception);
        EXPECT_EQ(scene.entityCount(), fullCount + 1);
        EXPECT_FALSE(scene.lookup(spare)->light);

        // 恢复按目标快照总数校验，不叠加当前数量；超限或非法快照恢复失败且原场景不变。
        const auto fullSnapshot = scene.captureEntities();
        scene.restoreEntities(fullSnapshot);
        EXPECT_EQ(scene.lightCount(), MAX_LOCAL_LIGHTS);
        auto invalidSnapshot = fullSnapshot;
        invalidSnapshot.front().light = LightComponent{};
        EXPECT_THROW(scene.restoreEntities(invalidSnapshot), Incubator::Error::Exception);
        EXPECT_EQ(scene.lightCount(), MAX_LOCAL_LIGHTS);
        invalidSnapshot = fullSnapshot;
        invalidSnapshot.back().light = invalid;
        EXPECT_THROW(scene.restoreEntities(invalidSnapshot), Incubator::Error::Exception);
        EXPECT_EQ(scene.lookup(copy)->light->intensity, 12.0f);

        // 销毁带灯实体释放名额，槽位复用不继承旧灯。
        ASSERT_TRUE(scene.destroyEntity(fillers.front()));
        EXPECT_EQ(scene.lightCount(), MAX_LOCAL_LIGHTS - 1);
        EXPECT_TRUE(scene.canAddLights(1));
        const auto reused = scene.createEntity();
        EXPECT_FALSE(scene.lookup(reused)->light);
        ASSERT_TRUE(scene.setLight(reused, LightComponent{}));
        EXPECT_EQ(scene.lightCount(), MAX_LOCAL_LIGHTS);

        scene.clear();
        EXPECT_EQ(scene.lightCount(), 0u);
        EXPECT_TRUE(scene.canAddLights(MAX_LOCAL_LIGHTS));
    }
}  // namespace
