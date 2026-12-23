#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "runtime/core/utils/utf8.h"
#include "runtime/render/lighting.h"
#include "runtime/render/material.h"
#include "runtime/scene/camera.h"
#include "runtime/scene/transform.h"

namespace Incubator::Model
{
    class PreparedModel;
    struct PreparedMaterialOverride;
}

namespace Incubator::Scene
{
    /// @brief 实体对源模型指定材质槽的显式 PBR 参数覆盖值（纯数据，不含 GPU 引用）。
    struct MaterialOverride
    {
        uint32_t materialSlot = 0;
        std::array<float, 3> color{1.0f, 1.0f, 1.0f};
        Render::MaterialParameterMode roughnessMode = Render::MaterialParameterMode::TextureFactor;
        float roughness = 1.0f;
        Render::MaterialParameterMode metallicMode = Render::MaterialParameterMode::TextureFactor;
        float metallic = 0.0f;
        std::optional<bool> doubleSided;  ///< 可选的双面渲染覆盖；为空时保留源材质设置。

        bool operator==(const MaterialOverride&) const = default;

        bool valid() const noexcept
        {
            for (const float c : color)
                if (!std::isfinite(c) || c < 0.0f || c > 1.0f)
                    return false;
            if ((roughnessMode != Render::MaterialParameterMode::TextureFactor &&
                 roughnessMode != Render::MaterialParameterMode::FixedValue) ||
                (metallicMode != Render::MaterialParameterMode::TextureFactor &&
                 metallicMode != Render::MaterialParameterMode::FixedValue))
                return false;
            return std::isfinite(roughness) && roughness >= 0.0f && roughness <= 1.0f && std::isfinite(metallic) &&
                   metallic >= 0.0f && metallic <= 1.0f;
        }
    };

    /// @brief 实体持有的材质槽覆盖条目，同时关联可按需替换的不可变 GPU 覆盖材质引用。
    struct EntityMaterialOverride
    {
        MaterialOverride value;
        std::shared_ptr<const Model::PreparedMaterialOverride> compiled;
    };
    /// @brief 检查实体名称是否为不含 NUL 的 UTF-8；空名称合法。
    inline bool validEntityName(std::string_view name)
    {
        return name.find('\0') == std::string_view::npos && Utils::Utf8::isValid(name);
    }
    class Scene;

    /// @brief 进程内的逻辑实体标识，与资源及 GPU/模型索引无关。
    /// @note 非零表示标识已发放；只有所属 Scene 能判断实体是否仍然有效。
    class EntityId
    {
    public:
        EntityId() = default;

        bool valid() const noexcept
        {
            return value_ != 0;
        }

        uint64_t value() const noexcept
        {
            return value_;
        }

        bool operator==(const EntityId&) const = default;

    private:
        friend class Scene;
        explicit EntityId(uint64_t value) : value_(value) {}
        uint64_t value_ = 0;
    };

    /// @brief 挂载在实体上的局部光源组件；位置与朝向由实体层级 Transform 提供。
    struct LightComponent
    {
        Render::LocalLightType type = Render::LocalLightType::Point;
        bool enabled = true;
        glm::vec3 color{1.0f, 1.0f, 1.0f};  ///< 有限的线性 RGB，各分量位于 [0, 1]。
        float intensity = 5.0f;             ///< 有限非负辐射强度。
        float range = 10.0f;                ///< 有限正衰减半径（> 0）。
        float innerConeAngle = 0.35f;       ///< 聚光灯内半角（弧度），位于 [0, outerConeAngle]。
        float outerConeAngle = 0.6f;        ///< 聚光灯外半角（弧度），位于 [innerConeAngle, pi/2)。
        bool castShadow = false;            ///< 聚光灯是否投射阴影，点光源保留此值但投影时忽略。

        /// @brief 检查光源类型、颜色、强度、范围与锥角是否满足渲染输入约定。
        bool valid() const noexcept
        {
            const Render::LocalLight probe{
                .type = type,
                .enabled = enabled,
                .color = color,
                .intensity = intensity,
                .range = range,
                .innerConeAngle = innerConeAngle,
                .outerConeAngle = outerConeAngle,
                .castShadow = castShadow,
            };
            return probe.valid();
        }

        bool operator==(const LightComponent&) const = default;
    };

    /// @brief 挂载在实体上的 Lua 脚本组件，仅保存规范化后的项目资产根相对路径。
    struct ScriptComponent
    {
        std::string path;

        bool operator==(const ScriptComponent&) const = default;
    };

    /// @brief 实体的只读视图，按值保存身份、父级、可见性与可选组件状态，其余字段借用场景数据。
    /// @note 仅在所属场景存活且数据未修改时使用。写入后重新查询，跨帧保存 ID 或快照。
    struct EntityView
    {
        EntityId id;
        const Transform& transform;
        bool visible;
        std::shared_ptr<const Model::PreparedModel> model;
        const std::string& name;
        EntityId parent;
        std::span<const EntityMaterialOverride> materialOverrides;
        std::optional<LightComponent> light;
        std::optional<CameraComponent> camera;
        std::optional<ScriptComponent> script;
    };

    /// @brief 编辑历史持有的实体快照，保留逻辑身份与局部状态。
    /// @note 名称、覆盖列表、灯光、相机与脚本组件按值复制，模型与已准备的覆盖材质共享只读资源。
    struct EntitySnapshot
    {
        EntityId id;
        Transform transform;
        bool visible = true;
        std::shared_ptr<const Model::PreparedModel> model;
        std::string name;
        EntityId parent;
        std::vector<EntityMaterialOverride> materialOverrides;
        std::optional<LightComponent> light;
        std::optional<CameraComponent> camera;
        std::optional<ScriptComponent> script;

    private:
        friend class Scene;
        // 只给历史快照标记来源，允许编辑内容和重排，但不能替换身份。
        uint64_t sourceScene_ = 0;
        EntityId capturedId_;
    };
}  // namespace Incubator::Scene
