# AssetInfo 资产元数据

`AssetInfo` 描述磁盘侧资源的身份与来源，是 `ResourceRegistry::Entry` 中的身份载体，本身不执行 I/O 也不保存加载状态。

- **头文件**：`#include "runtime/resource/asset_info.h"`
- **命名空间**：`Incubator::Resource`

---

## 类型定义

```cpp
struct AssetInfo
{
    ResourceId id;                              ///< 资源唯一身份
    ResourceType type = ResourceType::INVALID;  ///< 资源类型标签
    std::string virtualPath;                    ///< 规范化后的虚拟路径（唯一真源）

    bool valid() const noexcept
    {
        return id.valid();
    }
};
```

- **`id` 冗余自包含**：虽然 `id` 可由 `(type, virtualPath)` 推算，但直接携带在 `Entry` 中可避免查询与挂载时重复哈希。
- **`virtualPath`**：保存经 `canonicalizeResourceKey` 规范化后的相对虚拟路径，不包含机器相关的物理根路径。
- **`valid()` 约定**：`AssetInfo::valid()` 仅检查 `id.valid()`，完整的不变量（`type` 非 `INVALID`、`virtualPath` 已规范化以及三者一致性）由 `ResourceRegistry` 在登记边界统一维护。
