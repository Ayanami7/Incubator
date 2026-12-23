#include "runtime/model/model_preparation_fixture.h"

namespace
{
    using namespace Incubator;

    class SceneRegistryIntegrationTest : public Test::ModelPreparationTest
    {};

    TEST_F(SceneRegistryIntegrationTest, EmptyCascadeRangeKeepsOnlySpotShadowCasters)
    {
        auto native = window();
        {
            Render::Renderer renderer(*native, Render::RendererValidationMode::Required);
            shaders(renderer);
            auto model = Model::prepareModel(renderer, Incubator::Test::GLTF, {{}, {}, Render::ShadingMode::Pbr});
            ASSERT_FALSE(model->draws().empty());
            Scene::Scene scene;
            scene.createEntity(model);
            scene.setCamera(Scene::Camera({0, 0, 0}, {1, 0, 0, 0}, {0.8f, 12.0f, 100.0f}));
            Render::ShadowSettings settings;
            settings.enabled = true;
            settings.cascadeCount = 3;
            settings.maxDistance = 12.0f;
            auto frame = Scene::extractSceneFrame(scene, {320, 240}, true, settings);
            ASSERT_TRUE(frame);
            EXPECT_FALSE(frame->shadow);
            EXPECT_TRUE(frame->shadowDraws.empty());

            Scene::LightComponent spot;
            spot.type = Render::LocalLightType::Spot;
            spot.castShadow = true;
            ASSERT_TRUE(scene.setLight(scene.createEntity(), spot));
            frame = Scene::extractSceneFrame(scene, {320, 240}, true, settings);
            ASSERT_TRUE(frame);
            EXPECT_FALSE(frame->shadow);
            EXPECT_TRUE(Render::hasActiveSpotShadow(frame->lighting));
            EXPECT_EQ(frame->shadowDraws.size(), model->draws().size());
        }
        cleanValidation();
    }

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

    TEST_F(SceneRegistryIntegrationTest, OptionalModelLifecyclePreservesIdentityOverridesAndPeers)
    {
        auto native = window();
        {
            Render::Renderer renderer(*native, Render::RendererValidationMode::Required);
            shaders(renderer);
            auto model = Model::prepareModel(renderer, Incubator::Test::GLTF, {{}, {}, Render::ShadingMode::Pbr});
            auto alternate = Model::prepareModel(renderer, Incubator::Test::GLTF, {{}, {}, Render::ShadingMode::Pbr});
            ASSERT_FALSE(model->draws().empty());
            const auto drawCount = model->draws().size();
            const auto& slot = model->materialSlots().at(model->drawMaterialSlots().at(0));
            Scene::MaterialOverride overrideValue;
            overrideValue.materialSlot = slot.sourceMaterialIndex;
            overrideValue.color = {0.2f, 0.6f, 0.4f};
            auto compiled = Model::prepareMaterialOverride(
                renderer, *model, overrideValue.materialSlot, overrideValue.color, overrideValue.roughnessMode,
                overrideValue.roughness, overrideValue.metallicMode, overrideValue.metallic);
            auto peerCompiled = Model::prepareMaterialOverride(
                renderer, *model, overrideValue.materialSlot, {0.8f, 0.3f, 0.2f}, overrideValue.roughnessMode,
                overrideValue.roughness, overrideValue.metallicMode, overrideValue.metallic);

            Scene::Scene scene;
            const auto parent = scene.createEntity({}, Scene::Transform({2, 0, 0}), true, "Parent");
            const auto target = scene.createEntity({}, Scene::Transform({0, 1, 0}), true, "Target");
            const auto peer = scene.createEntity(model, Scene::Transform({10, 0, 0}), true, "Peer");
            ASSERT_TRUE(scene.setParent(target, parent));
            ASSERT_TRUE(scene.setMaterialOverride(peer, {overrideValue.materialSlot, {0.8f, 0.3f, 0.2f}},
                                                  peerCompiled));

            const auto checkMetadata = [&] {
                ASSERT_EQ(scene.entityCount(), 3u);
                EXPECT_EQ(scene.entityAt(0).id, parent);
                EXPECT_EQ(scene.entityAt(1).id, target);
                EXPECT_EQ(scene.entityAt(2).id, peer);
                EXPECT_EQ(scene.lookup(target)->parent, parent);
            };
            checkMetadata();

            // 空对象未挂模型时不能覆盖材质或走热重载，但可重复卸下。
            EXPECT_THROW(scene.setMaterialOverride(target, overrideValue, compiled), Error::Exception);
            EXPECT_FALSE(scene.setReloadedModel(target, model, {}));
            EXPECT_TRUE(scene.setModel(target, {}));

            // 添加模型 -> 覆盖材质。
            ASSERT_TRUE(scene.setModel(target, model));
            ASSERT_TRUE(scene.setMaterialOverride(target, overrideValue, compiled));
            checkMetadata();
            ASSERT_EQ(scene.lookup(target)->materialOverrides.size(), 1u);
            const auto targetWorld = *scene.worldMatrix(target) * model->draws().front().model;
            const glm::vec3 pickPoint(targetWorld * glm::vec4(-0.6f, 0.1f, 0, 1));
            const glm::vec3 pickDepth(0, 0, 2);
            const auto hitWithModel = scene.pick(Math::LineSegment{pickPoint + pickDepth, pickPoint - pickDepth});
            ASSERT_TRUE(hitWithModel);
            EXPECT_EQ(hitWithModel->id, target);

            Render::ShadowSettings shadows;
            shadows.enabled = true;
            auto frame = Scene::extractSceneFrame(scene, {320, 240}, false, shadows, false, target);
            ASSERT_TRUE(frame);
            EXPECT_EQ(frame->draws.size(), 2 * drawCount);
            EXPECT_EQ(frame->shadowDraws.size(), 2 * drawCount);
            EXPECT_EQ(frame->outlineDraws.size(), drawCount);

            // 替换为其他模型时清理旧覆盖，再卸下模型后不再参与绘制、拾取和材质编辑。
            ASSERT_TRUE(scene.setModel(target, alternate));
            checkMetadata();
            EXPECT_EQ(scene.lookup(target)->model, alternate);
            EXPECT_TRUE(scene.lookup(target)->materialOverrides.empty());
            ASSERT_TRUE(scene.setModel(target, {}));
            ASSERT_TRUE(scene.setModel(target, {}));
            checkMetadata();
            EXPECT_FALSE(scene.lookup(target)->model);
            EXPECT_TRUE(scene.lookup(target)->materialOverrides.empty());
            EXPECT_THROW(scene.setMaterialOverride(target, overrideValue, compiled), Error::Exception);
            EXPECT_FALSE(scene.clearMaterialOverride(target, overrideValue.materialSlot));
            EXPECT_FALSE(scene.clearMaterialOverrides(target));
            EXPECT_FALSE(scene.pick(Math::LineSegment{pickPoint + pickDepth, pickPoint - pickDepth}));
            frame = Scene::extractSceneFrame(scene, {320, 240}, false, shadows, false, target);
            ASSERT_TRUE(frame);
            EXPECT_EQ(frame->draws.size(), drawCount);
            EXPECT_EQ(frame->shadowDraws.size(), drawCount);
            EXPECT_TRUE(frame->outlineDraws.empty());

            // 同模型 peer 不受影响，热重载仍可正常更新 peer。
            ASSERT_EQ(scene.lookup(peer)->model, model);
            ASSERT_EQ(scene.lookup(peer)->materialOverrides.size(), 1u);
            ASSERT_TRUE(scene.setReloadedModel(peer, alternate, {}));
            EXPECT_EQ(scene.lookup(peer)->model, alternate);
            EXPECT_TRUE(scene.lookup(peer)->materialOverrides.empty());

            // 重新添加模型时旧覆盖不会复活，历史恢复仍保持空/有模型组合。
            const auto withoutTargetModel = scene.captureEntities();
            ASSERT_TRUE(scene.setModel(target, model));
            checkMetadata();
            EXPECT_EQ(scene.lookup(target)->model, model);
            EXPECT_TRUE(scene.lookup(target)->materialOverrides.empty());
            scene.restoreEntities(withoutTargetModel);
            checkMetadata();
            EXPECT_FALSE(scene.lookup(target)->model);
            EXPECT_EQ(scene.lookup(peer)->model, alternate);
        }
        cleanValidation();
    }

    TEST_F(SceneRegistryIntegrationTest, FourComponentCombinationsRoundTripIndependently)
    {
        auto native = window();
        {
            Render::Renderer renderer(*native, Render::RendererValidationMode::Required);
            shaders(renderer);
            auto model = Model::prepareModel(renderer, Incubator::Test::GLTF, {{}, {}, Render::ShadingMode::Pbr});
            Scene::Scene scene;
            Scene::LightComponent spot;
            spot.type = Render::LocalLightType::Spot;
            spot.color = {1.0f, 0.8f, 0.6f};
            spot.intensity = 7.5f;
            spot.castShadow = true;

            const auto empty = scene.createEntity({}, Scene::Transform({0, 0, 0}), true, "Empty");
            const auto modelOnly = scene.createEntity(model, Scene::Transform({1, 0, 0}), true, "ModelOnly");
            const auto lightOnly = scene.createEntity({}, Scene::Transform({2, 0, 0}), true, "LightOnly");
            const auto combined = scene.createEntity(model, Scene::Transform({3, 0, 0}), true, "Combined");
            ASSERT_TRUE(scene.setLight(lightOnly, spot));
            ASSERT_TRUE(scene.setLight(combined, spot));
            ASSERT_EQ(scene.lightCount(), 2u);

            const auto copyCombined = scene.duplicateEntity(combined);
            ASSERT_TRUE(scene.lookup(copyCombined));
            EXPECT_EQ(scene.lookup(copyCombined)->model, model);
            EXPECT_EQ(scene.lookup(copyCombined)->light, spot);
            EXPECT_EQ(scene.lightCount(), 3u);

            // 移除其中一种组件不改变另一种。
            ASSERT_TRUE(scene.setModel(copyCombined, {}));
            EXPECT_FALSE(scene.lookup(copyCombined)->model);
            EXPECT_EQ(scene.lookup(copyCombined)->light, spot);
            ASSERT_TRUE(scene.removeLight(combined));
            EXPECT_EQ(scene.lookup(combined)->model, model);
            EXPECT_FALSE(scene.lookup(combined)->light);
            EXPECT_EQ(scene.lightCount(), 2u);

            const auto snapshot = scene.captureEntities();
            scene.clear();
            scene.restoreEntities(snapshot);
            EXPECT_FALSE(scene.lookup(empty)->model);
            EXPECT_FALSE(scene.lookup(empty)->light);
            EXPECT_EQ(scene.lookup(modelOnly)->model, model);
            EXPECT_FALSE(scene.lookup(modelOnly)->light);
            EXPECT_FALSE(scene.lookup(lightOnly)->model);
            EXPECT_EQ(scene.lookup(lightOnly)->light, spot);
            EXPECT_EQ(scene.lookup(combined)->model, model);
            EXPECT_FALSE(scene.lookup(combined)->light);
            EXPECT_FALSE(scene.lookup(copyCombined)->model);
            EXPECT_EQ(scene.lookup(copyCombined)->light, spot);
            EXPECT_EQ(scene.lightCount(), 2u);
        }
        cleanValidation();
    }
}  // namespace
