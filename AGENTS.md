# 项目约束与规范

## 项目概述

Incubator 是一个开发中的三维游戏引擎。当前以 Windows、Vulkan 1.3、单窗口和主线程同步调用为基础，`IncubatorRuntime` 静态库提供资产、场景与实时渲染能力。`app/editor/` 是正式编辑工具，`examples/demo/` 是最小展示程序。

## 技术栈

- **语言**：C++20
- **构建系统**：CMake 3.22+
- **渲染后端**：Vulkan 1.3
- **测试**：GoogleTest；TestMate 用于编辑器快速反馈，CTest 用于正式复核与阶段验收

## 项目总体结构

```text
Incubator/
├── 3rdparty/           # 第三方依赖库
├── assets/             # 项目资产源文件
├── cmake/              # 构建辅助与资产部署规则
├── build/              # 构建产物、部署资产与测试输出
├── src/
│   └── runtime/        # Core、Platform、Resource、Model、Scene、Render 逻辑模块
├── examples/
│   └── demo/           # 引擎能力展示程序
├── app/
│   ├── editor/         # 场景编辑工具，目标 Incubator
│   └── common/         # 两个应用共用的会话、输入、相机与启动配置
├── test/               # 单元测试、集成测试与精确 fixture
├── docs/               # 构建、模块接口与使用说明
├── .agents/specs/      # 发展规划、当前任务与任务归档
├── ARCHITECTURE.md     # 当前架构、职责边界与所有权
├── WORKFLOW.md         # 构建、测试与提交规范
├── incubator.json      # 默认应用启动配置，构建时部署到运行目录
├── CMakePresets.json   # Ninja 配置、构建与测试预设
├── CMakeLists.txt      # 构建入口
└── README.md           # 项目说明
```

正式目录为 `app/editor/`，构建目标为 `Incubator`，输出 `Incubator.exe`，内部模块沿用 `Editor` 命名。Editor 提供工作区停靠布局、外部资产导入与热重载、场景层级与 PBR 材质编辑、视口 Gizmo 交互、Undo/Redo 与场景持久化；当前范围见[任务索引](./.agents/specs/tasks/README.md)，构建约定见 [CMake 结构](./docs/cmake.md#正式应用目标appeditor)。

## 工作约定

- 无明确要求时，不读写 `archived/` 目录下的文件。
- 构建与测试命令遵循 [WORKFLOW.md](./WORKFLOW.md)，使用 [CMakePresets.json](./CMakePresets.json) 中的小写 `debug` 预设，配置和构建统一使用 UTF-8 代码页。**开发与验收优先且默认仅使用 `debug` 版本；关闭 `release` 版本的后续常规开发、构建与测试，除非用户有明确需求。**
- 测试入口分工见 [WORKFLOW.md](./WORKFLOW.md#3-运行测试)：日常调试可用 TestMate，正式回归与验收使用 CTest（默认串行，cwd 与超时由 CMake 属性控制）。
- 仓库根目录的 `assets/` 保存引擎运行资产与内置 Studio 模板源文件，`test/fixtures/` 保存自动化测试场景与静态夹具，`app/editor/assets/` 存放资产浏览与预览代码。构建只单向部署，需入库的模板或资产变更应保存到源目录并登记部署规则；测试夹具不进入正式应用运行目录。
- Editor 和 Demo 启动时将 cwd 设为可执行文件所在目录（默认使用 `build/debug/bin/`，仅在用户明确要求 Release 时使用 `build/release/bin/`），布局与资产部署约定见 [CMake 结构](./docs/cmake.md#正式应用目标appeditor)。
- `.agents/` 下的文件不纳入 Git 跟踪；如无明确要求，不修改 `README.md`。
- 遵循**克制设计**原则：以实际需求和现有职责为依据，优先复用现有实现并保留必要校验，避免过度设计和冗余的防御性代码。
- 日志遵循[调用约定](./docs/runtime/log.md#调用约定)：记录有诊断价值的事件，错误在承担处理责任的边界记录并附带必要上下文，稳定帧和高频操作保持静默。
- 项目自有文件（C++、Shader、CMake、脚本等）的说明性注释使用简体中文，标识符、API 名称、标准术语与 `namespace` 等结构标记保留原文；第三方代码和自动生成文件保持原样。
- C++ 接口说明采用 Doxygen 格式，具体写法遵循[注释规范](./.agents/rules/code_style.md#注释规范)，日常修改时同步整理改动范围内的注释。
- 文件体量与测试归属遵循[文件与测试组织规范](./.agents/rules/code_style.md#文件与测试组织规范)：避免单文件持续膨胀，新主题测试应独立建文件，不要为了复用夹具而追加到无关大文件末尾。

## 文档职责

| 文档 | 内容 |
|---|---|
| [ARCHITECTURE.md](./ARCHITECTURE.md) | 当前架构、模块依赖、数据流、所有权与设计原则 |
| [当前任务](./.agents/specs/tasks/README.md) | 当前阶段的范围、子任务、验收条件与完成简记 |
| [CMake 结构](./docs/cmake.md) | 构建目标、依赖、资产部署与运行 cwd |
| [模块文档](./docs/README.md) | 公开接口、支持范围与使用方式（聚焦当前状态） |
| [WORKFLOW.md](./WORKFLOW.md)与[代码风格](./.agents/rules/code_style.md) | 构建、测试、提交及编码规范 |
| [TO_DO.md](./.agents/specs/TO_DO.md) | 长期发展路线、候选方向与技术选型（仅作参考，不代表排期） |

文档与源码存在冲突时，以当前公开接口及实现为准，并同步修正对应文档。任务完成情况以任务记录和实际验证为准。

## 推荐阅读顺序

首次接手时，按以下顺序建立上下文，随后按任务范围补读：

1. 阅读本文件、[开发工作流](./WORKFLOW.md)和[代码风格](./.agents/rules/code_style.md)，明确本机开发约束。
2. 阅读 [ARCHITECTURE.md](./ARCHITECTURE.md)，了解当前分层与所有权；涉及构建时查阅 [CMake 结构](./docs/cmake.md)。
3. 阅读[当前任务](./.agents/specs/tasks/README.md)，确定本次工作的范围和验收要求；讨论后续方向时查阅 [TO_DO.md](./.agents/specs/TO_DO.md)。
4. 阅读 [Editor 使用说明](./docs/app/editor.md)、[main.cpp](./app/editor/main.cpp)、[EditorApp](./app/editor/editor_app.h)、[EditorController](./app/editor/editing/editor_controller.h) 和 [EditorView](./app/editor/ui/editor_view.h)，串起编辑会话、工作区、帧提取与关闭；最小展示见 [Demo 使用说明](./docs/examples/demo.md)。
5. 根据任务查阅 [Resource](./docs/runtime/resource/resource.md)、[Model](./docs/runtime/model.md)、[Scene](./docs/runtime/scene.md)和 [Render](./docs/runtime/render.md)，对照对应公开头文件确认资源持有、实体状态及帧数据借用期。
6. 补读受影响的实现与测试，复用已有入口和 fixture，按修改范围执行必要验证。


