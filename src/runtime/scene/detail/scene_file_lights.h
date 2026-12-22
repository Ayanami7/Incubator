#pragma once

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <string>
#include <string_view>

#include "runtime/scene/entity.h"
#include "runtime/scene/scene_description.h"

namespace Incubator::Scene::Detail
{
    /// @brief 计算将局部 -Z 旋转到归一化 direction 的单位四元数（覆盖同向、反向与竖直朝向）。
    glm::quat rotationFromNegativeZ(glm::vec3 direction);

    /// @brief 将实体局部光源组件编码为 1.6 格式的 JSON 对象字符串（不含位置与方向）。
    std::string encodeEntityLightJson(const LightComponent& light);

    /// @brief 从 1.6 格式的 JSON 对象字符串解码实体局部光源组件，错误附带 fieldPath。
    LightComponent decodeEntityLightJson(std::string_view json, std::string_view fieldPath);

    /// @brief 将 1.0–1.5 描述中的旧 lighting.localLights 按顺序追加为无父级实体，并清空旧数组。
    /// @note 先校验原有父级索引，避免越界索引误指新追加的灯光实体；容量或参数非法时抛出带字段路径的 IO 异常。
    void convertLegacyLocalLightsToEntities(SceneDescription& description);
}  // namespace Incubator::Scene::Detail
