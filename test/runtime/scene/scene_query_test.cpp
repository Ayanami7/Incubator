#include "runtime/scene/scene.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <type_traits>

namespace
{
    using Incubator::Scene::EntityId;
    using Incubator::Scene::EntityMaterialOverride;
    using Incubator::Scene::EntityView;
    using Incubator::Scene::Scene;
    using Incubator::Scene::Transform;

    static_assert(std::is_same_v<decltype(&Scene::entityCount), size_t (Scene::*)() const>);
    static_assert(std::is_same_v<decltype(&Scene::entityAt), EntityView (Scene::*)(size_t) const>);
    static_assert(std::is_same_v<decltype(&Scene::lookup), std::optional<EntityView> (Scene::*)(EntityId) const>);
    static_assert(std::is_same_v<decltype(EntityView::id), EntityId>);
    static_assert(std::is_same_v<decltype(EntityView::parent), EntityId>);
    static_assert(std::is_same_v<decltype(EntityView::visible), bool>);
    static_assert(std::is_same_v<decltype(EntityView::transform), const Transform&>);
    static_assert(std::is_same_v<decltype(EntityView::name), const std::string&>);
    static_assert(std::is_same_v<decltype(EntityView::model), std::shared_ptr<const Incubator::Model::PreparedModel>>);
    static_assert(std::is_same_v<decltype(EntityView::materialOverrides), std::span<const EntityMaterialOverride>>);
    static_assert(std::is_same_v<decltype(EntityView::light), std::optional<Incubator::Scene::LightComponent>>);

    TEST(SceneQueryTest, DistinguishesMissingEntityFromEntityWithoutModel)
    {
        Scene scene;
        Scene other;
        EXPECT_EQ(scene.entityCount(), 0u);
        EXPECT_THROW(scene.entityAt(0), std::out_of_range);
        const auto id = scene.createEntity();
        EXPECT_FALSE(scene.lookup({}));
        EXPECT_FALSE(scene.lookup(other.createEntity()));
        const auto view = scene.lookup(id);
        ASSERT_TRUE(view);
        EXPECT_EQ(view->id, id);
        EXPECT_FALSE(view->model);
        EXPECT_THROW(scene.entityAt(scene.entityCount()), std::out_of_range);
    }

    void checkQueries(const Scene& scene)
    {
        const auto snapshot = scene.captureEntities();
        ASSERT_EQ(scene.entityCount(), snapshot.size());
        for (size_t i = 0; i < scene.entityCount(); ++i)
        {
            const auto& expected = snapshot[i];
            const auto found = scene.lookup(expected.id);
            ASSERT_TRUE(found);
            const auto indexed = scene.entityAt(i);
            EXPECT_EQ(&indexed.transform, &found->transform);
            EXPECT_EQ(indexed.model, found->model);
            EXPECT_EQ(&indexed.name, &found->name);
            for (const auto& view : {indexed, *found})
            {
                EXPECT_EQ(view.id, expected.id);
                EXPECT_EQ(view.parent, expected.parent);
                EXPECT_EQ(view.visible, expected.visible);
                EXPECT_EQ(view.transform.matrix(), expected.transform.matrix());
                EXPECT_EQ(view.model, expected.model);
                EXPECT_EQ(view.name, expected.name);
                EXPECT_EQ(view.materialOverrides.size(), expected.materialOverrides.size());
            }
        }
    }

    TEST(SceneQueryTest, PreservesOrderAndRefreshesBorrowedFieldsAfterEditsAndRestore)
    {
        Scene scene;
        const auto child = scene.createEntity({}, Transform{}, false, "同名");
        const auto middle = scene.createEntity();
        const auto parent = scene.createEntity({}, Transform{}, true, "同名");
        ASSERT_TRUE(scene.setParent(child, parent));
        checkQueries(scene);
        const auto snapshot = scene.captureEntities();

        ASSERT_TRUE(scene.destroyEntity(middle));
        ASSERT_TRUE(scene.setName(child, "新名称"));
        ASSERT_TRUE(scene.setVisible(child, true));
        EXPECT_FALSE(scene.lookup(middle));
        ASSERT_EQ(scene.entityCount(), 2u);
        EXPECT_EQ(scene.entityAt(0).id, child);
        EXPECT_EQ(scene.entityAt(1).id, parent);
        EXPECT_EQ(scene.entityAt(0).name, "新名称");
        EXPECT_TRUE(scene.entityAt(0).visible);
        checkQueries(scene);

        scene.restoreEntities(snapshot);
        ASSERT_EQ(scene.entityCount(), 3u);
        EXPECT_EQ(scene.entityAt(1).id, middle);
        EXPECT_EQ(scene.entityAt(0).parent, parent);
        EXPECT_EQ(scene.entityAt(0).name, "同名");
        EXPECT_FALSE(scene.entityAt(0).visible);
        checkQueries(scene);
    }
}  // namespace
