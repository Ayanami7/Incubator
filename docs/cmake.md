# CMake 构建结构

本文说明 Incubator 的 CMake 目录组织、库与可执行目标划分、资产/Shader 部署规则以及测试注册约定。

## 全局约定

| 约定项 | 值 / 说明 |
|---|---|
| CMake 最低版本 | 3.22 |
| C++ 标准 | C++20（`CMAKE_CXX_STANDARD 20`） |
| 链接方式 | 静态库为主（`BUILD_SHARED_LIBS OFF`） |
| 构建输出目录 | Ninja 单配置预设 `debug` 和 `release` 分别使用 `build/debug/` 和 `build/release/`，下文以 `<build>` 代表当前配置的构建目录 |
| 编码环境 | 配置与构建统一使用 UTF-8 代码页（`chcp 65001`），MSVC 目标集中开启 `/utf-8` |

多配置生成器将应用运行目录设为 `<构建树>/<配置>/bin/`。下文命令与测试路径以 Ninja 预设为准。

> 配置、编译命令及 Ninja `/showIncludes` 代码页异常排查详见 [开发工作流](../WORKFLOW.md#2-配置与构建命令)。

---

## 目录结构

```text
Incubator/
├── CMakeLists.txt              # 根入口：全局标准、子目录顺序与 enable_testing()
├── CMakePresets.json           # debug 与 release 的配置、构建及测试预设
├── incubator.json              # 默认启动配置，构建时单向部署至 <build>/bin/
├── cmake/
│   ├── assets.cmake            # 生产模型、场景、IBL、字体与启动配置部署规则
│   └── shaders.cmake           # 生产 SPIR-V 1.6 Shader 编译规则
├── 3rdparty/CMakeLists.txt     # 第三方静态/头文件依赖注册
├── src/runtime/CMakeLists.txt  # 核心静态库 IncubatorRuntime（收集 6 个逻辑模块）
├── app/
│   ├── common/CMakeLists.txt   # 公共会话底座 IncubatorAppCommon
│   └── editor/CMakeLists.txt   # 编辑器支持库 IncubatorEditorSupport 与正式目标 Incubator
├── examples/demo/CMakeLists.txt# 最小展示程序 demo
└── test/                       # 按 Runtime / Common / Editor / Demo 分组的测试目标
```

根 `CMakeLists.txt` 按 `3rdparty` → `cmake/shaders.cmake` & `cmake/assets.cmake` → `src` → `app` → `test` → `examples` 顺序加载。

---

## 库与应用目标

| 目标 | 类型 | IDE 分组 | 职责与核心链接关系 |
|---|---|---|---|
| `IncubatorRuntime` | 静态库 | `Engine` | 收集 `core`、`ecs`、`platform`、`resource`、`model`、`scene`、`game`、`render` 八个逻辑模块；`PUBLIC` 链接 `spdlog`、`fmt`、`glfw`、`glm`、`utf8cpp`，`PRIVATE` 链接 `imgui`、`stb_image`、`assimp`、`IncubatorLua`、`vulkan`（Windows）及 Assimp 附带的 RapidJSON 头路径 |
| `IncubatorAppCommon` | 静态库 | `app/common` | 编译 `AppSession`、启动配置（`startup_config.cpp`）、轨道相机、视口输入与光照控件；`PUBLIC` 链接 `IncubatorRuntime`、`imgui`，`PRIVATE` 包含 RapidJSON |
| `IncubatorEditorSupport` | 静态库 | `app/editor` | 编译除 `main.cpp` 外的全部编辑器实现（控制器、操作、场景面板、主题、Gizmo、缩略图缓存、截屏等），供 `Incubator` 与编辑器测试共用；`PUBLIC` 链接 `IncubatorAppCommon`，`PRIVATE` 链接 `comdlg32` |
| `Incubator` | 可执行文件 | `app/editor` | 正式场景编辑工具（`app/editor/main.cpp`），链接 `IncubatorEditorSupport`，依赖 `incubator_assets` 和 `editor_resources` |
| `demo` | 可执行文件 | `examples/demo` | 最小展示应用（`examples/demo/main.cpp`、`demo_app.cpp`），链接 `IncubatorAppCommon`，依赖 `incubator_assets` |

### 正式应用目标（app/editor）

`Incubator` 与 `demo` 均组合 `IncubatorAppCommon` 的 `AppSession`（`Incubator` 额外经由 `IncubatorEditorSupport` 复用公共编辑与面板实现），可执行文件与运行资源统一部署至 `<build>/bin/`：

```powershell
# 在已初始化的 MSVC 环境中，从仓库根目录配置并构建两个应用。
cmake --preset debug
cmake --build --preset debug --target Incubator demo

# 启动其中一个程序。
./build/debug/bin/Incubator.exe
./build/debug/bin/demo.exe
```

- 两个应用进入 `main` 后将工作目录切换到可执行文件所在目录（`INCUBATOR_RUN_DIR` 指定部署位置），资产与默认配置按 `<cwd>/assets/` 和 `<cwd>/incubator.json` 解析。
- **配置隔离**：`Incubator` 的窗口停靠布局、最近场景与可选默认项目根目录保存在用户配置目录 `%LOCALAPPDATA%/Incubator/{layout.ini,recent.txt,projects_root.txt}`（测试传入隔离目录），用户 Studio 默认副本位于 `<默认项目根目录>/Studio/`（未配置 `projects_root.txt` 时回退至系统文档目录 `Documents/Incubator/Studio/`）；`demo` 只读加载内置模板 `assets/templates/studio/`，不读取也不持久化任何用户配置或项目副本。
- **编辑器资源**：`Incubator` 依赖独立的 `editor_resources` 目标，将应用图标、来源说明与唯一 LuaLS 声明源 `docs/scripting/incubator.lua` 部署到 `<cwd>/editor_resources/`。窗口和 About 对话框共用这份图标。About 的版本取自 CMake 项目版本。`incubator.lua` 仅在用户主动触发 `Tools → Generate Lua API Definitions` 时复制到项目 `.incubator/scripting/incubator.lua`。

---

## 资产与 Shader 部署目标

仓库 `assets/` 下列入部署清单的普通文件通过 `add_custom_command` + `copy_if_different` 单向增量复制到当前配置的运行目录，运行时修改或保存文件不会回写仓库源文件。

| 目标 | 定义位置 | 输出目录 / 产物 | 说明 |
|---|---|---|---|
| `incubator_shaders` | `cmake/shaders.cmake` | `<build>/bin/assets/shaders/*.spv` | 使用内置 `glslangValidator.exe` 将主场景、阴影、显示、后处理、天空盒、IBL、调试线与轮廓等 Shader 编译为 Vulkan 1.3 / SPIR-V 1.6 |
| `incubator_studio_template` | `cmake/assets.cmake` | `<build>/bin/assets/templates/studio/` | 部署内置 CC0 Studio 模板：`scenes/studio.json`、`scifi_helmet/`（glTF/bin/PNG）、`pedestal.{obj,mtl}`、`backdrop.{obj,mtl}` 与来源授权说明 |
| `incubator_ibl` | `cmake/assets.cmake` | `<build>/bin/assets/ibl/` | 复制内置棚拍 IBL（`studio_irradiance.ktx`、`studio_prefiltered.ktx`、`studio_brdf_lut.ktx`）与来源说明 |
| `incubator_config` | `cmake/assets.cmake` | `<build>/bin/incubator.json` | 复制仓库根目录的默认启动配置（`startupScene` 指向内置 Studio 模板） |
| `runtime_ui_fonts` | `cmake/assets.cmake` | `<build>/bin/assets/fonts/` | 复制 Noto Sans SC、Lucide 字体及各自许可 |
| `incubator_primitives` | `cmake/assets.cmake` | `<build>/bin/assets/primitives/` | 复制 5 个单位尺寸 PBR 基础几何体 `.glb`（`cube`/`sphere`/`plane`/`cylinder`/`torus`）及 `SOURCE.md`，供 Editor 按需幂等复制到当前项目 |
| `editor_resources` | `app/editor/CMakeLists.txt` | `<build>/bin/editor_resources/` | 部署 Editor 窗口图标、来源说明与 `incubator.lua` LuaLS 类型声明 |
| `incubator_assets` | `cmake/assets.cmake` | 聚合目标 | 汇聚 Shader、内置 Studio 模板、IBL、启动配置、界面字体与基础几何体部署，供 `Incubator`、`demo` 与相关集成测试统一依赖 |
| `test_fixtures` | `test/fixtures/CMakeLists.txt` | `<build>/test-fixtures/` | 部署测试专用场景（`scenes/`：`serialization.json`、`invalid-camera.json`）与资产（`assets/`：字体、IBL、四个技术测试场景、最小模型、阴影投射/接收模型、精确纹理及展示模型副本） |
| `test_shaders` | `test/fixtures/CMakeLists.txt` | `<build>/test-fixtures/assets/shaders/` | 将 `incubator_shaders` 编译出的全部生产 SPIR-V 复制到独立测试资产根 |

---

## 测试目标（`test/` 下）

`src/runtime/ecs/` 是 C++20 纯头文件模块，通过 `ECS_HEADERS` 登记到 `IncubatorRuntime`。模块仅依赖标准库。实体、组件、Registry 和 View 测试位于 `test/runtime/ecs/`，共用 `runtime_core_cpu_test`。在配置好的 Debug 环境中运行 ECS 专项测试：

```powershell
cmake --build --preset debug --target runtime_core_cpu_test
ctest --preset debug --parallel 1 -R "^Ecs"
```

`test/` 按被测层级与运行依赖划分测试可执行目标：GoogleTest 目标通过 `gtest_discover_tests()` 逐用例注册到 CTest，另有独立的跨进程重启验证程序。共享截图、GPU 回读与程序化几何辅助代码位于 `test/support/`，精确夹具位于 `test/fixtures/`。

| 目标 | 所属目录 / IDE 分组 | 链接库 | CTest 工作目录 | CTest 属性与标签 | 覆盖范围 |
|---|---|---|---|---|---|
| `runtime_core_cpu_test` | `UnitTest/runtime` | `IncubatorRuntime` | `<build>/test/runtime/` | `cpu;runtime;core;platform` | Core、ECS 与 Platform 纯 CPU 测试（零 Assimp/Vulkan/窗口包含） |
| `runtime_asset_cpu_test` | `UnitTest/runtime` | `IncubatorRuntime`, `assimp` | `<build>/test/runtime/` | `cpu;runtime;resource;model` | AssetSource、ResourceRegistry/Manager、Loader、Importer、ModelResource |
| `runtime_scene_cpu_test` | `UnitTest/runtime` | `IncubatorRuntime`, `vulkan` | `<build>/test/runtime/` | `cpu;runtime;scene;render` | GameSession、Frustum、Transform、Camera、Scene（含 Registry 存储与快照恢复）、SceneFile（含 v1.5）/Frame 与渲染输入校验 |
| `window_test` | `UnitTest/runtime` | `IncubatorRuntime` | `<build>/test/runtime/` | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `window;runtime;platform` | 原生 GLFW 窗口生命周期与输入回调 |
| `vulkan_review_test` | `UnitTest/runtime` | `IncubatorRuntime`, `vulkan`, `imgui` | `<build>/test-fixtures/` | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `gpu;runtime;render` | Vulkan 生命周期、着色、阴影、IBL 与后处理像素数值验证 |
| `model_preparation_test` | `UnitTest/runtime` | `IncubatorRuntime`, `vulkan`, `imgui` | `<build>/` | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `gpu;runtime;model;scene` | 真实模型 GPU 准备生命周期、Scene 恢复后的共享资源、拾取与帧提取集成 |
| `imgui_integration_test` | `UnitTest/runtime` | `IncubatorRuntime`, `vulkan`, `imgui` | `<build>/test-fixtures/` | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `gpu;runtime;render;ui` | ImGui 集成、DPI 缩放与字体重建 |
| `app_common_cpu_test` | `UnitTest/app/common` | `IncubatorAppCommon` | `<build>/` | `cpu;common` | 轨道相机、启动配置与命令行解析、UI 输入与光照控件纯 CPU 测试 |
| `app_common_test` | `UnitTest/app/common` | `IncubatorAppCommon`, `vulkan` | `<build>/` | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `gpu;common` | `AppSession` 会话、双资产根隔离与直接交换链路径验证 |
| `editor_cpu_test` | `UnitTest/app/editor` | `IncubatorEditorSupport` | `<build>/` | `cpu;editor` | 编辑器操作、历史栈、控制器、Gizmo、选框、用户配置与 Studio 恢复纯 CPU 测试 |
| `editor_test` | `UnitTest/app/editor` | `IncubatorEditorSupport`, `vulkan` | `<build>/` | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `gpu;editor` | 编辑器工作区、交互手势、渲染设置持久化、Studio 副本恢复与渲染接线集成测试 |
| `editor_showcase_test` | `UnitTest/app/editor` | `IncubatorEditorSupport`, `vulkan` | `<build>/` | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `gpu;editor;showcase` | 展示场景端到端对照与截图回归（可用 `-LE showcase` 跳过） |
| `editor_scene_restart` | `UnitTest/app/editor` | `IncubatorEditorSupport`, `vulkan` | `<build>/`（在隔离临时目录执行） | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `gpu;editor` | 由 `run_scene_restart.cmake` 驱动跨进程场景、层级与 Play 恢复测试，另附跨配置 Studio CLI 校验模式 |
| `demo_test` | `UnitTest/examples/demo` | `IncubatorAppCommon`, `vulkan` | `<build>/` | `RUN_SERIAL TRUE`, `TIMEOUT 120`, `gpu;demo` | 最小 Demo 启动、内置 Studio 只读加载、缺失模板报错、相机/光照/阴影控制与尺寸恢复 |

> **测试入口与隔离要点**：
> - TestMate 通过 `build/debug/test/{runtime,app/editor,app/common,examples/demo}/*_test.exe` 模式发现测试程序，工作目录为 `build/debug/`（不匹配独立重启程序 `editor_scene_restart.exe`）。
> - 依赖部署资产的测试通过 `TEST_APP_DIR` 定位当前配置的 `bin/`，测试临时副本和截图留在测试工作目录或 `<build>/review/`。
> - `VulkanReviewTest` 与 `ImGuiIntegrationTest` 通过编译期宏 `RUNTIME_TEST_ASSET_DIR` 切换到 `<build>/test-fixtures/` 并在结束时恢复原目录；需要修改资产的集成测试均在独立临时副本目录执行，确保不污染生产部署资产或共享夹具。

### Vulkan 隐式图层隔离

Debug 测试预设将 `VK_IMPLICIT_LAYER_PATH` 指向 CMake 配置时创建的空目录 `build/debug/test/empty-implicit-layers`，避免系统注册的覆盖层、捕获工具或失效清单干扰回归。驱动提供的隐式图层也会被排除。显式的 Khronos Validation Layer 仍按测试要求加载。Editor 和 Demo 正常启动时沿用系统环境。

TestMate 不读取 CTest 预设，且本地 `.vscode/settings.json` 不入库。将 `testMate.cpp.test.executables` 替换为以下配置片段，保留原有工作目录、并发和超时设置。

```json
"testMate.cpp.test.advancedExecutables": [
    {
        "pattern": "build/debug/test/{runtime,app/editor,app/common,examples/demo}/*_test.exe",
        "env": {
            "VK_IMPLICIT_LAYER_PATH": "${workspaceFolder}/build/debug/test/empty-implicit-layers"
        }
    }
]
```

---

## 第三方依赖约定（`3rdparty/`）

- 注册新第三方库时，在 `3rdparty/CMakeLists.txt` 中统一使用 `if(NOT TARGET ...)` 防止重复定义，并通过 `FOLDER` 属性归入 `3rdparty/<name>`。
- **Assimp（`3rdparty/assimp/`）**：内置固定 **v6.0.3** 源码（其上游脚本内部版本自报 6.0.2），启用 glTF / OBJ 导入与自带 `zlibstatic`，关闭导出器、Draco、工具、示例、上游测试、文档与安装，使用动态 CRT（Debug `/MDd`、Release `/MD`），由 `IncubatorRuntime` 私有链接。具体裁剪范围与来源校验见 [Assimp 来源说明](../3rdparty/assimp/SOURCE.md)。
- **Lua 5.5.1（`3rdparty/lua-5.5.1/`）**：内置官方 **5.5.1** 源码，通过 `IncubatorLua` C 静态库（排除 `lua.c`/`luac.c`）由 `IncubatorRuntime` 私有链接；公开头不暴露 Lua 依赖，配置与构建不访问网络。详见 [Lua 来源说明](../3rdparty/lua-5.5.1/SOURCE.md)。
- **GLFW（`3rdparty/glfw/`）**：内置固定 **v3.3.8** 源码并静态链接。`3rdparty/CMakeLists.txt` 默认启用 `INCUBATOR_GLFW_DISABLE_WIN32_JOYSTICKS=ON`，在 `win32_init.c` 与 `win32_window.c` 中跳过 Win32 DirectInput/XInput 枚举与 HID 设备变更通知，避免无手柄需求的编辑器/展示程序被系统异常 USB/音频线控 HID 驱动阻塞建窗；未来如需手柄支持可在 CMake 中将其关闭并改用非阻塞枚举方案。

---

## 扩展新模块的约定

1. 在 `src/runtime/` 对应逻辑模块目录下创建头文件与源文件。
2. 在 `src/runtime/CMakeLists.txt` 将新文件加入对应模块的 `*_HEADERS` / `*_SOURCES` 列表，沿用单静态库 `IncubatorRuntime` 组织。
3. 纯 CPU 测试加入 `test/runtime/CMakeLists.txt` 对应子域目标（`runtime_core_cpu_test`、`runtime_asset_cpu_test` 或 `runtime_scene_cpu_test`）；确需独立窗口或 GPU 上下文的测试再声明独立目标并配置 `RUN_SERIAL TRUE` 与 `TIMEOUT`。
4. 测试与示例通过链接库目标消费引擎能力，避免直接重复编译 `src/runtime/` 源码。
