# ResourceManager 资源门面

`ResourceManager` 是资源系统的统一访问门面（全局单例），负责管理资产源绑定、按 `ResourceType` 分发 `LoaderBase`、同步加载与缓存复用，并通过只可移动的 `CpuResource` 句柄管理 CPU 载荷生命周期。

- **头文件**：`#include "runtime/resource/resource_manager.h"`（实现位于 `resource_manager.cpp`）
- **命名空间**：`Incubator::Resource`
- **线程模型**：主线程同步调用（线程安全由调用方保证）

---

## 核心类型与接口

### 辅助值类型

```cpp
/// @brief 单次加载失败信息，随返回值为该次调用独立拥有
struct ResourceFailure
{
    std::string path;    // 请求的虚拟路径
    std::string reason;  // 具体失败原因
};

/// @brief 已登记资源的只读状态快照（查询不触发加载或增加引用）
struct ResourceInfo
{
    ResourceId id;
    ResourceType type;
    std::string path;
    uint32_t references;
    bool loaded;         // 当前是否已挂载 CPU 对象
};
```

### CpuResource（RAII 持有句柄）

`CpuResource` 表示对某项 CPU 资源的单次持有权（禁止拷贝、支持 `noexcept` 移动）：

```cpp
class CpuResource
{
public:
    CpuResource() = default;
    ~CpuResource();
    CpuResource(CpuResource&& other) noexcept;
    CpuResource& operator=(CpuResource&& other) noexcept;

    void reset() noexcept;  // 主动释放本次持有，保留 failure() 信息
    ResourceId id() const noexcept;
    explicit operator bool() const noexcept;

    template <class T>
    T* get() const noexcept;  // 仅在持有存活期内借用；类型不符或为空持有时返回 nullptr

    const std::optional<ResourceFailure>& failure() const noexcept;
};
```

### ResourceManager 门面

```cpp
class ResourceManager
{
public:
    static ResourceManager& instance();

    // 资产源绑定
    void bindAssetSource(AssetSource* source);  // 传入 nullptr 解除绑定
    AssetSource* assetSource() const noexcept;

    // Loader 路由表管理
    void registerLoader(ResourceType type, std::unique_ptr<LoaderBase> loader);
    bool hasLoader(ResourceType type) const;
    bool loadersEmpty() const;
    void reset();  // 清除全部已注册 Loader

    // 目录发现、状态查询与同步持有
    std::vector<AssetEntry> listDirectory(std::string_view directory = {}) const;
    std::optional<ResourceInfo> query(ResourceType type, std::string_view path) const;

    template <class T = ResourceObject>
    CpuResource hold(ResourceType type, std::string_view path);
};
```

---

## 生命周期与使用流程

### 1. 持有与卸载语义（`hold<T>`）

```text
manager.hold<T>(type, path)
  ├── 未登记 → 注册条目 (refCount = 1) → 调 Loader 加载 → 挂载对象 → 返回 CpuResource
  ├── 已挂载 → 复用缓存对象 (refCount + 1) → 返回 CpuResource
  └── 失败（无 Loader / Loader 异常 / 类型不匹配）
        → 释放本次引用、不挂载半成品 → 记录一次日志 → 返回带 failure() 的空 CpuResource
```

- **自动卸载**：当最后一个 `CpuResource` 析构或调用 `reset()` 使引用计数归零时，`ResourceManager` 调用 `ResourceRegistry::detachObject` 卸载 CPU 载荷，同时保留 `ResourceRegistry` 中的身份登记以便后续重新加载。
- **不抛异常与日志去重契约**：`hold<T>()` 捕获 Loader 抛出的所有异常并在门面边界记录一次 `resource` Error 日志，失败原因随返回的 `CpuResource::failure()` 传递给调用方；若返回 `LoaderResult::reported == true` 或登记阶段已由 `ResourceRegistry` 记录错误，`hold<T>()` 不再重复打印日志。
- **Loader 注册与类型校验**：`registerLoader()` 传入空指针时静默忽略；若资源已挂载但 `dynamic_cast<T*>` 失败，`hold<T>()` 会自动释放本次引用并返回 `"CPU resource type mismatch"` 失败信息。

### 2. 资产源绑定顺序

`AssetSource` 借用 `FileIO`，`Loader` 借用 `AssetSource`：

1. **初始化**：构造 `FileIO` 与 `AssetSource` → `bindAssetSource(&source)` → 为 `SHADER` / `TEXTURE` / `MODEL` 注册 Loader。
2. **解绑与换绑**：更换或解除绑定（`bindAssetSource(nullptr)`）前，必须先释放全部存活的 `CpuResource` 持有，再调用 `reset()` 清除所有 Loader 路由；若仍有路由、持有或挂载对象，将抛出 `Error::Exception(CONFIG)` 并保持原绑定。
   > `reset()` 仅清空 Loader 路由表，不会卸载或释放已持有的 `CpuResource`。

### 3. 目录发现与状态查询

- `listDirectory(dir)` 代理 `AssetSource::listDirectory(dir)`：列出指定虚拟目录（空串或 `"."` 表示资产根）的直接子项并按规范化路径排序；未绑定源抛出 `CONFIG`，访问失败抛出 `IO`。
- `query(type, path)` 返回已登记资源的 `ResourceInfo`（未登记返回 `std::nullopt`）。这两个接口只读取状态或目录，不会触发资源登记、计数递增或加载。

---

## 使用示例

```cpp
#include "runtime/resource/resource_manager.h"
#include "runtime/resource/loader/model_resource.h"

auto& manager = Incubator::Resource::ResourceManager::instance();

{
    auto held = manager.hold<Incubator::Resource::ModelResource>(
        Incubator::Resource::ResourceType::MODEL,
        "models/avocado/glTF/Avocado.gltf");

    if (held)
    {
        // 仅在 held 作用域内借用指针
        const auto* model = held.get<Incubator::Resource::ModelResource>();
        // 执行 GPU 上传等操作...
    }
    else if (held.failure())
    {
        // 读取本次调用独立拥有的路径与错误原因
        const auto& [path, reason] = *held.failure();
    }
}  // held 析构时释放本次引用计数，归零后卸载 CPU 载荷
```
