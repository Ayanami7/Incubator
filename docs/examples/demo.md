# Demo 静态场景展示

`examples/demo/` 是 `IncubatorRuntime` 与 [IncubatorAppCommon](../app/common.md) 的最小展示消费者（构建目标为 `demo`，输出 `demo.exe`），用于在无复杂面板工作流下演示静态场景加载、轨道观察与基础阴影光照控制。正式场景编辑工具见 [Editor](../app/editor.md)。

---

## 构建与运行

按 [开发工作流](../../WORKFLOW.md) 编译 `all` 或单独构建 `demo` 后，可从仓库根目录启动，程序自动将工作目录切换到可执行文件所在目录：

```powershell
./build/debug/bin/demo.exe
```

- 启动时从工作目录 `<cwd>/incubator.json` 读取窗口配置与 `startupScene`（默认 `assets/scenes/shadows.json`，详见 [common.md](../app/common.md#启动配置)）。
- 配置、场景文件或模型加载失败时，由边界统一记录日志并结束会话（退出码非零）。

---

## 交互与控件

Demo 启动后通过 `Showcase` 全屏呈现单个 `Scene` 视口与精简浮动面板 `Demo controls`，**不持久化停靠布局**（`ImGui::GetIO().IniFilename = nullptr`），也不会读写 Editor 的布局文件：

| 操作 / 控件 | 行为 |
|---|---|
| **右键拖动 / 中键拖动 / 滚轮** | 驱动 `OrbitCamera` 执行轨道旋转、视口平面平移与缩放；失焦或最小化时自动取消悬空手势 |
| **Reset camera** | 恢复启动场景的初始相机位姿、透视参数与轨道状态 |
| **Lighting**（折叠面板） | 调用 `App::lightingControls(app.scene())`（内部通过 `App::lightingWidget`）实时调节方向光 Yaw/Pitch、线性颜色、强度与环境系数 |
| **Shadows** | 开关本会话阴影预览（Demo 默认开启） |
| **Shadow bias**（折叠面板） | 调整阴影接收深度偏移（沿用 `AppSession` 默认预设 `0.003`，范围 `[0, 0.01]`） |

> 所有参数调整均直接作用在当前会话的内存场景与 `ShadowSettings` 上并参与本帧提取，不会写回磁盘上的场景文件。

---

## 实现结构与生命周期

- **`DemoApp`**（`examples/demo/demo_app.h / .cpp`）：薄包装 [AppSession](../app/common.md#appsession-会话与主循环)，对外提供 `run()`、`sceneViewport()`、`shadowSettings()` 等会话访问接口，阴影接收深度偏移继承 `AppSession` 默认值 `0.003`。
- **`Showcase`**（`examples/demo/showcase.h`）：通过 `makeCallbacks(startupScene)` 接入 `AppSession`：
  1. `initialize`：构造会话独占的 `Model::ModelManager`，调用 `Scene::readScene` 与 `Scene::rebuildScene` 加载展示场景并同步 `OrbitCamera`。
  2. `layout` / `ui` / `input`：每帧全屏布局场景视口，消费经 `UiInputAdapter` 过滤后的输入更新相机并绘制 `Demo controls` 面板。
  3. 退出清理：随着 `SessionCallbacks` 回调释放，`Showcase` 持有的 `ModelManager` 在 `AppSession` 销毁 `Renderer` 之前析构；在途 GPU 对象由帧槽 Fence 保护。
- **验证入口**：`test/examples/demo/demo_test.cpp`（CTest 目标 `demo_test`，标签 `gpu;demo`）验证默认场景启动、相机/光照/阴影控件、最小化尺寸恢复与布局文件隔离。
