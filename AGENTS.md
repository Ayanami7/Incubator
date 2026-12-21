# 项目约束与规范

## 项目概述

Incubator 是一个开发中的三维游戏引擎。当前以 Windows、Vulkan 1.3、单窗口和主线程同步调用为基础，`IncubatorRuntime` 静态库提供资产、场景与实时渲染能力。`app/editor/` 是正式编辑工具，`examples/demo/` 是最小展示程序。

## 技术栈

- **语言**：C++20
- **构建系统**：CMake 3.22+
- **渲染后端**：Vulkan 1.3
- **测试**：GoogleTest、TestMate、CTest

## 项目总体结构

```text
Incubator/
├── 3rdparty/           # 第三方依赖库
├── assets/             # 项目资产源文件
├── cmake/              # 构建辅助与资产部署规则
├── build/              # 构建产物、部署资产与测试输出
├── src/
│   └── runtime/        # Core、ECS、Platform、Resource、Model、Scene、Render 逻辑模块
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

正式应用构建目标为 `Incubator`，输出 `Incubator.exe`，内部沿用 `Editor` 命名。使用方式见 [Editor](./docs/app/editor.md) 和 [Demo](./docs/examples/demo.md)。

## 工作约定

- 按 [开发工作流](./WORKFLOW.md) 使用 UTF-8 代码页和 `debug` 预设，正式验收使用 CTest。仅在用户明确要求时构建或测试 `release`。
- 按 [任务规范](./.agents/specs/tasks/README.md) 规划阶段，子任务验收通过后按 [阶段开发流程](./WORKFLOW.md#5-阶段开发流程) 自动本地提交。归档、合并、删除分支和远端推送分别由用户明确决定。
- 未经明确要求，不读写 `archived/`，不修改根目录 `README.md`。`.agents/` 不纳入 Git。
- 引擎资产与 Studio 模板保存在 `assets/`，测试夹具保存在 `test/fixtures/`，`app/editor/assets/` 存放编辑器代码。资产从源目录单向部署，修改时同步登记部署规则，测试夹具不得进入正式应用目录。
- Editor 和 Demo 以可执行文件所在目录为工作目录，详见 [CMake 结构](./docs/cmake.md#正式应用目标appeditor)。
- 遵循**克制设计**原则：以实际需求和现有职责为依据，优先复用现有实现并保留必要校验，避免过度设计和冗余的防御性代码。
- 日志遵循[调用约定](./docs/runtime/log.md#调用约定)：记录有诊断价值的事件，错误在承担处理责任的边界记录并附带必要上下文，稳定帧和高频操作保持静默。
- 遵循[代码风格](./.agents/rules/code_style.md)的注释、文件体量与测试组织规范。自有代码的说明性注释使用简体中文，标识符、标准术语与结构标记保留原文。C++ 接口使用 Doxygen，修改时同步整理相关注释。第三方与生成代码保持原样。

## 文档职责

| 文档 | 内容 |
|---|---|
| [ARCHITECTURE.md](./ARCHITECTURE.md) | 当前架构、模块依赖、数据流、所有权与设计原则 |
| [当前任务](./.agents/specs/tasks/README.md) | 当前阶段的范围、子任务、验收条件与完成简记 |
| [CMake 结构](./docs/cmake.md) | 构建目标、依赖、资产部署与运行 cwd |
| [模块文档](./docs/README.md) | 公开接口、支持范围与使用方式（聚焦当前状态） |
| [WORKFLOW.md](./WORKFLOW.md)与[代码风格](./.agents/rules/code_style.md) | 构建、测试、阶段开发流程及编码规范 |
| [TO_DO.md](./.agents/specs/TO_DO.md) | 长期发展路线、候选方向与技术选型（仅作参考，不代表排期） |

文档与源码存在冲突时，以当前公开接口及实现为准，并同步修正对应文档。任务完成情况以任务记录和实际验证为准。

## 上下文与阅读范围

- 首次接手时阅读 [开发工作流](./WORKFLOW.md) 和 [架构说明](./ARCHITECTURE.md)。
- 执行阶段任务时阅读当前任务索引、阶段总览及对应子任务。
- 按改动范围查阅代码规范、模块文档、实现和测试，优先复用现有入口与夹具。讨论长期方向时参考 TO_DO.md。
