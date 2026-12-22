#pragma once

#include <optional>
#include <span>
#include <vector>

#include "runtime/render/frame_input.h"
#include "runtime/scene/entity.h"

namespace Incubator::Scene
{
    class Scene;

    /// @brief 从 Scene 提取的一帧渲染数据。
    /// @note 复制或移动时不会保存指向其他帧 vector 的 span。
    /// 不持有 PreparedModel 或 GPU 对象；从提取到提交返回期间须由消费者保留对应模型与材质覆盖。
    struct SceneFrame
    {
        Render::FrameExtent extent{0, 0};
        Render::CameraMatrices camera{glm::mat4(1), glm::mat4(1)};
        std::vector<Render::DrawItem> draws;
        Render::Lighting lighting{};
        std::optional<Render::ShadowFrame> shadow{};
        std::vector<Render::DrawItem> shadowDraws;
        std::vector<Render::DrawItem> outlineDraws;
        Render::DisplaySettings display{};
        bool iblEnabled = false;
        uint32_t spotShadowResolution = 512u;
        float spotShadowDepthBias = 0.001f;
        float spotShadowNormalBias = 0.02f;

        /// @brief 创建提交渲染所需的借用输入。
        /// @return 指向此帧绘制列表的输入视图。
        /// @note 仅在提交时借用；渲染提交返回前必须保持此帧及其存储有效。
        Render::FrameInput input() const&;
        Render::FrameInput input() const&& = delete;
    };

    /// @brief 从场景全局光照参数与实体光源组件构建一份自有的 Render::Lighting。
    /// @note 按 Scene 公开顺序提取，独立于模型、视锥及绘制次数；帧内 enabled 为实体 visible 与组件 enabled 的逻辑与。
    Render::Lighting extractSceneLighting(const Scene& scene);

    /// @brief 从场景提取用于一次渲染提交的帧数据。
    /// @param scene 待提取的场景。
    /// @param extent 实际渲染尺寸。
    /// @param frustumCulling 是否执行视锥体剔除。
    /// @param shadows 消费者阴影设置；方向光或聚光灯启用阴影时，从全部可见且有模型的实体提取投射物。
    /// @param iblEnabled 是否启用会话共享的 PBR IBL 环境光照。
    /// @param selectedEntity 可选的当前选中实体标识；有效且可见时额外提取轮廓描边绘制项。
    /// @return 成功提取的场景帧；尺寸无效时返回空值。
    /// @note 不执行 I/O、资源上传或 GPU 验证。仅剔除边界可靠且完全位于当前视锥体之外的实体。
    /// @throws Error::Exception 有效尺寸下，启用的阴影设置无效时抛出 CONFIG。
    std::optional<SceneFrame> extractSceneFrame(const Scene& scene, Render::FrameExtent extent,
                                                bool frustumCulling = true, const Render::ShadowSettings& shadows = {},
                                                bool iblEnabled = false, EntityId selectedEntity = {});

    /// @brief 为选中集合提取描边绘制项。同一实体只提取一次，沿用主绘制的可见性与裁剪规则。
    std::optional<SceneFrame> extractSceneFrame(const Scene& scene, Render::FrameExtent extent, bool frustumCulling,
                                                const Render::ShadowSettings& shadows, bool iblEnabled,
                                                std::span<const EntityId> selectedEntities);

    /// @brief 使用场景自带的阴影与 IBL 设置提取渲染帧，避免应用层重复保存状态副本。
    std::optional<SceneFrame> extractSceneFrame(const Scene& scene, Render::FrameExtent extent, bool frustumCulling,
                                                std::span<const EntityId> selectedEntities);
}  // namespace Incubator::Scene
