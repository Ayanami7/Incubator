# ResourceType 资源类型

`ResourceType` 定义引擎支持的封闭资源类型集合，同时充当资源对象类型标签与 `ResourceManager` 的 Loader 路由键。

- **头文件**：`#include "runtime/resource/resource_type.h"`
- **命名空间**：`Incubator::Resource`

---

## 枚举定义

```cpp
enum class ResourceType : Utils::Hash
{
    TEXTURE = Utils::constHash("TEXTURE"),
    MODEL   = Utils::constHash("MODEL"),
    SHADER  = Utils::constHash("SHADER"),
    INVALID = 0
};
```

- 底层类型为 `Utils::Hash`（`uint64_t`），枚举值在编译期由 `Utils::constHash(...)` 确定，保证跨平台与跨会话稳定。
- `INVALID = 0` 为无效类型哨兵；登记、ID 计算与加载入口遇到 `INVALID` 时拒绝操作。
- 新增资源类型时须使用 `Utils::constHash("<NAME>")` 分配枚举值（避免手写递增序号），改动现有枚举值会改变该类型下所有资源的 `ResourceId`。
