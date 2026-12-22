#pragma once

#include "runtime/scene/entity.h"

namespace Incubator::Scene::Detail
{
    /// @brief 实体身份和层级使用逻辑 ID，与 Registry 内部槽位无关。
    struct EntityMetadata
    {
        EntityId id;
        std::string name;
        EntityId parent;
        bool visible = true;
    };

    /// @brief 仅在实体挂载模型时存在；每个实体独立持有材质覆盖列表，允许共享模型。
    struct ModelBinding
    {
        std::shared_ptr<const Model::PreparedModel> model;
        std::vector<EntityMaterialOverride> materialOverrides;
    };
}  // namespace Incubator::Scene::Detail
