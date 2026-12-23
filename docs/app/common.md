# AppCommon 公共应用底座

`app/common/` 编译为静态库 `IncubatorAppCommon`，为 [Editor](./editor.md) 与 [Demo](../examples/demo.md) 提供共用的单窗口主循环会话、启动配置解析、视口像素换算、UI 输入协调、轨道相机以及共享灯光控件。

---

## 模块组成

| 头文件（`app/common/`） | 核心类型 / 接口 | 职责 |
|---|---|---|
| `app_session.h` | `AppSession`、`SessionCallbacks`、`FrameTime` | 持有 Window、Renderer、FileIO、AssetSource、Scene 并驱动主循环 |
| `session_options.h` | `SessionOptions` | 窗口初始尺寸、默认 `clearColor`、Validation 模式与生产 Shader / 默认 IBL 路径 |
| `startup_config.h` | `StartupConfig`、`EditorLaunchTarget`、`decodeStartupConfig`、`readStartupConfig`、`parseEditorLaunchArgs` | 解析 cwd 下的 `incubator.json` 启动配置与 `--project`/`--scene` 启动参数 |
| `validation_mode.h` | `VALIDATION_MODE` | 编译期选择 Vulkan Validation 策略（Debug `Optional` / Release `Disabled`） |
| `viewport.h` | `viewportExtent` | 将视口逻辑尺寸按双轴 framebuffer 比例换算为像素尺寸 |
| `viewport_input.h` | `UiInput`、`ViewportRegion`、`viewportInput` | 零 ImGui 依赖的视口输入数据结构与坐标映射 |
| `ui_input.h` | `UiInputAdapter` | 从 ImGui 读取已消费输入批次并管理失焦取消/中性帧恢复 |
| `orbit_camera.h` | `OrbitCamera` | 右键旋转、中键平移、滚轮缩放与包围盒聚焦状态机 |
| `lighting_controls.h` | `LightingControlResult`、`lightingWidget`、`lightingControls` | 共用方向光 Yaw/Pitch、颜色、强度与环境系数面板控件（`active` 用于上层属性事务判定） |

---

## AppSession 会话与主循环

`AppSession` 封装了一个单窗口、主线程同步驱动的完整应用生命周期，并独占 `ResourceManager` 的 `AssetSource` 绑定与 `SHADER` / `TEXTURE` / `MODEL` Loader 路由。

### 生命周期与资源拥有顺序

- **启动准备**：按 `FileIO` → 引擎只读 `AssetSource`（`engineAssetRoot`，注册 `SHADER` 与 `ENGINE_TEXTURE` Loader）与项目可写/项目级 `AssetSource`（`projectAssetRoot`，注册 `TEXTURE` 与 `MODEL` Loader 并绑定到 `ResourceManager`）→ `Window` → `Renderer`（准备默认主场景与显示 Shader）→ 默认空 `Scene`（初始化 `Scene::defaultSceneShadows()`，`enabled = true`、`depthBias = 0.003f`）顺序构造。
- **每轮主循环顺序**：
  ```text
  Window::beginInputFrame() → Window::pollEvents()
        │
        ├──[窗口关闭请求]──► Callbacks::closeRequested()（可调用 setShouldClose(false) 拦截）
        │
        └──[未退出]──► Callbacks::beginFrame() → Callbacks::update(FrameTime)
                │
                └──[Renderer::beginUiFrame() 返回有效 extent]
                        ├── Callbacks::layout()           （确定视口图像区域与像素尺寸）
                        ├── Callbacks::cancelInteraction() / Callbacks::input()（失焦、零视口或切换场景首帧跳过 input）
                        ├── GameSession::tick()          （仅运行会话的有效输入帧）
                        ├── Callbacks::ui()               （绘制面板并提交编辑）
                        ├── Scene::extractSceneFrame()    （结合 debugLines 与选中集合）
                        ├── ImGuiRenderer::endFrame()
                        └── Renderer::drawSceneTarget() / drawFrame()
  ```
- **退出清理顺序**：先释放所有 `SessionCallbacks` 回调（使应用层的 `ModelManager` 与外部资产先销毁），再依次执行注册的 `gpuCleanup`、释放 `Scene`、调用 `ResourceManager::reset()` 清除 Loader 并解绑 `AssetSource`、释放自定义 IBL 资源组，最后按逆序销毁 `Renderer`、`Window`、`AssetSource` 与 `FileIO`。

### 当帧场景选择

可选的 `beginFrame` 回调在一轮事件处理后、`update` 之前处理启动和停止请求，返回本帧借用的 [GameSession](../runtime/game.md) 指针。缺省或返回空指针时沿用原场景。会话由调用方持有，布局、输入或 UI 中发出的切换请求留到下一帧处理。应用回调不应再次调用 `tick`。Editor 在帧边界处理 Stop，丢弃副本后沿用编辑场景。Demo 不提供该回调，始终使用自己的观察相机和只读模板工作流。

运行时 `scene()`、`clearColor()` 和原有设置访问器仍指向编辑数据。视口使用运行副本的 FXAA、环境、相机、阴影与背景色，跳过选中描边、调试线和线框预览。`sceneDrawList()` 在运行时返回空，避免绘制编辑叠加层。窗口失焦、最小化或视口无有效尺寸时暂停运行，恢复显示后须显式继续。

### AppSession 核心公开接口

| 类别 | 接口 |
|---|---|
| **运行与关闭** | `run(app, callbacks)`、`requestExit()`、`isOpen()`、`requireOpen()` |
| **子系统与场景访问** | `window()`、`renderer()`、`fileIO()`、`engineAssetSource()`、`assetSource()`、`scene()`、`setScene(std::unique_ptr<Scene>)` |
| **场景只读转发与调试开关** | `clearColor()`、`shadowSettings()`（转发 `scene.shadows()`）、`fxaaEnabled()`（转发 `scene.fxaaEnabled()`）、`iblEnabled()`（转发 `scene.iblEnabled()`）、`wireframeEnabled()` |
| **离屏视口与扩展回调** | `setDebugLineBuilder(...)`、`setGpuCleanup(...)`、`setSelectedEntitiesProvider(...)`、`sceneOutput()`、`drawSceneImage()`、`viewportRegion()`、`sceneExtent()`、`sceneDrawList()` |
| **状态与统计** | `lastFrameTime()`、`viewportStats()`、`gpuMemoryStats()` |

### 按需 GPU 资源准备

`AppSession` 内部按会话开关按需加载并共享管线资源（成功准备 Shader 后立即释放 CPU 侧 `ShaderResource` 持有）：
- **阴影**：首次启用方向光或聚光灯阴影时准备实心与镂空阴影 Shader（`shadowSettings()`）。
- **后处理与辅助线**：按 `fxaaEnabled()`、`DisplaySettings::bloomEnabled`、`DisplaySettings::ssaoEnabled`、`DisplaySettings::skyboxEnabled`、`debugLineBuilder` 与 `selectedEntitiesProvider` 分别按需准备对应管线。
- **IBL 与环境贴图**：启用 `iblEnabled()` 或 `skyboxEnabled` 时，按场景 `environmentPath()` 加载自定义 `.hdr` 并通过 `Renderer::buildIblFromEquirectangular` 预计算，或回退/使用内置棚拍环境（`studio_irradiance.ktx`、`studio_prefiltered.ktx`、`studio_brdf_lut.ktx`）。自定义环境读取失败时自动回退棚拍环境并对同一路径仅报错尝试一次。

---

## 启动配置

`StartupConfig`（`#include "app/common/startup_config.h"`）默认从当前工作目录读取 `incubator.json`（由 CMake `incubator_config` 目标从仓库根目录单向部署至 `build/<配置>/bin/incubator.json`）：

```json
{
  "window": {"title": "Incubator Engine", "width": 1920, "height": 1080},
  "startupScene": "assets/templates/studio/scenes/studio.json"
}
```

| 规则 | 说明 |
|---|---|
| **缺省回退** | 文件不存在或字段省略时采用默认值（`1920×1080`、`"Incubator Engine"`、`"assets/templates/studio/scenes/studio.json"`）；未知字段忽略 |
| **校验要求** | `width` / `height` 须为正的 32 位整数；`title` 与 `startupScene` 须为非空且不含 NUL 的合法 UTF-8 字符串；解析或读取失败抛出 `IO` / `CONFIG` 并终止启动 |
| **路径基准** | Editor 和 Demo 在入口将工作目录设为可执行文件所在目录。配置读取函数自身不改变工作目录，配置文件和 `startupScene` 的相对路径以工作目录为准 |

---

## 视口输入、换算与轨道相机

### 像素尺寸换算（`viewportExtent`）

```cpp
// 将 ImGui 内容逻辑宽高乘以两轴 framebuffer/window 比例后向下取整，正尺寸至少 1×1
const auto extent = App::viewportExtent(contentSize.x, contentSize.y, fbScaleX, fbScaleY);
```

场景渲染目标分配、相机投影矩阵与拾取统一使用该像素尺寸（Windows 系统 `contentScale` 由字体与样式缩放处理，不再二次乘入渲染目标尺寸）。

### UI 输入批处理与中性帧恢复（`UiInputAdapter`）

`sampleViewport()` 只在视口聚焦、窗口和视口有效、没有文本输入、弹窗或组合键时传递 WASD 持有态。按键被屏蔽后需要松开并重新按下，避免从面板切回视口时延续移动。普通键盘占用不暂停游戏时间。`UiInput::movement()` 将按键合成为世界 X、Z 意图 `(D - A, S - W)`，由 `AppSession` 随帧间隔传给运行会话。

`UiInputAdapter` 从当前帧的 ImGui 上下文读取鼠标按键边沿、光标坐标、拖拽距离平方、滚轮增量及捕获标记（`WantCaptureMouse` / `WantCaptureKeyboard`），再由 `viewportInput()` 将光标位置变换为相对场景图像左上角的逻辑坐标，并将鼠标捕获判定收窄到视口图像区域本身（面板标题栏、菜单与其他窗口不计入视口悬停）。

当发生窗口失焦、最小化、零视口尺寸或存在 `layout` 回调时刚通过 `setScene()` 切换场景的首帧，`AppSession` 调用 `UiInputAdapter::cancel()` 与 `Callbacks::cancelInteraction()` 并跳过该帧 `Callbacks::input()`：适配器丢弃后续交互输入，直到窗口重新聚焦、ImGui 待处理输入队列排空且被监听的键鼠输入均已释放后才恢复响应，确保恢复焦点时不产生跳变。

### 轨道相机

`OrbitCamera`（`#include "app/common/orbit_camera.h"`）提供视口轨道相机交互：

- **操作映射**：视口内右键拖动旋转（绕世界 `+Y` 偏航，俯仰钳制在两极内）、中键拖动沿视口平面平移（按逻辑高度与垂直 FOV 换算）、悬停滚轮指数缩放（保持正距离）。
- **手势归属**：仅当按键在视口图像区域内首次按下时启动手势；手势一旦建立可跨出视口继续拖动，直至松开（释放同批次的末段位移先应用再结束手势）或被取消。
- **聚焦（`focus`）**：根据目标包围盒八角点在当前相机朝向下计算所需观察距离（保留 10% 平面边距，点边界按 `0.01` 最小尺度），仅调整相机位置与近远裁剪面，保持相机朝向、FOV 与实体变换不变。
