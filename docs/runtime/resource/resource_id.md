# ResourceId 资源标识

`ResourceId` 为每个资源提供跨会话一致的 64 位稳定标识，供去重登记、场景持久化及对象挂载使用。

- **头文件**：`#include "runtime/resource/resource_id.h"`（实现位于 `resource_id.cpp`）
- **命名空间**：`Incubator::Resource`

---

## 虚拟路径规范化（`canonicalizeResourceKey`）

```cpp
std::string canonicalizeResourceKey(std::string_view virtualPath);
```

规范化按以下顺序执行，任何合法性校验失败均返回空串：

1. 调用 `Path::normalize` 统一分隔符为 `/` 并折叠 `.` 与 `..`。
2. 拒绝空路径。
3. 调用 `Path::hasRootName` 拒绝任何盘符前缀（含 `C:foo` 类 drive-relative 路径）与 UNC 前缀。
4. 剥离单个前导 `/`（将根相对路径与相对路径归一）。
5. 拒绝规范化后仍以 `..` 开头（越出虚拟资产根）的路径。
6. 调用 `Path::toLowerASCII` 折叠 ASCII 大小写（保留中文等非 ASCII 字符）。

---

## ResourceId 接口

```cpp
class ResourceId
{
public:
    ResourceId() = default;  // 默认无效 ID（value_ = 0）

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

- **ID 计算**：使用资源域独立种子 `Utils::constHash("Incubator::Resource")`，依次 `Utils::combine` 域种子、类型标签与规范化路径哈希。`ResourceType::INVALID` 或非法路径返回无效 ID（`0`）。
- **值语义**：支持相等与小于比较，可直接作为 `std::map` / `std::set` 键；`toString()` 与 `fromString()` 支持字节精确的十六进制往返转换。
- **碰撞处理**：哈希碰撞由 `ResourceRegistry` 在登记边界执行 `(type, 规范化键)` 双向校验拦截，确保冲突时拒绝登记而不污染已有条目。
