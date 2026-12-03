# ResourceRegistry 资源注册表

`ResourceRegistry` 是资源系统的底层全局存储，负责按 `(ResourceType, 规范化虚拟路径)` 去重登记、哈希碰撞校验、引用计数维护以及 `ResourceObject` 的唯一挂载。调用方通过 [ResourceManager](./resource_manager.md) 统一访问资源，通常不直接操作本类。

- **头文件**：`#include "runtime/resource/resource_registry.h"`（实现位于 `resource_registry.cpp`）
- **命名空间**：`Incubator::Resource`

---

## 公开接口

```cpp
class ResourceRegistry
{
public:
    static ResourceRegistry& instance();

    void clear();  // 清空全部登记条目（引擎关闭或测试隔离）

    ResourceId registerResource(ResourceType type, std::string_view virtualPath);
    bool injectEntry(ResourceType type, const std::string& key, ResourceId id);

    void acquire(ResourceId id);
    void release(ResourceId id);
    bool hasLiveResources() const;
    uint32_t refCount(ResourceId id) const;

    bool lookup(ResourceId id, ResourceType& type, std::string& virtualPath) const;
    ResourceId lookup(ResourceType type, std::string_view virtualPath) const;

    bool attachObject(ResourceId id, std::unique_ptr<ResourceObject> object);
    ResourceObject* getObject(ResourceId id);
    const ResourceObject* getObject(ResourceId id) const;
    void detachObject(ResourceId id);
};
```

内部每个条目（`Entry`）由 `AssetInfo info`、`uint32_t refCount` 与 `std::unique_ptr<ResourceObject> object` 组成，分别通过 `pathToId_` 与 `idToEntry_` 两个有序映射表维护双向索引。

---

## 语义与边界约定

- **幂等登记（`registerResource`）**：同一 `(type, 规范化路径)` 再次登记直接返回既有 `ResourceId`，不重复新建条目，也不递增 `refCount`；首次新建时 `refCount` 初始化为 `1`。
- **双向碰撞校验（`injectEntry`）**：用于反序列化还原或碰撞测试，要求 `type != INVALID`、`key` 非空且已通过规范化往返；若 `id` 已被不同 `(type, key)` 占用或 `(type, key)` 已被不同 `id` 占用，均拒绝注入并返回 `false`。
- **引用计数与对象生命周期**：
  - `release()` 递减计数且下限为 `0`（零计数时再次 `release` 仅记日志）。
  - Registry 本身允许 `refCount == 0` 且仍挂载对象的存储状态，对象的实际卸载（`detachObject`）由上层 `ResourceManager` 在末次持有释放时触发，同时保留 `Entry` 身份登记。
  - `hasLiveResources()` 用于检查当前是否存在任何 `refCount > 0` 或仍挂载 `object` 的条目（资产源换绑/解绑前的前置校验）。
- **挂载一致性校验（`attachObject`）**：仅当目标 ID 已登记、当前未挂载对象、`object` 非空且 `object->id()` / `object->type()` 与登记一致时返回 `true`；加载失败不挂载半成品对象。
- **错误与线程安全**：错误路径统一通过 `Log::Registry::get("resource")` 记录日志而不抛异常；线程安全由调用方（主线程同步模型）保证。
