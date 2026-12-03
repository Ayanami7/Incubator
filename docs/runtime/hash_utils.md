# Hash 哈希工具模块

Hash 模块基于 FNV-1a 算法提供 64 位运行时与编译期哈希函数，以及哈希值组合工具，用于资源标识、缓存键与文件变更检查。

- **头文件**：`#include "runtime/core/utils/hash.h"`（实现位于 `hash.cpp`）
- **命名空间**：`Incubator::Utils`

---

## 公开接口

```cpp
namespace Incubator::Utils
{
    using Hash = uint64_t;

    // 字符串 FNV-1a 哈希
    Hash hash(std::string_view str) noexcept;

    // 编译期字符串字面量哈希
    template <size_t N>
    constexpr Hash constHash(const char (&str)[N]) noexcept;

    // 基于文件元数据（路径 + 大小 + 修改时间戳）的快速哈希，不存在返回 0
    Hash hashFileFast(const std::filesystem::path& path) noexcept;

    // 读取完整文件内容计算哈希，无法打开文件时抛出 std::runtime_error
    Hash hashFileContent(const std::filesystem::path& path);

    // 将 value 混入已有种子 seed
    template <typename T>
    void combine(Hash& seed, const T& value) noexcept;
}
```

### `combine` 支持的类型

- 已内置特化：`int32_t`、`uint32_t`、`int64_t`、`uint64_t`、`float`、`double`、`bool`、`std::string_view`、`std::string`
- 通用路径：其他算术类型（整型/枚举）直接转换组合；标准布局且可平凡复制（`std::is_standard_layout_v && std::is_trivially_copyable_v`）的结构体按原始字节哈希后组合。复杂自定义类型需显式特化 `combine`。

---

## 使用示例

```cpp
#include "runtime/core/utils/hash.h"

using namespace Incubator::Utils;

// 编译期常量键（可用于 switch-case 或枚举赋值）
constexpr Hash kShaderTag = constHash("SHADER");

// 组合复合缓存键
Hash key = hash("models/avocado/glTF/Avocado.gltf");
combine(key, mipMode);
combine(key, shadingMode);
```

---

## 注意事项

- `hashFileFast()` 仅读取文件大小与时间戳元数据，适合快速变更探测；需要内容级校验时使用 `hashFileContent()`。
- FNV-1a 为非加密散列，存在碰撞概率，不应用于安全校验；在资源登记等唯一性敏感边界需配合完整键比对（见 `ResourceRegistry`）。
