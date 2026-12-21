#include "runtime/model/model_preparation_fixture.h"

namespace
{
    using namespace Incubator;

    class SceneRegistryIntegrationTest : public Test::ModelPreparationTest
    {};

    TEST_F(SceneRegistryIntegrationTest, RestorePreservesDrawsPickingAndResourceOwnershipAfterSlotReuse)
    {
        auto native = window();
        {
            Render::Renderer renderer(*native, Render::RendererValidationMode::Required);
            shaders(renderer);
            auto model = Model::prepareModel(renderer, Incubator::Test::GLTF, {{}, {}, Render::ShadingMode::Pbr});
            ASSERT_FALSE(model->draws().empty());
            const auto count = model->draws().size();
            const auto& slot = model->materialSlots().at(model->drawMaterialSlots().at(0));
            Scene::MaterialOverride value;
            value.materialSlot = slot.sourceMaterialIndex;
            value.color = {0.25f, 0.5f, 0.75f};
            auto compiled = Model::prepareMaterialOverride(renderer, *model, value.materialSlot, value.color,
                                                           value.roughnessMode, value.roughness,
                                                           value.metallicMode, value.metallic);
            const std::weak_ptr modelRef = model;
            const std::weak_ptr overrideRef = compiled;
            Scene::Scene scene;
            const auto child = scene.createEntity(model, Scene::Transform({0, 1, 0}), true, "Twin");
            const auto removed = scene.createEntity();
            const auto parent = scene.createEntity({}, Scene::Transform({2, 0, 0}));
            ASSERT_TRUE(scene.setParent(child, parent));
            ASSERT_TRUE(scene.setMaterialOverride(child, value, std::move(compiled)));
            ASSERT_TRUE(scene.destroyEntity(removed));
            const auto copy = scene.duplicateEntity(child);
            ASSERT_TRUE(scene.clearMaterialOverrides(copy));
            const auto expected = *scene.worldMatrix(child) * model->draws().front().model;
            const auto originalColor = slot.sourceDesc.color;
            ASSERT_NE(originalColor, value.color);

            // 清空实时组件后，仅历史快照持有模型与已编译的材质覆盖。
            auto history = scene.captureEntities();
            model.reset();
            scene.clear();
            ASSERT_FALSE(modelRef.expired());
            ASSERT_FALSE(overrideRef.expired());
            scene.restoreEntities(history);
            history.clear();
            const auto next = scene.createEntity();
            EXPECT_GT(next.value(), copy.value());
            EXPECT_FALSE(scene.lookup(removed));
            const auto file = Scene::captureScene(scene, {0, 0, 0, 1});
            ASSERT_EQ(file.entities.size(), 4u);
            EXPECT_EQ(file.entities[0].parent, 1u);
            EXPECT_EQ(file.entities[2].parent, 1u);
            EXPECT_EQ(file.entities[0].name, file.entities[2].name);
            EXPECT_EQ(file.entities[0].materialOverrides.size(), 1u);
            EXPECT_TRUE(file.entities[2].materialOverrides.empty());
            EXPECT_EQ(scene.lookup(child)->model, scene.lookup(copy)->model);

            const glm::vec3 point(expected * glm::vec4(-0.6f, 0.1f, 0, 1));
            const glm::vec3 depth(0, 0, 2);
            const auto hit = scene.pick(Math::LineSegment{point + depth, point - depth});
            ASSERT_TRUE(hit);
            EXPECT_EQ(hit->id, child);
            Render::ShadowSettings shadows;
            shadows.enabled = true;
            const auto frame = Scene::extractSceneFrame(scene, {320, 240}, false, shadows, false, child);
            ASSERT_TRUE(frame);
            ASSERT_EQ(frame->draws.size(), 2 * count);
            ASSERT_EQ(frame->shadowDraws.size(), 2 * count);
            ASSERT_EQ(frame->outlineDraws.size(), count);
            for (const auto* draw : {&frame->draws.front(), &frame->shadowDraws.front(), &frame->outlineDraws.front()})
            {
                EXPECT_EQ(draw->model, expected);
                EXPECT_EQ(Render::Detail::RendererReviewAccess::materialDescription(draw->material).color, value.color);
            }
            EXPECT_EQ(Render::Detail::RendererReviewAccess::materialDescription(frame->draws[count].material).color,
                      originalColor);
            ASSERT_TRUE(scene.destroyEntity(child));
            EXPECT_TRUE(overrideRef.expired());
            EXPECT_FALSE(modelRef.expired());
            scene.clear();
            EXPECT_TRUE(modelRef.expired());
        }
        cleanValidation();
    }
}  // namespace
