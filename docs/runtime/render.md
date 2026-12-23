# Render 渲染模块

Render 是 `IncubatorRuntime` 中基于 **Vulkan 1.3** 的具体图形渲染模块，负责设备与交换链管理、GPU 资源组所有权、材质与纹理上传、多光源/阴影/IBL 着色、离屏 HDR 后处理以及 ImGui 集成。公共头文件对外隐藏 Vulkan 原生类型，保持静态库对 Vulkan 的私有链接。

- **核心头文件**（`src/runtime/render/`）：`renderer.h`、`frame_input.h`、`gpu_resources.h`、`mesh.h`、`texture.h`、`material.h`、`sampler.h`、`lighting.h`、`shadow.h`、`display.h`、`scene_output.h`、`integration/imgui_renderer.h`
- **命名空间**：`Incubator::Render`

---

## 执行基线与设备选择

| 能力类别 | 要求说明 |
|---|---|
| **最低基线** | Windows、单窗口、主线程录制提交；Vulkan API 1.3（必需启用 `dynamicRendering` 与 `synchronization2`）、`VK_KHR_swapchain`、图形与呈现队列；可采样深度格式（`D32_SFLOAT` / `D16_UNORM`）与 HDR 附件格式（`R16G16B16A16_SFLOAT`） |
| **可选特性** | 精确呈现 Fence 扩展（不支持时自动回退至队列同步）；图形队列时间戳（不支持时 `ViewportStats::gpuTimestampAvailable = false` 且全部 `passTimings` 为 `std::nullopt`）；`fillModeNonSolid`（主场景线框预览，查询入口为 `wireframeSupported()`）；`VK_EXT_debug_utils` 实例扩展（与 Validation 解耦，可用时自动启用并为 GPU 对象命名及录制各 Pass 调试标签）；`VK_EXT_memory_budget` 设备扩展（可用时供 `GpuMemoryStats` 回传设备本地堆占用与预算，不可用时返回 `std::nullopt`） |
| **物理设备排序** | 从满足基线的候选中按确定性优先级选取：独立显卡 > 集成显卡 > 虚拟 GPU > CPU > 其他 → 图形与呈现同队列族 → 支持精确呈现扩展 → 支持图形时间戳 → 更高 API 版本 |
| **Validation 模式** | `RendererValidationMode::Disabled`（默认）/ `Optional`（缺少层或调试扩展时记告警并继续）/ `Required`（缺少则初始化失败） |

---

## 对象职责与 GPU 生命周期

### 公开句柄与核心类型

| 类型 | 所有权与职责 |
|---|---|
| `Renderer` | 借用 `Window::Window&`，管理设备、交换链、帧调度、管线与 ImGui 后端；`Window` 须活到 `Renderer` 销毁之后 |
| `GpuResources` | 只可移动的显式 GPU 资源组（`renderer.createResources()`）；`reset()` 或析构时撤销组内全部对象持有，不阻塞等待 GPU |
| `Mesh` / `Texture` / `Material` | 可复制的非拥有 GPU 引用；通过 `valid()` 查询是否仍存活，不延长设备或资源组寿命 |
| `SceneOutput` | `prepareSceneTarget()` 返回的当前帧槽场景图像非拥有引用，提供 `valid()`、`extent()` 与 `fxaaEnabled()` |
| `IblEnvironment` | `buildIblFromEquirectangular()` 返回的结果结构，包含 `irradiance` 与 `prefiltered` 两张 `Texture` 引用 |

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
| **资源组创建与释放** | 由 `GpuResources` 持有；释放后立即阻止新建或未提交列表复用，已提交到在途帧槽的渲染命令仍继续保活至关联 Fence 完成 |
| **材质依赖保活** | `Material` 内部强持有其引用的 `Texture` 与采样器状态；即使纹理所属 `GpuResources` 先释放，只要材质或在途帧存活，纹理依然有效 |
| **Renderer 关闭** | 等待全部在途任务与呈现完成，随后清空内部资源与外部存活组并使所有公开句柄失效；外部 `GpuResources` / `PreparedModel` 晚于 `Renderer` 析构安全 |

---

## 分阶段资源准备调用链

`Renderer` 通过以下 `prepare*Resources` 与预计算接口注入 SPIR-V 着色器或 IBL 纹理，部分可选阶段有前置依赖（未满足时抛出 `Error::Exception(RENDER)`）：

| 准备接口 | 前置依赖 | 适用路径 / 说明 |
|---|---|---|
| `prepareSceneResources(vert, frag)` | 无 | 安装主场景着色器与帧/材质布局；创建 `Material`、调用 `renderThumbnail` 或准备阴影/天空盒/调试线/IBL/轮廓前必需 |
| `prepareDisplayResources(vert, frag)` | 无 | 安装离屏视口色调映射与 sRGB 编码全屏 Pass；首次 `drawSceneTarget` 或 `renderThumbnail` 前必需 |
| `prepareShadowResources(vert)` / `(vert, maskVert, maskFrag)` | `prepareSceneResources` | 安装阴影深度着色器（复制 SPIR-V 字码；可选支持 `AlphaMode::Mask` 镂空阴影） |
| `prepareSkyboxResources(vert, frag)` | `prepareSceneResources` | 安装离屏 HDR 天空盒背景管线 |
| `prepareDebugLineResources(vert, frag)` | `prepareSceneResources` | 安装 3D 调试辅助线段管线 |
| `prepareIblResources(irr, pre, lut)` | `prepareSceneResources` | 安装或热切换线性 `RGBA16F` 漫反射辐照度/预过滤镜面 Cubemap 与 2D BRDF LUT（更新前等待在途帧完成） |
| `prepareFxaaResources(frag)` | `prepareDisplayResources` | 安装离屏 LDR FXAA 后处理（复用全屏顶点着色器） |
| `prepareBloomResources(prefilter, down, up)` | `prepareDisplayResources` | 安装 5 级 HDR Bloom 后处理（复用全屏顶点着色器） |
| `prepareSsaoResources(ssaoFrag, blurFrag)` | `prepareDisplayResources` | 安装深度 SSAO 与双边模糊后处理（复用全屏顶点着色器） |
| `prepareEnvironmentPrecomputeResources(equirect, irr, pre)` | `prepareDisplayResources` | 安装用于 `buildIblFromEquirectangular` 的等距柱状图转 IBL Cubemap 管线 |
| `prepareOutlineResources(maskFrag, compositeFrag)` | `prepareSceneResources` + `prepareDisplayResources` | 复用主场景与全屏顶点着色器，安装选中轮廓掩码与合成管线 |

---

## 网格、纹理与材质约定

### 网格顶点布局（`mesh.h`）

`MeshVertex` 为紧密 48 字节标准布局（三角形列表固定使用 `uint32_t` 索引）：

| 属性 | 类型与字节偏移 | 校验与上传处理 |
|---|---|---|
| `position` | `float[3]`（偏移 0） | 位置坐标，须为有限值；`createMesh` 对索引引用的有限顶点计算并缓存局部 `Math::Aabb` 供阴影视锥裁剪使用 |
| `uv` | `float[2]`（偏移 12） | 主纹理坐标（UV0，左上原点） |
| `normal` | `float[3]`（偏移 20） | 几何局部法线；上传时归一化非零向量，零向量保留为无可用法线；顶点阶段随物体法线矩阵变换后再次归一化 |
| `tangent` | `float[4]`（偏移 32） | `xyz` 为局部切线、`w` 为手性（`±1`）；上传前归一化 `xyz` 并将 `w` 规范为 `±1`（退化或 `w == 0` 时四分量置零） |

### 纹理上传与颜色空间

`createTexture`（定义于 `renderer.h` 与 `texture.h`）支持以下两类上传，均在返回前完成同步传输，不保留 CPU 资源引用：

- `createTexture(cpuTexture, TextureMipMode, TextureColorSpace)`：
  - `TextureColorSpace::Srgb`（sRGB RGBA8）：用于基色与自发光纹理。
  - `TextureColorSpace::Linear`（线性 UNORM RGBA8）：用于法线与金属粗糙度纹理。
  - `TextureMipMode::FullChain`：在图形队列同步生成至 `1×1` 的完整 mip 链（前置校验设备分辨率、格式 blit 与线性过滤能力；`1×1` 纹理保持单层）。
- `createTexture(floatTexture)`：上传 `FloatTextureResource` 为线性 `RGBA16F` 2D 或 6 面 Cubemap 及其预生成 mip 链，用于 IBL 环境与 BRDF LUT。

### 材质、着色与采样（`material.h`、`sampler.h`）

`MaterialDesc` 创建时一次性写入不可变材质数据与贴图引用：

| 字段 | 默认值 / 约定 |
|---|---|
| `texture` | 必需有效的 `Srgb` 基色贴图（不可为空或线性纹理） |
| `color` | 线性 RGB 基色因子，各分量位于 `[0, 1]` |
| `sampler` | `SamplerDesc`（包含 `minFilter`/`magFilter`：`Nearest`/`Linear`，以及 `mipFilter`：`BaseLevel`/`Nearest`/`Linear`；默认全 `Nearest` / `BaseLevel` / `Repeat`） |
| `shading` | `ShadingMode::Unlit` / `Lambert` / `Pbr`（默认 `Unlit`） |
| `normalTexture` / `normalScale` | 可选线性切线空间法线贴图与 XY 缩放系数（有限且 `>= 0`，默认 `1.0`） |
| `metallicRoughnessTexture` | 可选线性金属粗糙度贴图（`G = roughness`、`B = metallic`） |
| `roughness` / `roughnessMode` | 粗糙度因子 `[0, 1]`（默认 `1.0`）；支持 `TextureFactor`（贴图乘因子）与 `FixedValue`（忽略贴图直接使用固定值） |
| `metallic` / `metallicMode` | 金属度因子 `[0, 1]`（默认 `0.0`）；支持 `TextureFactor` 与 `FixedValue` |
| `alphaMode` / `alphaCutoff` / `baseAlpha` | `Opaque` / `Mask`（丢弃 `< alphaCutoff` 片元，`alphaCutoff` 有限非负、默认 `0.5`）/ `Blend`（关闭深度写，直通混合）；`baseAlpha` 位于 `[0, 1]`（默认 `1.0`） |
| `doubleSided` | 是否禁用背面剔除并自动翻转受光面法线（默认 `false`；镜像负缩放物体自动切换正面绕序） |
| `emissiveFactor` / `emissiveTexture` | 线性自发光因子（`[0, 1]`）与可选 `Srgb` 自发光贴图 |

---

## 光照与阴影系统

### 光源参数（`lighting.h`）

- **`Lighting`**：包含共享世界空间方向光（`direction` 有限非零、`color` `[0,1]`、`intensity >= 0`、`ambient` `[0,1]`）与最多 `MAX_LOCAL_LIGHTS = 16` 盏局部光源 `localLights`。
- **`LocalLight`**：支持 `Point` 与 `Spot`（两类均要求 `direction` 有限非零且 `range > 0`），按 glTF `KHR_lights_punctual` 平滑窗口距离衰减与聚光内外锥角（`0 <= innerConeAngle <= outerConeAngle < π/2`）`smoothstep` 衰减计算；支持独立的 `castShadow` 开关。

### 阴影帧参数与硬约束（`shadow.h`）

`ShadowSettings`（`Render` 层不直接负责序列化，由调用方按帧通过 `FrameInput::shadow` 注入；`Scene` 层支持随 JSON `1.5` 持久化）主要字段与硬约束：
- **方向光 CSM**：`cascadeCount` 位于 `[1, MAX_SHADOW_CASCADES]`（`4`）；`resolution` 须为 `[512, 4096]` 范围内的 2 的幂次；`maxDistance > 0`；`cascadeSplitLambda` 位于 `[0, 1]`；`cascadeBlendRatio` 位于 `[0, 0.5]`；`depthBias >= 0`、`normalBias >= 0`；支持单级固定范围（`fitToBounds = false`）或包围盒自适应（`fitToBounds = true`）。
- **聚光灯阴影**：每帧最多 `MAX_SPOT_SHADOWS = 4` 盏可分配阴影层的聚光灯（超出上限的投影聚光灯仅参与照亮而静默不投阴影）；`spotShadowResolution` 须为 `[256, 2048]` 范围内的 2 的幂次；独立持有 `spotShadowDepthBias` 与 `spotShadowNormalBias`（均须有限非负）。

纯 CPU 阴影矩阵构造器：

| 函数 | 用途 |
|---|---|
| `makeShadowFrame(settings, direction)` | 根据固定 `center` / `halfExtent` / `nearPlane` / `farPlane` 构造单级正交阴影投影 |
| `makeShadowFrameForBounds(settings, direction, casterBounds)` | 按投射物世界包围盒自适应拟合范围并执行纹素网格对齐防抖 |
| `makeCascadedShadowFrame(settings, direction, camera, near, far, casterBounds)` | 按相机视锥执行 PSSM 对数-线性切分、包围球包裹与纹素对齐，生成 1–4 级 `cascadeViewProjections` 与 `cascadeSplits`。当 `near >= maxDistance` 时返回 `std::nullopt`，聚光灯阴影独立生效 |
| `makeSpotShadowViewProjection(light)` | 为启用的投影聚光灯（需满足正强度、非零外锥角与 `range > 0.05`）构造透视光源矩阵 |

采样与平滑使用 **3×3 亚像素 Tent PCF** 过滤、级联交界混合以及 90%–100% 远距平滑淡出。

---

## 离屏视口与多阶段管线

`drawFrame(input, clearColor, recordUi)` 用于直接向交换链绘制无阴影基础帧（不支持方向光/聚光阴影、`DisplaySettings` 后处理、`debugLines` 与 `outlineDraws`；启用 `iblEnabled` 时仍须先调用 `prepareIblResources`）；**`drawSceneTarget(output, input, clearColor, recordUi)`** 则是编辑器与完整视口管线的核心入口，按固定顺序执行以下阶段：

```text
[1] 可选阴影深度 Pass ──► 方向光 CSM + 最多 4 盏聚光灯阴影
         │
         ▼
[2] 线性 HDR 主场景 (RGBA16F + 深度)
    ├── Opaque / Mask 绘制项（按材质双面与线框状态动态配置）
    ├── 可选环境天空盒 (LESS_OR_EQUAL；已准备 IBL 环境贴图时渲染，否则透明并在 Display Pass 回退 clearColor)
    ├── Blend 半透明绘制项（写入预乘线性颜色与覆盖 alpha）
    └── 可选 3D 调试辅助线 (debugLines)
         │
         ▼
[3] 可选 SSAO + 双边模糊 ──► 由深度重建视图位置与法线，16 样本半球核
         │
         ▼
[4] 可选 5 级 HDR Bloom ──► Karis 防闪烁提取 → 13-tap 降采样 → 9-tap 升采样
         │
         ▼
[5] 全屏 Display Pass ──► 合成 SSAO 与 Bloom → 还原半透明非预乘色 → 曝光([-8, +8] EV) → 色调映射 → sRGB 编码 → LDR (RGBA8)
         │
         ▼
[6] 可选 LDR FXAA ──► 固定质量抗锯齿输出到独立 RGBA8 图像
         │
         ▼
[7] 可选选中轮廓合成 ──► 物体掩码绘制 + 屏幕空间圆形核膨胀描边（位于色调映射之后，保持锐利）
         │
         ▼
[8] 交换链 UI 合成 ──► ImGui 采样 sceneImage(output) 并与界面一起提交呈现
```

### 帧输入、合批实例化、阴影裁剪与显示设置

- **统一实例 SSBO 与连续多实例合批**：渲染内部通过 `set = 0, binding = 6` 只读实例 SSBO（128 字节 `std430` 对齐逐物体数据，初始 256 项并按需扩容，占用计入 `GpuMemoryStats::uniformAndMiscBytes`）配合 `gl_InstanceIndex` 统一绘制主场景、选中轮廓、阴影与缩略图。提交录制前对主场景不透明/Mask 项与阴影项按状态稳定排序并消除冗余绑定，将连续同状态且实例偏移相邻的绘制合并为单次多实例 `vkCmdDrawIndexed`；`Blend` 半透明项按从远到近的深度顺序提交（仅合并相邻同状态项）。
- **阴影逐层视锥裁剪**：录制方向光每个级联与每盏聚光灯阴影层时，分别以该层对应的 `viewProjection` 构造 `Math::Frustum` 并用 `Mesh` 局部 `Math::Aabb` 派生的世界包围盒剔除视锥外投射物（不可用或非有限时保守保留）。
- **`DebugLine`**（`frame_input.h`）：`start`、`end`、`color`（有限且各分量 `>= 0` 的线性 RGB，允许 HDR `> 1`）、`alpha`。
- **`FrameInput`**（`frame_input.h`）：包含 `extent`、`camera`、借用的 `draws` / `shadowDraws` / `debugLines` / `outlineDraws` `std::span`、`lighting`、可选 `shadow`、`display`、`iblEnabled`、`outlineColor`（sRGB RGBA）、`spotShadowResolution`、`spotShadowDepthBias`、`spotShadowNormalBias` 以及 `wireframe`。
- **`DisplaySettings`**（`display.h`）：`toneMapping`（`Off` / `Reinhard` / `AcesFilmic`）、`exposureEv`（`[-8, +8]`）、`skyboxEnabled`、`bloomEnabled`、`bloomThreshold`（`>= 0`）、`bloomIntensity`（`[0, 4]`）、`ssaoEnabled`、`ssaoRadius`（`[0.05, 5]`）、`ssaoBias`（`[0, 0.5]`）、`ssaoIntensity`（`[0, 4]`）。
- **`ViewportStats` 与 `ViewportPassTimings`**（`renderer.h`）：由 `lastViewportStats()` 非等待读取最近一次已完成视口帧统计样本，包含 `hasCompletedSample`、`gpuTimestampAvailable`、`gpuTimeMs`、`passTimings`（覆盖 `directionalShadowMs`、`spotShadowMs`、`sceneMainMs`、`outlineMs`、`ssaoMs`、`bloomMs`、`displayMs`、`fxaaMs` 共 8 个离屏 Pass；未执行或队列不支持时间戳时为 `std::nullopt`）、实例计数 `sceneDrawCount` / `shadowDrawCount` 以及实际录制的 `vkCmdDrawIndexed` 批次数 `sceneDrawCallCount` / `shadowDrawCallCount`。
- **`GpuMemoryStats` 与 `memoryStats()`**（`renderer.h`）：由 `Renderer::memoryStats()` 实时汇总当前存活 GPU 资源的实际分配字节数与对象计数（`meshBytes`/`meshCount`、`textureBytes`/`textureCount`、`renderTargetBytes`、`uniformAndMiscBytes` 及四类之和 `totalAllocatedBytes`），支持 `VK_EXT_memory_budget` 时同步返回 `deviceUsageBytes` 与 `deviceBudgetBytes`。
- **`CapturedViewportImage`**（`renderer.h`）：由 `captureLastSceneViewport()` 同步等待并回读最近一次成功提交的离屏视口最终 `RGBA8` 图像（`extent` + `rgba8`），无输出时返回 `std::nullopt`。

### 辅助接口与 IBL 预计算

- **`sceneImage(output)`**：返回当前帧槽离屏视口图像供 ImGui 采样的纹理标识；若 `output` 无效、过期、跨设备或不匹配当前帧槽，抛出 `Error::Exception(RENDER)`。
- **`renderThumbnail(resources, input, clearColor, extent)`**：在独立离屏目标上同步渲染 LDR 缩略图（默认 `128×128`，仅启用主场景 + Display Pass，内部强制关闭方向光与聚光灯阴影、IBL、天空盒、Bloom、SSAO、FXAA、选中轮廓与调试线），结果由调用方 `GpuResources` 持有。
- **`registerUiTexture` / `unregisterUiTexture`**：注册/注销供 ImGui 采样的二维 `Texture`；交换链重建后标识保持有效，注销后在途帧仍安全保留至关联 Fence 完成。
- **`buildIblFromEquirectangular(resources, equirectHdr)`**：在一次同步提交中将线性 `RGBA16F` 2D HDRI 转换为 `32×32` 单级漫反射辐照度 Cubemap 与 `128×128` 8 级预过滤镜面 Cubemap，存入指定 `GpuResources`。

---

## ImGui 集成与帧调用时序

`Integration::ImGuiRenderer` 基于固定版本 `v1.91.9b-docking`（启用 Docking 与键盘导航，单操作系统窗口）接入渲染器与 GLFW 后端：

1. **字体与 DPI 缩放**：优先从 `<cwd>/assets/fonts/NotoSansSC-Regular.otf` 加载字体（覆盖英文与常用简体中文，缺失时记告警回退内置默认字体）。每帧在 `beginUiFrame()` 中检测显示器 `contentScale` 与像素密度变化，变化时自动重建字体图集并按比例缩放界面样式。可通过 `Renderer::setUiStyleCallback()` 注册基础主题回调（每次主题应用前重置基础 `ImGuiStyle` 后再执行统一 DPI 缩放）。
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
