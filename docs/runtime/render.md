# Render 渲染模块

Render 是 `IncubatorRuntime` 中基于 **Vulkan 1.3** 的具体图形渲染模块，负责设备与交换链管理、GPU 资源组所有权、材质与纹理上传、多光源/阴影/IBL 着色、离屏 HDR 后处理以及 ImGui 集成。公共头文件对外隐藏 Vulkan 原生类型，保持静态库对 Vulkan 的私有链接。

- **核心头文件**（`src/runtime/render/`）：`renderer.h`、`frame_input.h`、`gpu_resources.h`、`mesh.h`、`texture.h`、`material.h`、`sampler.h`、`lighting.h`、`shadow.h`、`display.h`、`scene_output.h`、`integration/imgui_renderer.h`
- **命名空间**：`Incubator::Render`

---

## 执行基线与设备选择

| 能力类别 | 要求说明 |
|---|---|
| **最低基线** | Windows、单窗口、主线程录制提交；Vulkan API 1.3（必需启用 `dynamicRendering` 与 `synchronization2`）、`VK_KHR_swapchain`、图形与呈现队列；可采样深度格式（`D32_SFLOAT` / `D16_UNORM`）与 HDR 附件格式（`R16G16B16A16_SFLOAT`） |
| **可选特性** | `VK_KHR_get_surface_capabilities2` + `VK_EXT_surface_maintenance1` + `VK_EXT_swapchain_maintenance1`（精确呈现 Fence，不支持时回退至 `vkQueueWaitIdle`）；图形队列时间戳（不支持时 `ViewportStats::gpuTimestampAvailable = false`）；`fillModeNonSolid`（主场景线框预览） |
| **物理设备排序** | 从满足基线的候选中按确定性优先级选取：独立显卡 > 集成显卡 > 虚拟 GPU > CPU > 其他 → 图形与呈现同队列族 → 支持 `swapchainMaintenance1` → 支持图形时间戳 → 更高 API 版本 |
| **Validation 模式** | `RendererValidationMode::Disabled`（默认）/ `Optional`（缺少层或 `VK_EXT_debug_utils` 时记告警并继续）/ `Required`（缺少则初始化失败） |
| **显存策略** | 采用 Vulkan 原生逐 Buffer / Image 内存分配（`VulkanDevice` 统一匹配内存类型并用一次性图形提交完成 staging 上传） |

---

## 对象职责与 GPU 生命周期

### 核心公开与内部组件

| 对象 | 所有权与职责 |
|---|---|
| `Renderer` | 借用 `Window::Window&`，管理 Vulkan 实例、设备、交换链、帧调度器、管线与 ImGui 后端；Window 须活到 `Renderer` 销毁之后 |
| `GpuResources` | 只可移动的显式 GPU 资源组（`renderer.createResources()`）；`reset()` 或析构时撤销组内全部对象持有，不阻塞等待 GPU |
| `Mesh` / `Texture` / `Material` | 可复制的非拥有 GPU 引用（内部持有 `weak_ptr`）；通过 `valid()` 查询是否仍存活，不延长设备或资源组寿命 |
| `SceneOutput` | `prepareSceneTarget()` 返回的当前帧槽场景图像非拥有引用，记录 `extent()` 与 `fxaaEnabled()` |
| `VulkanFrameScheduler` | 管理双帧槽轮转（每槽独立命令池、命令缓冲、获取信号量与提交 Fence）以及交换链呈现信号量/Fence，持有在途帧使用的资源至对应 Fence 完成 |

### 显式可释放的 GPU 资源组

```cpp
auto resources = renderer.createResources();
auto mesh      = renderer.createMesh(resources, vertices, indices);
auto texture   = renderer.createTexture(resources, cpuTexture, TextureMipMode::FullChain);
auto material  = renderer.createMaterial(resources, MaterialDesc{texture});

// 提取到提交返回期间须保留 resources；最后使用者结束后可随时撤销：
resources.reset();
```

| 场景阶段 | 资源保活与回收行为 |
|---|---|
| **直接创建（未传 `GpuResources`）** | 由 `Renderer` 持有至 `Renderer` 关闭，不受任何 `GpuResources::reset()` 影响 |
| **资源组创建与释放** | 由 `GpuResources` 持有；释放后立即阻止新建或未提交列表复用，但已提交到帧槽的渲染命令仍通过帧槽保活至对应 Fence 完成 |
| **材质依赖保活** | `Material` 内部强持有其引用的 `Texture` 与 `Sampler`，因此即使纹理所属的 `GpuResources` 先释放，只要材质或使用该材质的在途帧存活，纹理依然有效 |
| **Renderer 关闭** | 等待全部在途提交 Fence 与呈现完成，随后清空内部资源与外部存活组并使所有公开句柄失效；外部 `GpuResources` / `PreparedModel` 晚于 `Renderer` 析构安全 |

---

## 网格、纹理与材质约定

### 网格顶点布局（`mesh.h`）

`MeshVertex` 为紧密 48 字节标准布局（按 location 0–3 绑定），三角形列表固定使用 `uint32_t` 索引：

| 属性 | 类型与字节偏移 | 校验与上传处理 |
|---|---|---|
| `position` | `float[3]`（偏移 0） | 位置坐标，须为有限值 |
| `uv` | `float[2]`（偏移 12） | 主纹理坐标（UV0，左上原点） |
| `normal` | `float[3]`（偏移 20） | 几何局部法线；上传时以双精度归一化非零向量，零向量保留为无可用法线；顶点阶段随物体法线矩阵变换 |
| `tangent` | `float[4]`（偏移 32） | `xyz` 为局部切线、`w` 为手性（`±1`）；上传前归一化 `xyz` 并将 `w` 规范为 `±1`（退化或 `w == 0` 时四分量置零） |

### 纹理上传与颜色空间

`createTexture`（定义于 `renderer.h` 与 `texture.h`）支持以下两类上传：

- `createTexture(cpuTexture, TextureMipMode, TextureColorSpace)`：
  - `TextureColorSpace::Srgb`（`VK_FORMAT_R8G8B8A8_SRGB`）：用于基色与自发光纹理。
  - `TextureColorSpace::Linear`（`VK_FORMAT_R8G8B8A8_UNORM`）：用于法线与金属粗糙度纹理。
  - `TextureMipMode::FullChain`：在图形队列同步通过逐级 `vkCmdBlitImage` 生成至 `1×1` 的完整 mip 链（前置校验设备 `maxImageDimension2D`、格式 `BLIT_SRC`/`BLIT_DST`、线性过滤能力及 `maxMipLevels`；1×1 纹理保持单层）。
- `createTexture(floatTexture)`：上传 `FloatTextureResource` 为线性 `VK_FORMAT_R16G16B16A16_SFLOAT` 2D 或 6 面 Cubemap 及其预生成 mip 链，用于 IBL 环境与 BRDF LUT。
- 所有 `createTexture` 重载均在返回前完成同步上传，不保留 CPU 资源引用。

### 材质、着色与管线绑定（`material.h`、`sampler.h`）

`MaterialDesc` 创建时一次性写入 64 字节不可变 `MaterialData`（`std140`），核心字段包括：

- **基色与采样**：必需有效的 `Srgb` 基色贴图 `texture`（不能传空或线性纹理）、线性基色 `color`（`[0, 1]`）、`SamplerDesc`（默认 Nearest / Repeat；基础层若 `minFilter != magFilter` 时后端自动设置 `maxLod = 0.25` 以符合 Vulkan 规范区分缩小与放大过滤）。
- **着色模式（`ShadingMode`）**：
  - `Unlit`：直接输出 `textureLinear * color`。
  - `Lambert`：方向光与局部光源漫反射 + 阴影可见度 + 常量环境项 + 自发光。
  - `Pbr`：正交 TBN 切线空间法线扰动（退化时回退几何法线）、GGX 镜面 + 能量守恒漫反射 + 金属粗糙度通道（支持 `MaterialParameterMode::TextureFactor` 与 `FixedValue` 独立切换模式）+ 自发光；启用 `FrameInput::iblEnabled` 时以预过滤环境与 Split-Sum BRDF LUT 替代常量环境项。
- **透明度、双面与绕序**：
  - `AlphaMode::Opaque` / `Mask`（丢弃 `< alphaCutoff` 片元，启用深度写）/ `Blend`（关闭深度写，直通混合）。
  - `doubleSided` 控制背面剔除（`CullNone` / `CullBack`）与受光面法线自动翻转。
  - 逐物体根据模型矩阵行列式符号通过 `vkCmdSetFrontFace` 动态切换正面绕序，正确支持负缩放镜像实体。

| Descriptor 绑定 | 内容与更新频率 |
|---|---|
| **Set 0 / Binding 0** | 1808 字节 `std140` `FrameData`（相机矩阵、方向光、级联阴影、IBL 参数、局部光源元数据与 16 盏局部光源数组、聚光阴影矩阵），每帧槽等待 Fence 后写入一次 |
| **Set 0 / Binding 1, 5** | 方向光 CSM 阴影与聚光灯阴影 `sampler2DArray`（nearest / ClampToEdge / 非比较采样） |
| **Set 0 / Binding 2–4** | IBL 漫反射辐照度 `samplerCube`、预过滤镜面 `samplerCube` 与 BRDF 查找表 `sampler2D`（未准备时绑定安全占位图） |
| **Set 1 / Binding 0–4** | 材质基色贴图（0）、64 字节材质参数 Uniform（1）、法线贴图（2）、金属粗糙度贴图（3）、自发光贴图（4） |
| **Vertex Push Constant** | 112 字节 `VulkanObjectData`（64 字节 `model` 矩阵 + 48 字节三列对齐法线逆转置矩阵及行列式符号），逐绘制项录制 |

---

## 光照与阴影系统

### 光源参数（`lighting.h`）

- **`Lighting`**：包含共享世界空间方向光（`direction` 有限非零、`color` `[0,1]`、`intensity >= 0`、`ambient` `[0,1]`）与最多 `MAX_LOCAL_LIGHTS = 16` 盏局部光源 `localLights`。
- **`LocalLight`**：支持 `Point` 与 `Spot`，按 glTF `KHR_lights_punctual` 平滑窗口距离衰减与聚光内外锥角（`0 <= innerConeAngle <= outerConeAngle < π/2`）`smoothstep` 衰减计算；支持独立的 `castShadow` 开关。

### 阴影帧参数

`shadow.h` 提供三类纯 CPU 光源阴影投影构造器（`MAX_SHADOW_CASCADES = 4`，`MAX_SPOT_SHADOWS = 4`）：

| 函数 | 用途 |
|---|---|
| `makeShadowFrame(settings, direction)` | 根据固定 `center` / `halfExtent` / `nearPlane` / `farPlane` 构造单级正交阴影投影 |
| `makeShadowFrameForBounds(settings, direction, casterBounds)` | 按投射物世界包围盒自适应拟合范围并执行纹素网格对齐防抖 |
| `makeCascadedShadowFrame(settings, direction, camera, near, far, casterBounds)` | 按相机视锥执行 PSSM 对数-线性切分（`cascadeSplitLambda`）、包围球包裹与纹素对齐，生成 1–4 级 `cascadeViewProjections` 与 `cascadeSplits` |
| `makeSpotShadowViewProjection(light)` | 为启用的投影聚光灯（最多 4 盏，需满足正强度、非零外锥角与 `range > 0.05`）构造透视光源矩阵 |

- **采样与平滑**：使用 `VK_IMAGE_VIEW_TYPE_2D_ARRAY`（无阴影时绑定 1×1 全亮白图），片元按视图空间负深度选定级联层并执行 **3×3 亚像素 Tent PCF** 过滤，支持深度偏移（`depthBias`）、法线偏移（`normalBias`）、级联交界混合（`cascadeBlendRatio` in `[0, 0.5]`）以及 90%–100% 远距平滑淡出。

---

## 离屏 HDR 视口管线与后处理

`drawFrame(input, clearColor, recordUi)` 用于直接向交换链绘制无阴影基础帧；**`drawSceneTarget(output, input, clearColor, recordUi)`** 则是编辑器与完整视口管线的核心入口，按固定顺序执行以下渲染阶段：

```text
[1] 可选阴影深度 Pass ──► 方向光 CSM (2D_ARRAY) + 最多 4 盏聚光灯阴影 (2D_ARRAY)
         │
         ▼
[2] 线性 HDR 主场景 (R16G16B16A16_SFLOAT + 深度附件)
    ├── Opaque / Mask 绘制项（按材质双面与线框状态动态配置）
    ├── 可选环境天空盒 (LESS_OR_EQUAL，无 IBL 时回退 clearColor)
    ├── Blend 半透明绘制项（写入预乘线性颜色与覆盖 alpha）
    └── 可选 3D 调试辅助线 (debugLines, LINE_LIST)
         │
         ▼
[3] 可选 SSAO + 双边模糊 (R8_UNORM) ──► 由深度重建视图位置与法线，16 样本半球核
         │
         ▼
[4] 可选 5 级 HDR Bloom (R16G16B16A16_SFLOAT 链) ──► Karis 防闪烁提取 → 13-tap 降采样 → 9-tap 升采样
         │
         ▼
[5] 全屏 Display Pass ──► 合成 SSAO 与 Bloom → 还原半透明非预乘色 → 曝光([-8, +8] EV) → 色调映射 → sRGB 编码 → LDR (R8G8B8A8_UNORM)
         │
         ▼
[6] 可选 LDR FXAA ──► 固定质量抗锯齿输出到独立 RGBA8 图像
         │
         ▼
[7] 可选选中轮廓合成 ──► R8_UNORM 物体掩码绘制 + 屏幕空间圆形核膨胀描边（位于色调映射之后，保持锐利）
         │
         ▼
[8] 交换链 UI 合成 ──► ImGui 采样最终视口图像并与界面一起提交呈现
```

### 帧输入、显示设置与辅助接口

| 类型 / 接口 | 说明 |
|---|---|
| **`FrameInput`**（`frame_input.h`） | 汇集 `extent`、`camera`、借用的 `draws` / `shadowDraws` / `debugLines` / `outlineDraws` span、`lighting`、可选 `shadow`、`display`、`iblEnabled`、`outlineColor`、`spotShadow*` 参数以及 `wireframe` 请求 |
| **`DisplaySettings`**（`display.h`） | `toneMapping`（`Off` / `Reinhard` / `AcesFilmic`）、`exposureEv`（`[-8, +8]`）、`skyboxEnabled`、`bloomEnabled`、`bloomThreshold`（`>= 0`）、`bloomIntensity`（`[0, 4]`）、`ssaoEnabled`、`ssaoRadius`（`[0.05, 5]`）、`ssaoBias`（`[0, 0.5]`）、`ssaoIntensity`（`[0, 4]`） |
| **`lastViewportStats()`** | 非等待读取最近一次已完成视口帧槽的 `ViewportStats`（`hasCompletedSample`、`gpuTimestampAvailable`、`gpuTimeMs`、`sceneDrawCount`、`shadowDrawCount`） |
| **`captureLastSceneViewport()`** | 显式同步等待并回读最近一次成功提交的离屏视口最终 `RGBA8` 图像（无输出时返回 `std::nullopt`） |
| **`renderThumbnail(...)`** | 在独立离屏目标上同步渲染 LDR 缩略图（默认 `128×128`，启用主场景 + Display Pass，关闭阴影/Bloom/FXAA），结果归调用方 `GpuResources` 持有 |
| **`registerUiTexture` / `unregisterUiTexture`** | 注册/注销供 ImGui 采样的二维 `Texture`；交换链重建后标识保持有效，注销后在途帧仍安全保留至 Fence 完成 |
| **`wireframeSupported()`** | 查询当前物理设备是否启用了 `fillModeNonSolid` |

### GPU IBL 预计算

在调用 `prepareDisplayResources` 后，调用 `prepareEnvironmentPrecomputeResources(...)` 安装等距柱状转立方体、辐照度卷积与 GGX 预过滤管线：
- `buildIblFromEquirectangular(resources, equirectHdr)` 在一次同步提交中将线性 `RGBA16F` 2D HDRI 转换为 `32×32` 单级漫反射辐照度 Cubemap 与 `128×128` 8 级预过滤镜面 Cubemap，存入指定 `GpuResources`。
- `prepareIblResources(irradiance, prefiltered, brdfLut)` 安装或热切换共享 IBL 环境与 BRDF LUT（切换前等待全部在途帧槽完成并更新描述符）。

---

## ImGui 集成与帧调用时序

`Integration::ImGuiRenderer` 基于固定版本 `v1.91.9b-docking`（启用 Docking 与键盘导航，单操作系统窗口）接入 Vulkan Dynamic Rendering 与 GLFW 后端：

1. **字体与 DPI 缩放**：优先从 `<cwd>/assets/fonts/NotoSansSC-Regular.otf` 加载字体（覆盖英文与常用简体中文，缺失时记告警回退内置默认字体）。基础字号为 `18`（基础 `FramePadding` `(8, 6)`、`WindowPadding` `(12, 12)`），每帧在 `beginUiFrame()` 中检测显示器 `contentScale` 与像素密度 `framebufferScale = framebufferHeight / windowHeight`，变化时等待 GPU 空闲后按 `18 × contentScale` 重建字体图集，并以 `FontGlobalScale = 1 / framebufferScale`、样式缩放 `contentScale / framebufferScale` 抵消双重放大。可通过 `setUiStyleCallback()` 注册基础主题回调。
2. **标准主循环时序**：
   ```cpp
   window->beginInputFrame();
   window->pollEvents();

   if (const auto extent = renderer.beginUiFrame())  // 最小化或零尺寸时返回 nullopt 并跳过绘制
   {
       // 1. 构建面板与视口布局，若使用离屏视口则调用 prepareSceneTarget() 与 sceneImage()
       // 2. 完成业务编辑并调用 Scene::extractSceneFrame(...)
       renderer.imgui().endFrame();
       void* uiData = renderer.imgui().drawData();
       if (frame)
           renderer.drawSceneTarget(output, frame->input(), clearColor,
                                    [&](void* cmd) { renderer.imgui().recordDrawData(uiData, cmd); });
   }
   ```
   > 若提交期间检测到交换链尺寸已与 `input.extent` 不一致，Renderer 会跳过本轮提交并在下一帧 `beginUiFrame()` 自动重建交换链与后端，避免将旧比例画面提交到新尺寸目标。
