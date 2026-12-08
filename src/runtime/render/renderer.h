#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>

#include "runtime/render/frame_input.h"
#include "runtime/render/gpu_resources.h"
#include "runtime/render/material.h"
#include "runtime/render/mesh.h"
#include "runtime/render/scene_output.h"
#include "runtime/render/texture.h"

namespace Incubator
{
    namespace Window
    {
        class Window;
    }

    namespace Resource
    {
        class FloatTextureResource;
        class ShaderResource;
        class TextureResource;
    }  // namespace Resource

    namespace Render
    {
        namespace Detail
        {
            struct RendererReviewAccess;
        }
        namespace Integration
        {
            class ImGuiRenderer;
        }

        enum class RendererValidationMode
        {
            Disabled,
            Optional,
            Required
        };

        /// @brief 离屏视口各渲染 Pass 的 GPU 耗时细分（毫秒）；当帧未执行或不支持时间戳时为 std::nullopt。
        struct ViewportPassTimings
        {
            std::optional<double> directionalShadowMs;  ///< 方向光级联阴影深度 Pass 耗时。
            std::optional<double> spotShadowMs;         ///< 聚光灯阴影深度 Pass 耗时。
            std::optional<double> sceneMainMs;          ///< HDR 主场景 Pass（含天空盒与调试线）耗时。
            std::optional<double> outlineMs;            ///< 选中实体轮廓掩码与合成 Pass 耗时。
            std::optional<double> ssaoMs;               ///< SSAO 环境光遮蔽与双边模糊 Pass 耗时。
            std::optional<double> bloomMs;              ///< HDR Bloom 降/升采样链耗时。
            std::optional<double> displayMs;            ///< Display 色调映射与 sRGB 输出 Pass 耗时。
            std::optional<double> fxaaMs;               ///< LDR FXAA 抗锯齿 Pass 耗时。
        };

        /// @brief 最近一次已完成的离屏视口帧统计样本。
        struct ViewportStats
        {
            bool hasCompletedSample = false;     ///< 是否已有至少一帧完成的离屏视口样本。
            bool gpuTimestampAvailable = false;  ///< 当前图形队列是否支持有效 GPU 时间戳。
            std::optional<double> gpuTimeMs;     ///< 最近一次完成样本的离屏视口 GPU 总耗时（毫秒）。
            ViewportPassTimings passTimings{};   ///< 最近一次完成样本的各 Pass GPU 耗时细分。
            uint32_t sceneDrawCount = 0;         ///< 与该完成样本同帧的主场景绘制实例数。
            uint32_t sceneDrawCallCount = 0;     ///< 与该完成样本同帧的主场景实际 vkCmdDrawIndexed 批次数。
            uint32_t shadowDrawCount = 0;        ///< 与该完成样本同帧的阴影绘制实例数（关闭阴影时为 0）。
            uint32_t shadowDrawCallCount = 0;    ///< 与该完成样本同帧的阴影实际 vkCmdDrawIndexed 批次数（关闭阴影时为 0）。
        };

        /// @brief 渲染器实时 GPU 显存分类统计（字节）与可选设备本地堆预算。
        struct GpuMemoryStats
        {
            uint64_t meshBytes = 0;                     ///< 所有存活网格顶点与索引缓冲占用字节数。
            uint64_t textureBytes = 0;                  ///< 所有存活纹理（含 2D、Cubemap 与 IBL）占用字节数。
            uint64_t renderTargetBytes = 0;             ///< 离屏视口目标、阴影深度图与帧槽深度附件占用字节数。
            uint64_t uniformAndMiscBytes = 0;           ///< 帧/材质统一缓冲、调试线动态缓冲与内部占位纹理占用字节数。
            uint64_t totalAllocatedBytes = 0;           ///< 上述四类分配字节数精确之和。
            uint32_t meshCount = 0;                     ///< 当前存活的网格对象数量。
            uint32_t textureCount = 0;                  ///< 当前存活的纹理对象数量。
            std::optional<uint64_t> deviceUsageBytes;   ///< 支持 VK_EXT_memory_budget 时设备本地堆当前占用字节数。
            std::optional<uint64_t> deviceBudgetBytes;  ///< 支持 VK_EXT_memory_budget 时设备本地堆可用预算字节数。
        };

        /// @brief 显式回读的最近一次成功提交的离屏视口 LDR 图像。
        struct CapturedViewportImage
        {
            FrameExtent extent{};
            std::vector<uint8_t> rgba8;  ///< 紧密排列的 RGBA8 像素（顶行至底行），大小为 width * height * 4。
        };

        /// @brief GPU 预计算生成的漫反射辐照度与预过滤镜面环境。
        struct IblEnvironment
        {
            Texture irradiance;
            Texture prefiltered;
        };

        class Renderer
        {
        public:
            explicit Renderer(Window::Window& window,
                              RendererValidationMode validationMode = RendererValidationMode::Disabled);
            ~Renderer();

            Renderer(const Renderer&) = delete;
            Renderer& operator=(const Renderer&) = delete;

            Renderer(Renderer&&) noexcept;
            Renderer& operator=(Renderer&&) noexcept;

            /// @brief 创建本 Renderer 的空资源组；组内对象可在最后使用结束后回收。
            /// @note Renderer 关闭会清空并使组失效，组可以晚于 Renderer 析构。
            GpuResources createResources();

            /// @brief 同步复制非空的三角形列表数据。
            /// @param vertices 顶点数据，仅在本次调用期间借用。
            /// @param indices 索引数据，仅在本次调用期间借用。
            /// @return 由此 Renderer 持有的网格引用。
            /// @note 返回的 Mesh 仅可与此 Renderer 配合使用。
            /// @note normal 为有限的几何局部法线，可为零或非单位向量；非零法线上传前归一化，顶点阶段变换后再次归一化。
            /// @throws Error::Exception 法线非有限或顶点/索引不满足三角形列表约定。
            Mesh createMesh(std::span<const MeshVertex> vertices, std::span<const uint32_t> indices);

            /// @brief 与直接创建共用上传路径，由指定资源组代替 Renderer 保留本次创建。
            /// @note 组须有效且属于本 Renderer；输入约定与直接 createMesh 相同。
            Mesh createMesh(GpuResources& resources, std::span<const MeshVertex> vertices,
                            std::span<const uint32_t> indices);

            /// @brief 同步上传 RGBA8 像素。
            /// @param texture CPU 纹理，仅在本次调用期间借用。
            /// @param mipMode mip 链生成方式。
            /// @param colorSpace 纹理像素色彩空间，默认 Srgb；数据贴图应使用 Linear。
            /// @return 由此 Renderer 持有的纹理引用。
            /// @note FullChain 会在返回前生成完整 GPU mip 链；默认只上传第 0 级。
            /// 返回的 Texture 仅可用于此 Renderer。
            Texture createTexture(const Resource::TextureResource& texture,
                                  TextureMipMode mipMode = TextureMipMode::BaseLevel,
                                  TextureColorSpace colorSpace = TextureColorSpace::Srgb);

            /// @brief 同步上传并由指定资源组持有纹理；组须有效且属于本 Renderer。
            Texture createTexture(GpuResources& resources, const Resource::TextureResource& texture,
                                  TextureMipMode mipMode = TextureMipMode::BaseLevel,
                                  TextureColorSpace colorSpace = TextureColorSpace::Srgb);

            /// @brief 同步上传线性 RGBA16F 浮点纹理（支持 2D 与 Cubemap 多级 mip 链）。
            /// @param texture CPU 浮点纹理，仅在本次调用期间借用。
            /// @return 由此 Renderer 持有的纹理引用。
            Texture createTexture(const Resource::FloatTextureResource& texture);

            /// @brief 同步上传线性 RGBA16F 浮点纹理并由指定资源组持有。
            Texture createTexture(GpuResources& resources, const Resource::FloatTextureResource& texture);

            /// @brief 准备共享场景着色器以及帧和材质布局。
            /// @param vertexShader 顶点着色器资源。
            /// @param fragmentShader 片段着色器资源。
            /// @note 复制着色器数据以支持兼容的 Pipeline 重建；不保留 CPU 资源。空帧或仅绘制 UI 时无需调用。
            void prepareSceneResources(const Resource::ShaderResource& vertexShader,
                                       const Resource::ShaderResource& fragmentShader);

            /// @brief 在场景资源准备后复制阴影深度顶点 Shader，首次启用时创建深度资源。
            /// @param vertexShader 使用共同 FrameData 与模型矩阵的深度顶点 Shader。
            /// @note 未启用阴影的调用方不需要调用；不读取文件或保留 CPU Resource。
            void prepareShadowResources(const Resource::ShaderResource& vertexShader);
            /// @brief 准备实心及镂空阴影深度 Shader，供独立视口按需创建管线。
            void prepareShadowResources(const Resource::ShaderResource& vertexShader,
                                        const Resource::ShaderResource& maskVertex,
                                        const Resource::ShaderResource& maskFragment);

            /// @brief 准备离屏视口显示 Pass（色调映射与 sRGB 编码）所需全屏 Shader。
            /// @param vertexShader 全屏三角形顶点着色器资源。
            /// @param fragmentShader 显示 Pass 片元着色器资源。
            /// @note 须在首次调用 drawSceneTarget 之前准备；仅复制 SPIR-V 字码，不保留 CPU Resource。
            void prepareDisplayResources(const Resource::ShaderResource& vertexShader,
                                         const Resource::ShaderResource& fragmentShader);

            /// @brief 准备离屏视口 LDR FXAA 所需片元着色器，首次启用时按需调用。
            /// @param fragmentShader FXAA 片元着色器资源。
            /// @note 须在 prepareDisplayResources 之后调用，复用全屏顶点着色器；仅复制 SPIR-V 字码，不保留 CPU Resource。
            void prepareFxaaResources(const Resource::ShaderResource& fragmentShader);

            /// @brief 准备环境天空盒背景渲染着色器，首次启用时按需调用。
            /// @note 须在 prepareSceneResources 之后调用；仅复制 SPIR-V 字码创建无顶点天空盒管线，不保留 CPU Resource。
            void prepareSkyboxResources(const Resource::ShaderResource& vertexShader,
                                        const Resource::ShaderResource& fragmentShader);

            /// @brief 准备离屏视口 HDR Bloom 降/升采样所需片元着色器，首次启用时按需调用。
            /// @note 须在 prepareDisplayResources 之后调用，复用全屏顶点着色器；仅复制 SPIR-V 字码。
            void prepareBloomResources(const Resource::ShaderResource& prefilterShader,
                                       const Resource::ShaderResource& downsampleShader,
                                       const Resource::ShaderResource& upsampleShader);

            /// @brief 准备深度 SSAO 与双边模糊管线，须在 prepareDisplayResources 之后调用。
            void prepareSsaoResources(const Resource::ShaderResource& ssaoFrag, const Resource::ShaderResource& blurFrag);

            /// @brief 准备离屏视口 3D 调试辅助线渲染着色器，首次使用 `FrameInput::debugLines` 时按需调用。
            /// @note 须在 prepareSceneResources 之后调用；仅复制 SPIR-V 字码创建线段管线，不保留 CPU Resource。
            void prepareDebugLineResources(const Resource::ShaderResource& vertexShader,
                                           const Resource::ShaderResource& fragmentShader);

            /// @brief 准备离屏视口选中实体轮廓描边片元着色器，首次使用 `FrameInput::outlineDraws` 时按需调用。
            /// @note 须在 prepareSceneResources 与 prepareDisplayResources 之后调用；复用场景与全屏顶点着色器。
            void prepareOutlineResources(const Resource::ShaderResource& maskFragmentShader,
                                         const Resource::ShaderResource& compositeFragmentShader);

            /// @brief 准备 HDRI 转换、辐照度卷积及镜面预过滤的离屏图形管线。
            /// @note 须在 prepareDisplayResources 之后调用，复用全屏顶点着色器。
            void prepareEnvironmentPrecomputeResources(const Resource::ShaderResource& equirectToCubeFrag,
                                                       const Resource::ShaderResource& irradianceFrag,
                                                       const Resource::ShaderResource& prefilterFrag);

            /// @brief 同步将等距柱状线性 RGBA16F 纹理转换为 32×32 辐照度与 128×128 八级预过滤 Cubemap。
            /// @param resources 持有两张输出纹理的 GPU 资源组。
            /// @param equirectHdr 由当前 Renderer 创建的 2D 浮点环境纹理。
            IblEnvironment buildIblFromEquirectangular(GpuResources& resources, const Texture& equirectHdr);

            /// @brief 安装或热切换共享 IBL 环境，更新绑定前等待全部在途帧槽完成。
            /// @param irradiance 6 面 Cubemap 漫反射辐照度纹理。
            /// @param prefiltered 6 面 Cubemap 按粗糙度预过滤镜面环境纹理。
            /// @param brdfLut 2D BRDF 查找表纹理。
            /// @note 须在 prepareSceneResources 之后调用；三张线性浮点纹理均须由此 Renderer 创建。
            void prepareIblResources(const Texture& irradiance, const Texture& prefiltered, const Texture& brdfLut);

            /// @brief 根据描述创建不可变材质绑定。
            /// @param desc 材质描述，仅在本次调用期间借用。
            /// @return 由此 Renderer 持有的材质引用。
            /// @note 需要先准备场景着色器，并传入由此 Renderer 创建的有效 Texture；参数会被复制。
            Material createMaterial(const MaterialDesc& desc);

            /// @brief 由指定资源组持有材质；材质另外持有所用纹理，与纹理所在组无关。
            /// @note 组及纹理均须有效且属于本 Renderer；其余约定与直接 createMaterial 相同。
            Material createMaterial(GpuResources& resources, const MaterialDesc& desc);

            /// @brief 准备交换链和后端，并开始 UI 帧。
            /// @return 实际渲染尺寸；无可用尺寸时返回空值并跳过本帧。
            std::optional<FrameExtent> beginUiFrame();

            /// @brief 提交场景帧并在当前渲染通道中记录 UI。
            /// @param input 场景帧输入；不接受启用阴影的输入，尺寸变化后的过期输入会被跳过。
            /// @param clearColor 清屏颜色；RGB 使用 sRGB 编码，alpha 为线性值，与 ImGui 后端一致。
            /// @param recordUi 在活动颜色/深度渲染作用域内调用的 UI 记录回调。
            /// @note 回调参数是原生命令缓冲区，仅在本次回调期间有效。
            void drawFrame(const FrameInput& input, const std::array<float, 4>& clearColor,
                           const std::function<void(void*)>& recordUi = {});
            /// @brief 等待当前帧槽后准备独立场景图像；零尺寸返回无效引用。
            /// @param extent 目标像素尺寸。
            /// @param fxaa 本帧是否启用离屏视口 LDR FXAA；将随引用记录并由 sceneImage 与 drawSceneTarget 共用。
            SceneOutput prepareSceneTarget(FrameExtent extent, bool fxaa = false);
            /// @brief 同帧先绘制阴影深度（启用时）与独立场景，再记录交换链 UI。
            /// @note 启用阴影前需准备深度 Shader；阴影同时作用于 Lambert 与 PBR 直接光。
            void drawSceneTarget(const SceneOutput& output, const FrameInput& input,
                                 const std::array<float, 4>& clearColor,
                                 const std::function<void(void*)>& recordUi = {});
            /// @brief 返回当前槽场景图像的 UI 纹理标识，供 Integration 消费。
            uint64_t sceneImage(const SceneOutput& output);
            /// @brief 注册本 Renderer 的二维纹理，返回供 ImGui 采样的纹理标识。
            uint64_t registerUiTexture(const Texture& texture);
            /// @brief 注销纹理标识。当前帧和在途帧仍可使用已记录的引用。
            void unregisterUiTexture(uint64_t textureId) noexcept;
            /// @brief 同步渲染独立的 LDR 缩略图，由调用方的资源组持有。
            /// @note 使用输入的相机、绘制项、光照、色调映射和曝光；零尺寸返回空值。
            std::optional<Texture> renderThumbnail(GpuResources& resources, const FrameInput& input,
                                                   const std::array<float, 4>& clearColor,
                                                   FrameExtent extent = {128, 128});
            /// @brief 返回最近一次已完成的离屏视口帧统计样本（非等待读取）。
            ViewportStats lastViewportStats() const noexcept;
            /// @brief 实时汇总当前渲染器各分类 GPU 显存占用及可选设备本地堆预算。
            GpuMemoryStats memoryStats() const;

            /// @brief 判断当前设备是否支持主场景线框预览。
            bool wireframeSupported() const noexcept;
            /// @brief 显式同步等待并回读最近一次成功提交的离屏视口 LDR 图像（含色调映射与可选 FXAA 结果）。
            /// @return 无可用离屏视口输出时返回空值。
            std::optional<CapturedViewportImage> captureLastSceneViewport();
            /// @brief 注册基础 UI 样式回调，在初始化和 DPI 重建时重新应用主题后再缩放尺寸。
            void setUiStyleCallback(std::function<void()> callback);
            Integration::ImGuiRenderer& imgui();

        private:
            friend struct Detail::RendererReviewAccess;
            class Impl;
            std::unique_ptr<Impl> impl_;
        };
    }  // namespace Render
}  // namespace Incubator
