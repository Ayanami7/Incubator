# Incubator 文档中心

本文档目录用于说明 Incubator 当前的构建组织、核心架构以及各模块与应用的公开接口、数据约定与使用方式。所有文档均只描述系统当前状态，不记录历史修改或演进流水。

## 推荐阅读顺序

初次接手项目时，建议按以下路径建立全局认知：

1. **架构与规范**
   - [项目架构设计](../ARCHITECTURE.md)：模块分层、核心数据流、资源所有权与设计原则
   - [开发工作流](../WORKFLOW.md)：UTF-8 构建命令、CTest / TestMate 测试入口与提交规范
   - [CMake 构建结构](./cmake.md)：库目标、测试目标、Shader 编译与资产部署规则
2. **应用与示例**
   - [AppCommon 公共应用底座](./app/common.md)：公共主循环会话（`AppSession`）、启动配置与轨道相机
   - [Editor 场景编辑工具](./app/editor.md)：正式编辑器的工作区布局、操作功能、持久化与视口渲染管线
   - [Demo 静态场景展示](./examples/demo.md)：最小 Runtime 消费者示例
3. **Runtime 核心链路**
   - [Resource 资源系统](./runtime/resource/resource.md) → [Model 模型准备与实例](./runtime/model.md) → [Scene 场景与帧提取](./runtime/scene.md) → [Render 渲染模块](./runtime/render.md)

---

## 模块文档索引

### 工程、构建与应用

| 文档 | 说明 |
|---|---|
| [项目架构设计](../ARCHITECTURE.md) | 系统分层、依赖方向、资源/GPU 生命周期与数据流 |
| [开发工作流](../WORKFLOW.md) | 环境配置、构建指令、测试运行与 Git 提交规范 |
| [CMake 构建结构](./cmake.md) | 构建目录布局、库目标、测试目标与资产/Shader 部署 |
| [AppCommon 公共应用底座](./app/common.md) | `AppSession`、`StartupConfig`、视口换算、输入适配与轨道相机 |
| [Editor 场景编辑工具](./app/editor.md) | 场景编辑工具使用方式、交互状态机与渲染管线接入 |
| [Demo 静态场景展示](./examples/demo.md) | 最小展示应用结构与控制项 |

### Core（基础工具）

| 模块 | 文档 | 说明 |
|---|---|---|
| 时钟 | [clock.md](./runtime/clock.md) | 基于 `std::chrono::steady_clock` 的单调时间接口 |
| 错误与异常 | [error.md](./runtime/error.md) | 错误分类与基于 `std::source_location` 的异常类型 |
| 日志 | [log.md](./runtime/log.md) | 基于 spdlog 的模块化日志注册表、Sink 管理与调用约定 |
| 路径 | [path.md](./runtime/path.md) | 平台无关的纯字符串路径规范化与拼接工具 |
| UTF-8 | [utf8.md](./runtime/utf8.md) | 全引擎 UTF-8 编码约定与 `std::filesystem::path` 桥接 |
| 哈希 | [hash_utils.md](./runtime/hash_utils.md) | FNV-1a 64 位编译期/运行时哈希与组合工具 |
| 几何数学 | [math.md](./runtime/math.md) | `Math::Aabb`、`Math::LineSegment` 与线段-包围盒/三角形求交 |

### Platform（平台抽象）

| 模块 | 文档 | 说明 |
|---|---|---|
| 文件 I/O | [file_io.md](./runtime/file_io.md) | 文件读写、目录枚举与可 Mock 的平台文件接口 |
| 输入 | [input.md](./runtime/input.md) | 按键/鼠标枚举映射、`InputState` 与 UI 输入批次协调 |
| 窗口 | [window.md](./runtime/window.md) | 基于 GLFW 的窗口生命周期、输入状态与原生句柄管理 |

### Resource（CPU 资源系统）

| 模块 | 文档 | 说明 |
|---|---|---|
| 资源总览 | [resource.md](./runtime/resource/resource.md) | 资源系统分层、单目录资产源（`AssetSource`）与外部模型导入 |
| 资源类型 | [resource_type.md](./runtime/resource/resource_type.md) | `ResourceType` 封闭枚举与跨会话哈希路由键 |
| 资源 ID | [resource_id.md](./runtime/resource/resource_id.md) | 虚拟路径规范化（`canonicalizeResourceKey`）与 `ResourceId` |
| 资产信息 | [asset_info.md](./runtime/resource/asset_info.md) | 资产登记元数据结构 `AssetInfo` |
| 资源对象 | [resource_object.md](./runtime/resource/resource_object.md) | 运行时 CPU 资源基类 `ResourceObject` |
| 资源注册表 | [resource_registry.md](./runtime/resource/resource_registry.md) | 全局去重、碰撞校验、引用计数与对象挂载 |
| 资源管理器 | [resource_manager.md](./runtime/resource/resource_manager.md) | `ResourceManager` 门面、`CpuResource` RAII 持有与目录发现 |
| 模型 CPU 数据 | [model_resource.md](./runtime/resource/model_resource.md) | `MeshData`、`ModelResource` 几何/材质/节点结构与局部包围盒 |
| Loader 接口 | [loader.md](./runtime/resource/loader/loader.md) | `LoaderBase` 桥接契约与虚拟路径解析约定 |
| Shader 加载器 | [shader_loader.md](./runtime/resource/loader/shader_loader.md) | SPIR-V 校验读取与 `ShaderResource` 生命周期 |
| 纹理加载器 | [texture_loader.md](./runtime/resource/loader/texture_loader.md) | PNG / JPEG / Radiance HDR / KTX1 解码与纹理资源 |
| 模型加载器 | [model_loader.md](./runtime/resource/loader/model_loader.md) | 基于 Assimp 的 glTF / GLB / OBJ 静态模型导入 |

### Model、Scene 与 Render

| 模块 | 文档 | 说明 |
|---|---|---|
| Model | [model.md](./runtime/model.md) | GPU 模型准备（`PreparedModel`）、`ModelManager` 缓存与热重载 |
| Scene | [scene.md](./runtime/scene.md) | 实体与父子层级、`Transform`、`Camera`、射线拾取、JSON 持久化与帧提取 |
| Render | [render.md](./runtime/render.md) | Vulkan 1.3 渲染器、材质/光照/阴影/IBL/后处理管线与 GPU 资源组 |
