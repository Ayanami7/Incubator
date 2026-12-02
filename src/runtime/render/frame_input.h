#pragma once

#include <array>
#include <cstdint>
#include <glm/mat4x4.hpp>
#include <span>

#include "runtime/render/display.h"
#include "runtime/render/lighting.h"
#include "runtime/render/material.h"
#include "runtime/render/mesh.h"
#include "runtime/render/shadow.h"

namespace Incubator
{
    namespace Render
    {
        /// @brief 渲染目标像素尺寸（宽高，单位：像素）。
        struct FrameExtent
        {
            uint32_t width;
            uint32_t height;

            bool operator==(const FrameExtent&) const = default;
        };

        /// @brief 帧级相机变换矩阵组（GLM 列主序）。
        struct CameraMatrices
        {
            glm::mat4 view;  ///< 世界空间到视图空间矩阵。
            /// @brief 最终右手系、零到一深度投影矩阵，包含应用所需的 Y 轴适配。
            glm::mat4 projection;
        };

        /// @brief 单条不可拥有的绘制提交项。
        struct DrawItem
        {
            Mesh mesh;          ///< 由同一 Renderer 创建的网格引用。
            Material material;  ///< 由同一 Renderer 创建的材质引用。
            glm::mat4 model;    ///< 最终模型到世界空间变换矩阵。
        };

        /// @brief 离屏 HDR 视口提交的单条 3D 调试辅助线段（世界空间端点与线性 RGB/透明度）。
        struct DebugLine
        {
            glm::vec3 start{0.0f};
            glm::vec3 end{0.0f};
            glm::vec3 color{1.0f};
            float alpha = 1.0f;
        };

        /// @brief 提交一帧渲染所需的应用输入。
        /// @note 两份绘制列表及调试线段列表仅在渲染提交调用期间借用，均可以为空。
        struct FrameInput
        {
            FrameExtent extent;
            CameraMatrices camera;
            std::span<const DrawItem> draws;
            Lighting lighting{};
            std::optional<ShadowFrame> shadow{};
            std::span<const DrawItem> shadowDraws{};  ///< 独立于主相机裁剪的投射物列表。
            DisplaySettings display{};
            bool iblEnabled = false;
            std::span<const DebugLine> debugLines{};  ///< 可选的 3D 调试线段列表（为空时零绘制开销）。
            std::span<const DrawItem> outlineDraws{};  ///< 可选的选中实体轮廓描边绘制列表（为空时零绘制开销）。
            std::array<float, 4> outlineColor{1.0f, 0.75f, 0.20f, 1.0f};  ///< 选中轮廓描边 sRGB RGBA 颜色。
            uint32_t spotShadowResolution = 512u;  ///< 每盏聚光灯的阴影分辨率。
            float spotShadowDepthBias = 0.001f;    ///< 零到一光源深度中的非负接收偏移。
            float spotShadowNormalBias = 0.02f;    ///< 沿几何世界法线偏移的非负距离。
            bool wireframe = false;  ///< 请求主场景线框预览，设备缺少能力时使用实体填充。
        };
    }  // namespace Render
}  // namespace Incubator
