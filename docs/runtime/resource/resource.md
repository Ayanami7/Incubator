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
| **类型、身份与对象** | `ResourceType`、`ResourceId`、`AssetInfo`、`ResourceObject`、`ResourceRegistry` | 封闭资源类型、规范化虚拟路径键、64 位跨会话 ID 与去重登记 | 本页下文 |
| **资产源与外部导入** | `AssetSource`、`importExternalModel` | 单目录虚拟路径映射、目录项枚举与外部 glTF/GLB/OBJ 复制导入 | [asset_source.md](./asset_source.md) |
| **门面与持有** | `ResourceManager`、`CpuResource` | Loader 路由表、目录发现、状态查询与 RAII 引用计数持有 | [resource_manager.md](./resource_manager.md) |
| **加载器桥接** | `LoaderBase`、`ShaderLoader`、`TextureLoader`、`ModelLoader` | 读取磁盘资产并构造具体 CPU 载荷（SPIR-V / RGBA8 / RGBA16F / 静态模型） | [loader.md](./loader/loader.md)、[shader_loader.md](./loader/shader_loader.md)、[texture_loader.md](./loader/texture_loader.md)、[model_loader.md](./loader/model_loader.md) |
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

## 类型与稳定身份

### ResourceType（`resource_type.h`）

`ResourceType` 定义引擎支持的封闭资源类型集合，同时充当资源对象类型标签与 `ResourceManager` 的 Loader 路由键（命名空间 `Incubator::Resource`）：

```cpp
enum class ResourceType : Utils::Hash
{
    TEXTURE = Utils::constHash("TEXTURE"),
    MODEL   = Utils::constHash("MODEL"),
    SHADER  = Utils::constHash("SHADER"),
    INVALID = 0
};
```

- 底层类型为 `Utils::Hash`（`uint64_t`），编译期由 `Utils::constHash(...)` 确定，保证跨平台与跨会话稳定。
- `INVALID = 0` 为无效类型哨兵；登记、ID 计算与加载入口遇到 `INVALID` 时拒绝操作。新增类型须继续通过 `Utils::constHash("<NAME>")` 分配，不可改动已有枚举值。

### 虚拟路径规范化与 `ResourceId`（`resource_id.h`）

```cpp
std::string canonicalizeResourceKey(std::string_view virtualPath);

class ResourceId
{
public:
    ResourceId() = default;  // 默认无效 ID（0）

    static ResourceId fromPath(ResourceType type, std::string_view virtualPath);
    static ResourceId fromPathOnly(std::string_view virtualPath);

    bool valid() const noexcept;
    Utils::Hash value() const noexcept;
    explicit operator Utils::Hash() const noexcept;

    std::string toString() const;                       // 十六进制字符串（无 0x 前缀）
    static ResourceId fromString(std::string_view hex); // 解析失败或为 0 返回无效 ID
};

bool operator==(ResourceId lhs, ResourceId rhs) noexcept;
bool operator<(ResourceId lhs, ResourceId rhs) noexcept;
```

- **`canonicalizeResourceKey` 规则**：按序执行 `Path::normalize` 统一 `/` 并折叠 `.`/`..` → 拒绝空路径 → 调用 `Path::hasRootName` 拒绝任何盘符（含 `C:foo`）与 UNC 前缀 → 剥离单个前导 `/` → 拒绝仍以 `..` 开头的越根路径 → 调用 `Path::toLowerASCII` 折叠 ASCII 大小写（保留中文等非 ASCII 字符）。任意校验失败返回空串。
- **ID 计算**：使用域种子 `Utils::constHash("Incubator::Resource")`，依次 `Utils::combine` 域种子、类型标签与规范化路径哈希；`ResourceType::INVALID` 或非法路径返回无效 ID（`0`）。支持相等与小于比较，可直接作为 `std::map` / `std::set` 键。

### AssetInfo（`asset_info.h`）

`AssetInfo` 描述资源的稳定身份与规范化相对虚拟路径，不含物理根路径，本身不执行 I/O 也不保存加载状态：

```cpp
struct AssetInfo
{
    ResourceId id;                              // 资源唯一身份
    ResourceType type = ResourceType::INVALID;  // 资源类型标签
    std::string virtualPath;                    // 规范化后的虚拟路径（唯一真源）

    bool valid() const noexcept { return id.valid(); }
};
```

完整不变量（`type != INVALID`、`virtualPath` 已规范化及三者一致性）由登记边界统一维护。

---

## CPU 对象基类与全局登记

### ResourceObject（`resource_object.h`）

`ResourceObject` 是所有 CPU 侧已加载资源对象的抽象基类（不可拷贝），仅保存身份 `id()` 与类型 `type()`：

```cpp
class ResourceObject
{
public:
    virtual ~ResourceObject() = default;

    ResourceId id() const noexcept;
    ResourceType type() const noexcept;

    ResourceObject(const ResourceObject&) = delete;
    ResourceObject& operator=(const ResourceObject&) = delete;

protected:
    ResourceObject(ResourceId id, ResourceType type);
};
```

内置派生类（均声明为 `final`）：
- `ShaderResource`（`ResourceType::SHADER`）：SPIR-V 32 位字节码数组。
- `TextureResource`（`ResourceType::TEXTURE`）：sRGB RGBA8 二维像素。
- `FloatTextureResource`（`ResourceType::TEXTURE`）：线性 RGBA16F 浮点 2D 或 Cubemap 多级 mip 载荷。
- `ModelResource`（`ResourceType::MODEL`）：静态模型几何、材质、内嵌纹理、部分与节点层级。

### ResourceRegistry 语义（`resource_registry.h`）

`ResourceRegistry` 是资源系统的全局底层存储（全局单例），负责按 `(ResourceType, 规范化虚拟路径)` 去重登记、双向哈希碰撞校验、引用计数维护及 `ResourceObject` 的唯一挂载；业务调用方统一通过 [ResourceManager](./resource_manager.md) 访问，通常不直接操作本类：

- **幂等登记与冲突拦截**：同一 `(type, 规范化路径)` 再次登记直接返回既有 `ResourceId`；若 `ResourceId` 或 `(type, key)` 发生哈希冲突，登记边界记录 `resource` 日志并返回无效 ID（不抛出异常，也不污染已有条目）。
- **引用计数与生命周期**：外部持有归零后，上层 `ResourceManager` 调用 `detachObject` 卸载 CPU 对象载荷，并保留身份登记以便后续重新加载；`hasLiveResources()` 用于检查是否仍存在活跃持有或已挂载对象（在 `bindAssetSource` 换绑/解绑前校验）。
- **测试隔离入口**：`clear()` 用于引擎关闭或测试隔离清理全部条目；`injectEntry()` 仅用于底层单测构造碰撞或条目校验。

---

## 设计准则

1. **跨会话稳定身份**：ID 由 `(ResourceType, 规范化虚拟路径)` 哈希确定，不依赖加载顺序或机器物理路径。
2. **预期失败走返回值**：`ResourceManager::hold<T>()` 捕获 Loader 异常并统一记录一次日志，返回带 `failure()` 的空 `CpuResource`，不向外抛异常。
3. **同步加载原语**：资产加载与 CPU 载荷准备均同步执行，成功即挂载可用，不维护异步加载中或错误状态机。
