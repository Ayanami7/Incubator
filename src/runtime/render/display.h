#pragma once

#include <cmath>

namespace Incubator::Render
{
    /// @brief 离屏视口色调映射模式。
    enum class ToneMappingMode
    {
        Off = 0,       ///< 应用曝光缩放后直通钳制至 [0, 1] 并编码 sRGB。
        Reinhard = 1,  ///< 应用曝光缩放后执行 Reinhard 色调映射并编码 sRGB。
        AcesFilmic = 2 ///< 应用曝光缩放后执行 ACES Filmic 曲线并编码 sRGB。
    };

    /// @brief 离屏视口显示设置，由场景保存并传入渲染帧输入。
    struct DisplaySettings
    {
        static constexpr float MIN_EXPOSURE_EV = -8.0f;
        static constexpr float MAX_EXPOSURE_EV = 8.0f;
        static constexpr float MAX_BLOOM_INTENSITY = 4.0f;

        ToneMappingMode toneMapping = ToneMappingMode::Reinhard;
        float exposureEv = 0.0f;      ///< 曝光补偿（EV），有效范围 [MIN_EXPOSURE_EV, MAX_EXPOSURE_EV]。
        bool skyboxEnabled = false;   ///< 是否在 HDR 场景底图绘制 IBL 环境天空盒。
        bool bloomEnabled = false;    ///< 是否启用 5 级 HDR Bloom 辉光后处理。
        float bloomThreshold = 1.0f;  ///< Bloom 高亮提取阈值（有限非负）。
        float bloomIntensity = 0.35f; ///< Bloom 叠加权重，有效范围 [0, MAX_BLOOM_INTENSITY]。
        bool ssaoEnabled = false;     ///< 是否启用屏幕空间环境光遮蔽。
        float ssaoRadius = 0.5f;       ///< 视图空间半径，范围 [0.05, 5]。
        float ssaoBias = 0.025f;       ///< 视图空间深度偏移，范围 [0, 0.5]。
        float ssaoIntensity = 1.0f;    ///< 遮蔽权重，范围 [0, 4]。

        /// @brief 校验色调映射、曝光、Bloom 与 SSAO 参数是否在合法范围内。
        bool valid() const noexcept
        {
            return (toneMapping == ToneMappingMode::Off || toneMapping == ToneMappingMode::Reinhard ||
                    toneMapping == ToneMappingMode::AcesFilmic) &&
                   std::isfinite(exposureEv) && exposureEv >= MIN_EXPOSURE_EV && exposureEv <= MAX_EXPOSURE_EV &&
                   std::isfinite(bloomThreshold) && bloomThreshold >= 0.0f &&
                   std::isfinite(bloomIntensity) && bloomIntensity >= 0.0f && bloomIntensity <= MAX_BLOOM_INTENSITY &&
                   ssaoRadius >= 0.05f && ssaoRadius <= 5.0f && ssaoBias >= 0.0f && ssaoBias <= 0.5f &&
                   ssaoIntensity >= 0.0f && ssaoIntensity <= 4.0f;
        }

        bool operator==(const DisplaySettings&) const = default;
    };
}  // namespace Incubator::Render
