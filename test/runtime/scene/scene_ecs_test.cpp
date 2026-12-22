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
}  // namespace
