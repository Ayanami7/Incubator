#include "runtime/scene/scene.h"

#include <gtest/gtest.h>

#include "runtime/core/error/error.h"

namespace
{
    using namespace Incubator;

    TEST(ScenePlayCloneTest, EmptySceneRetainsIndependentSettings)
    {
        Scene::Scene source;
        const auto rotation = glm::angleAxis(0.7f, glm::vec3(0, 1, 0));
        source.setCamera(Scene::Camera({1, 2, 3}, rotation, {1.2f, 0.3f, 80.0f}));
        source.setLighting({{1, -2, 0}, {0.1f, 0.2f, 0.3f}, 2.0f, 0.25f});
        auto display = source.display();
        display.exposureEv = 2.0f;
        source.setDisplay(display);
        auto shadows = source.shadows();
        shadows.resolution = 2048;
        source.setShadows(shadows);
        source.setIblEnabled(true);
        source.setFxaaEnabled(true);
        source.setEnvironmentPath("sky/studio.hdr");

        const auto [copy, target] = source.cloneForPlay();
        ASSERT_TRUE(copy);
        EXPECT_FALSE(target.valid());
        EXPECT_EQ(copy->entityCount(), 0u);
        EXPECT_NE(copy->snapshotOwner(), source.snapshotOwner());
        EXPECT_EQ(copy->camera().position(), source.camera().position());
        EXPECT_EQ(copy->camera().rotation(), source.camera().rotation());
        EXPECT_EQ(copy->camera().perspective().verticalFov, 1.2f);
        EXPECT_EQ(copy->camera().perspective().nearPlane, 0.3f);
        EXPECT_EQ(copy->camera().perspective().farPlane, 80.0f);
        EXPECT_EQ(copy->lighting(), source.lighting());
        EXPECT_EQ(copy->display(), display);
        EXPECT_EQ(copy->shadows(), shadows);
        EXPECT_TRUE(copy->iblEnabled());
        EXPECT_TRUE(copy->fxaaEnabled());
        EXPECT_EQ(copy->environmentPath(), source.environmentPath());

        source.setEnvironmentPath("");
        copy->setCamera(Scene::Camera{});
        EXPECT_EQ(copy->environmentPath(), "sky/studio.hdr");
        EXPECT_EQ(source.camera().position(), glm::vec3(1, 2, 3));
    }

    TEST(ScenePlayCloneTest, RemapsUnorderedHierarchyAndKeepsHistoryLocal)
    {
        Scene::Scene source;
        const auto child = source.createEntity({}, Scene::Transform({0, 2, 1}), false, "Twin");
        const auto removed = source.createEntity();
        const auto parent = source.createEntity({}, Scene::Transform({1, 0, 0}), true, "Twin");
        const auto root = source.createEntity({}, Scene::Transform({2, 3, 4}, glm::angleAxis(0.4f, glm::vec3(0, 1, 0)),
                                                                   {-1, 2, 3}));
        ASSERT_TRUE(source.setParent(child, parent));
        ASSERT_TRUE(source.setParent(parent, root));
        ASSERT_TRUE(source.destroyEntity(removed));
        Scene::LightComponent spot;
        spot.type = Render::LocalLightType::Spot;
        ASSERT_TRUE(source.setLight(child, spot));

        auto [copy, target] = source.cloneForPlay(child);
        ASSERT_EQ(copy->entityCount(), 3u);
        EXPECT_EQ(target, copy->entityAt(0).id);
        EXPECT_EQ(copy->entityAt(0).parent, copy->entityAt(1).id);
        EXPECT_EQ(copy->entityAt(1).parent, copy->entityAt(2).id);
        EXPECT_FALSE(copy->entityAt(2).parent.valid());
        for (size_t i = 0; i < source.entityCount(); ++i)
        {
            const auto src = source.entityAt(i);
            const auto dst = copy->entityAt(i);
            EXPECT_FALSE(source.lookup(dst.id));
            EXPECT_FALSE(copy->lookup(src.id));
            EXPECT_EQ(dst.name, src.name);
            EXPECT_EQ(dst.visible, src.visible);
            EXPECT_EQ(dst.light, src.light);
            EXPECT_EQ(dst.transform.matrix(), src.transform.matrix());
            EXPECT_EQ(copy->worldMatrix(dst), source.worldMatrix(src));
            EXPECT_EQ(copy->worldRotation(dst), source.worldRotation(src));
        }

        const auto history = source.captureEntities();
        const auto runtimeHistory = copy->captureEntities();
        EXPECT_THROW(copy->restoreEntities(history), Error::Exception);
        EXPECT_THROW(source.restoreEntities(runtimeHistory), Error::Exception);
        ASSERT_TRUE(copy->removeLight(target));
        ASSERT_TRUE(copy->setName(target, "Runtime"));
        ASSERT_TRUE(source.setTransform(root, Scene::Transform{}));
        EXPECT_NE(copy->worldMatrix(target), source.worldMatrix(child));
        EXPECT_EQ(source.lookup(child)->light, spot);
        EXPECT_EQ(source.lookup(child)->name, "Twin");
        ASSERT_TRUE(source.destroyEntity(child));
        EXPECT_TRUE(copy->lookup(target));
        ASSERT_TRUE(copy->destroyEntity(target));
        EXPECT_EQ(source.entityCount(), 2u);
        source.restoreEntities(history);
        EXPECT_EQ(source.lookup(child)->parent, parent);
    }

    TEST(ScenePlayCloneTest, RejectsMissingTargetWithoutChangingSource)
    {
        Scene::Scene source;
        const auto stale = source.createEntity();
        ASSERT_TRUE(source.destroyEntity(stale));
        const auto live = source.createEntity();
        Scene::Scene other;
        EXPECT_THROW(source.cloneForPlay(stale), Error::Exception);
        EXPECT_THROW(source.cloneForPlay(other.createEntity()), Error::Exception);
        EXPECT_THROW(source.cloneForPlay(Scene::EntityId{}), Error::Exception);
        ASSERT_EQ(source.entityCount(), 1u);
        EXPECT_EQ(source.entityAt(0).id, live);
        const auto next = source.cloneForPlay(live);
        EXPECT_EQ(next.target, next.scene->entityAt(0).id);
    }
}  // namespace
