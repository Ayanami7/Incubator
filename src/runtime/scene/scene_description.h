#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "runtime/model/model_reference.h"
#include "runtime/render/display.h"
#include "runtime/render/lighting.h"
#include "runtime/render/shadow.h"
#include "runtime/scene/camera.h"
#include "runtime/scene/entity.h"
#include "runtime/scene/scene.h"
#include "runtime/scene/transform.h"

namespace Incubator::Scene
{
    class Scene;

    /// @brief 可独立保存的实体内容，不含场景身份或 GPU 引用。
    struct EntityDescription
    {
        std::optional<Model::ModelReference> model;
        Transform transform;
        bool visible = true;
        std::string name;
        std::optional<size_t> parent;
        std::vector<MaterialOverride> materialOverrides;
        std::optional<LightComponent> light;
        std::optional<CameraComponent> camera;
        std::optional<ScriptComponent> script;
    };

    /// @brief 描述实体层级校验失败时的定位与原因。
    struct HierarchyValidationError
    {
        size_t entityIndex = 0;
        std::string reason;
    };

    /// @brief 校验描述列表中的父级索引范围、自指与循环，返回首个非法实体的索引与原因。
    std::optional<HierarchyValidationError> findInvalidParentHierarchy(std::span<const EntityDescription> entities);

    /// @brief 独立持有的场景内容及消费者背景设置。
    struct SceneDescription
    {
        std::vector<EntityDescription> entities;
        Camera camera;
        Render::Lighting lighting;
        Render::DisplaySettings display;
        Render::ShadowSettings shadows = defaultSceneShadows();
        bool iblEnabled = false;
        bool fxaaEnabled = false;
        std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
        std::string environmentPath;

        /// @brief 校验场景设置、层级、组件和材质覆盖，主相机最多一台。
        bool valid() const noexcept;
    };

    /// @brief 按创建顺序捕获场景中的所有实体和环境值。
    /// @param scene 待捕获的逻辑场景。
    /// @param clearColor 消费者的 sRGB 背景及线性 alpha，分量均位于 [0, 1]。
    /// @return 独立持有的内容快照，不持有模型或 GPU 资源。
    /// @throws Error::Exception 背景值无效时抛出 CONFIG。
    SceneDescription captureScene(const Scene& scene, std::array<float, 4> clearColor);
}  // namespace Incubator::Scene
