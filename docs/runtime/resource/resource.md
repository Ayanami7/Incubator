# Resource 资源系统

Resource 模块负责 CPU 侧资源的全局稳定标识、去重登记、同步加载路由、单目录资产源映射（`AssetSource`）以及外部模型导入（`AssetImporter`），归入 `IncubatorRuntime`。

---

## 系统分层与访问链路

```text
ResourceId ──► ResourceRegistry ──► ResourceManager ──► LoaderBase ──► ResourceObject
  稳定身份         登记与对象挂载         路由与 RAII 持有       解析构建       CPU 载荷实体
```

| 层级 | 核心组件 | 职责 | 文档 |
|---|---|---|---|
| **类型与身份** | `ResourceType`、`ResourceId`、`AssetInfo` | 封闭资源类型枚举、规范化虚拟路径键与 64 位跨会话 ID | [resource_type.md](./resource_type.md)、[resource_id.md](./resource_id.md)、[asset_info.md](./asset_info.md) |
| **登记与挂载** | `ResourceRegistry`、`ResourceObject` | 全局去重、碰撞检测、引用计数与 CPU 对象唯一挂载点 | [resource_registry.md](./resource_registry.md)、[resource_object.md](./resource_object.md) |
| **门面与持有** | `ResourceManager`、`CpuResource` | Loader 路由表、目录发现、状态查询与 RAII 引用计数持有 | [resource_manager.md](./resource_manager.md) |
| **加载器桥接** | `LoaderBase`、`ShaderLoader`、`TextureLoader`、`ModelLoader` | 读取磁盘资产并构造具体 CPU 载荷（SPIR-V / RGBA8 / RGBA16F / 静态模型） | [loader.md](./loader/loader.md)、[shader_loader.md](./loader/shader_loader.md)、[texture_loader.md](./loader/texture_loader.md)、[model_loader.md](./loader/model_loader.md) |
| **资产源与导入** | `AssetSource`、`importExternalModel` | 单目录虚拟路径映射、目录项枚举与外部 glTF/GLB/OBJ 复制导入 | 本页下文 |
| **模型 CPU 数据** | `MeshData`、`ModelResource` | 几何、材质、材质槽、节点层级与局部包围盒 | [model_resource.md](./model_resource.md) |

---

## 文件结构

```text
src/runtime/resource/
├── resource_type.h
├── resource_id.h / .cpp
├── asset_info.h
├── asset_source.h / .cpp
├── asset_importer.h / .cpp
├── resource_object.h / .cpp
├── resource_registry.h / .cpp
├── resource_manager.h / .cpp
├── mesh_data.h
└── loader/
    ├── loader_base.h
    ├── spirv_reader.h / .cpp
    ├── shader_resource.h / .cpp
    ├── shader_loader.h / .cpp
    ├── texture_resource.h / .cpp
    ├── float_texture_resource.h / .cpp
    ├── texture_loader.h / .cpp
    ├── model_resource.h / .cpp
    ├── model_loader.h / .cpp
    └── detail/                    # 内部 Assimp IO 适配、图片头校验与模型源文件检查
```

---

## 单目录资产源

`AssetSource`（`#include "runtime/resource/asset_source.h"`，命名空间 `Incubator::Resource`）将相对虚拟路径映射到构造时捕获的单个绝对物理目录根（默认按构造时 `cwd` 解析为 `<cwd>/assets`）。后续工作目录变化不会影响已绑定资产源的路径解析；物理根路径只用于文件访问和诊断日志，不进入 `ResourceId`、`ModelReference` 或场景文件持久化。

```cpp
enum class AssetKind
{
    Directory,   // 子目录
    Model,       // .obj / .gltf / .glb
    Texture,     // .png / .jpg / .jpeg
    Dependency,  // .bin / .mtl
    File         // 其他普通文件
};

struct AssetEntry
{
    std::string name;  // 原始 UTF-8 名称
    std::string path;  // 规范化小写 ASCII 虚拟路径
    AssetKind kind;
};

class AssetSource final
{
public:
    explicit AssetSource(FileIO::FileIO& fileIO, const std::filesystem::path& root = "assets");

    const std::filesystem::path& root() const noexcept;
    std::filesystem::path resolve(std::string_view virtualPath) const;
    bool exists(std::string_view virtualPath) const;
    std::vector<AssetEntry> listDirectory(std::string_view directory = {}) const;
    std::unique_ptr<FileIO::FileHandle> open(
        std::string_view virtualPath, FileIO::ShareMode share = FileIO::ShareMode::Read) const;
    FileIO::FileIO& fileIO() const noexcept;
};
```

### 约束与生命周期顺序

1. **词法越根校验**：`resolve` / `open` / `exists` 校验相对 UTF-8 路径，拒绝空路径、绝对路径、盘符/UNC 与词法越出根目录的 `..` 路径。`listDirectory` 返回按 `path` 排序的直接子项，忽略目录符号链接与重解析点（直接请求其子路径同样被拒绝）。
2. **文件分类说明**：`AssetKind` 仅根据扩展名提示候选类别，不代表内容已通过解码或校验；`listDirectory` 与 `ResourceManager::query()` 不触发登记或加载。
3. **会话初始化与清理顺序**：
   - 启动：`FileIO` → `AssetSource` → `ResourceManager::bindAssetSource(&source)` → `registerLoader(...)`
   - 退出：释放全部 `CpuResource` 持有 → `ResourceManager::reset()` 清除路由 → `bindAssetSource(nullptr)` → 销毁 `AssetSource` → 销毁 `FileIO`
   - 当仍有注册的 Loader、未释放的 `CpuResource` 持有或挂载对象时，换绑或解绑资产源会抛出 `Error::Exception(CONFIG)` 并保持原状态；零持有且无挂载对象的历史身份登记可在换绑时保留。

---

## 外部模型文件导入（`AssetImporter`）

- **头文件**：`#include "runtime/resource/asset_importer.h"`
- **命名空间**：`Incubator::Resource`

```cpp
struct ModelImportOptions
{
    std::string targetDirectory = "models";  // 目标虚拟父目录；空字符串表示资产根
};

struct ImportedModelResult
{
    std::string virtualPath;                        // 导入后主模型文件的规范虚拟路径
    std::string targetDirectory;                    // 新建独立子目录的虚拟路径
    std::vector<std::string> copiedVirtualPaths;    // 本次复制的所有文件虚拟路径
};

ImportedModelResult importExternalModel(AssetSource& targetSource,
                                        const std::filesystem::path& externalSourcePath,
                                        const ModelImportOptions& options = {});
```

### 导入规则与原子回滚

- **支持格式**：静态 `.gltf` 2.0、`.glb` 2.0 与 `.obj`（仅依赖纯 CPU 路径校验与文本/容器解析）。
  - **glTF**：按模型文件所在目录解析外部 `.bin` 与 PNG/JPEG 纹理 URI，保留相对层级原样复制。
  - **OBJ**：收集声明的 `.mtl` 及其 `map_Kd` 引用的 PNG/JPEG 贴图（相对 MTL 目录解析）。
  - **GLB**：校验容器头与内嵌依赖后按单文件复制。
- **目标目录命名**：在 `options.targetDirectory` 下为本次导入创建独立子目录 `<stem>`；若已存在同名目录或文件，则自动追加数字后缀（`<stem>_1`、`<stem>_2`……）。
- **边界校验与失败回滚**：依赖文件必须可读且位于外部模型所在目录子树内，拒绝绝对路径、盘符路径、`data:` 内嵌 URI 与目录重解析点（异常码 `IO`）。复制任意环节失败时，自动删除本次已创建的文件与目录，确保目标资产根干净。
- **工作目录说明**：使用默认资产源（`<cwd>/assets`）的应用（如从 `build/` 启动的 Editor）会把文件导入至 `build/assets/`；清理构建目录会同步移除该目录下的导入文件。

---

## 设计准则

1. **跨会话稳定身份**：ID 由 `(ResourceType, 规范化虚拟路径)` 哈希确定，不依赖加载顺序。
2. **单一真相源**：虚拟路径由 `AssetInfo` 权威保存，引用计数与对象挂载由 `ResourceRegistry::Entry` 管理。
3. **预期失败走返回值**：`ResourceManager::hold<T>()` 捕获 Loader 异常并记录一次日志，返回带 `failure()` 的空 `CpuResource`，不向外抛异常。
4. **同步加载原语**：资产加载与 CPU 载荷准备均同步执行，成功即挂载可用，不维护异步加载中或错误状态机。
