#include "runtime/game/game_session.h"
#include "runtime/model/model_preparation_fixture.h"

namespace
{
    using namespace Incubator;

    class ScenePlayCloneGpuTest : public Test::ModelPreparationTest
    {};

    TEST_F(ScenePlayCloneGpuTest, SharesPreparedResourcesAndKeepsOverridesIndependent)
    {
        auto native = window();
        {
            Render::Renderer renderer(*native, Render::RendererValidationMode::Required);
            shaders(renderer);
            auto model = Model::prepareModel(renderer, Incubator::Test::GLTF, {{}, {}, Render::ShadingMode::Pbr});
            ASSERT_FALSE(model->draws().empty());
            Scene::MaterialOverride value;
            value.materialSlot = model->materialSlots().at(model->drawMaterialSlots().at(0)).sourceMaterialIndex;
            value.color = {0.25f, 0.5f, 0.75f};
            auto compiled = Model::prepareMaterialOverride(renderer, *model, value.materialSlot, value.color,
                                                           value.roughnessMode, value.roughness,
                                                           value.metallicMode, value.metallic);
            const std::weak_ptr modelRef = model;
            const std::weak_ptr materialRef = compiled;
            Scene::Scene source;
            source.setCamera(Scene::Camera({0, 0, 3}));
            const auto lamp = source.createEntity(std::move(model));
            ASSERT_TRUE(source.setLight(lamp, Scene::LightComponent{}));
            ASSERT_TRUE(source.setCameraComponent(lamp, {{}, true}));
            ASSERT_TRUE(source.setMaterialOverride(lamp, value, std::move(compiled)));

            {
                Game::GameSession game(source, {0, 0, 0, 1});
                ASSERT_TRUE(game.scene().clearMaterialOverrides(game.scene().entityAt(0).id));
                EXPECT_TRUE(game.scene().entityAt(0).materialOverrides.empty());
            }
            ASSERT_EQ(source.entityAt(0).materialOverrides.size(), 1u);
            EXPECT_EQ(source.entityAt(0).materialOverrides.front().value, value);
            EXPECT_EQ(source.entityAt(0).materialOverrides.front().compiled, materialRef.lock());

            const auto saved = Scene::decodeScene(Scene::encodeScene(Scene::captureScene(source, {0, 0, 0, 1})));
            ASSERT_EQ(saved.entities.size(), 1u);
            EXPECT_TRUE(saved.entities.front().model);
            EXPECT_EQ(saved.entities.front().light, source.lookup(lamp)->light);
            EXPECT_EQ(saved.entities.front().camera, source.lookup(lamp)->camera);
            ASSERT_EQ(saved.entities.front().materialOverrides.size(), 1u);
            EXPECT_EQ(saved.entities.front().materialOverrides.front(), value);

            auto copy = source.cloneForPlay();
            const auto copyLamp = copy->entityAt(0).id;
            {
                const auto entity = copy->lookup(copyLamp);
                ASSERT_TRUE(entity);
                EXPECT_EQ(entity->model, modelRef.lock());
                EXPECT_EQ(entity->light, source.lookup(lamp)->light);
                EXPECT_EQ(entity->camera, source.lookup(lamp)->camera);
                ASSERT_TRUE(copy->primaryCamera());
                EXPECT_EQ(copy->primaryCamera()->position(), glm::vec3(0));
                EXPECT_EQ(copy->camera().position(), glm::vec3(0, 0, 3));
                ASSERT_EQ(entity->materialOverrides.size(), 1u);
                EXPECT_EQ(entity->materialOverrides.front().compiled, materialRef.lock());
                EXPECT_EQ(entity->materialOverrides.front().value, value);
                EXPECT_NE(entity->materialOverrides.data(), source.lookup(lamp)->materialOverrides.data());
            }

            const auto drawScene = [&](const Scene::Scene& scene) {
                native->pollEvents();
                const auto extent = renderer.beginUiFrame();
                ASSERT_TRUE(extent);
                renderer.imgui().endFrame();
                const auto frame = Scene::extractSceneFrame(scene, *extent, false);
                ASSERT_TRUE(frame);
                ASSERT_FALSE(frame->draws.empty());
                const auto& material = frame->draws.front().material;
                EXPECT_EQ(Render::Detail::RendererReviewAccess::materialDescription(material).color, value.color);
                renderer.drawFrame(frame->input(), {0, 0, 0, 1});
            };
            drawScene(*copy);
            ASSERT_TRUE(copy->setModel(copyLamp, {}));
            EXPECT_TRUE(copy->lookup(copyLamp)->materialOverrides.empty());
            EXPECT_TRUE(copy->lookup(copyLamp)->light);
            EXPECT_TRUE(copy->primaryCamera());
            ASSERT_TRUE(copy->destroyEntity(copyLamp));
            copy.reset();

            ASSERT_FALSE(modelRef.expired());
            ASSERT_FALSE(materialRef.expired());
            drawScene(source);
            auto second = source.cloneForPlay();
            source.clear();
            drawScene(*second);
            second.reset();
            EXPECT_TRUE(modelRef.expired());
            EXPECT_TRUE(materialRef.expired());
        }
        cleanValidation();
    }
}  // namespace
