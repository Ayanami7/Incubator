# UTF-8 编码约定与文件系统桥接

Incubator 全引擎统一规定：**所有 `std::string` 与 `std::string_view` 均承载 UTF-8 字节序列**（源文件统一以 MSVC `/utf-8` 编译；`fmt`、`spdlog`、`glm`、`gtest` 均原生按 UTF-8 处理）。

- **头文件**：`#include "runtime/core/utils/utf8.h"`（实现位于 `utf8.cpp`）
- **命名空间**：`Incubator::Utils::Utf8`
- **依赖**：`utfcpp`（`3rdparty/utfcpp/`，仅头文件）与标准库 `<filesystem>`

---

## 公开接口

```cpp
namespace Incubator::Utils::Utf8
{
    bool isValid(std::string_view s);
    std::string toUtf8String(const std::filesystem::path& path);
    std::filesystem::path toFsPath(std::string_view utf8);
}
```

| 函数 | 作用 |
|---|---|
| `isValid(s)` | 基于 `utfcpp` 校验字节序列是否为合法 UTF-8（拦截截断、超长编码、代理项与孤立续字节） |
| `toUtf8String(path)` | 将 `std::filesystem::path` 转为 UTF-8 `std::string` |
| `toFsPath(utf8)` | 将合法 UTF-8 字符串构造为 `std::filesystem::path`（调用前应对外部输入调用 `isValid` 校验） |

---

## 为什么必须通过 `Utils::Utf8` 桥接

在 Windows 上，`std::filesystem::path::string()` 与 `std::filesystem::path(const char*)` 默认使用系统 ANSI 代码页（中文系统下为 GBK），与引擎内部的 UTF-8 约定不一致，直接混用会导致中文或 Emoji 路径乱码与文件打开失败。

`toUtf8String` 与 `toFsPath` 内部经由 `u8string()` / `char8_t` 在 UTF-8 与 Windows 原生 UTF-16 宽字符之间直连转换，因此全仓代码应遵守：

| 场景 | 正确写法 | 禁止写法 |
|---|---|---|
| `std::string` → `std::filesystem::path` | `Utils::Utf8::toFsPath(s)` | `std::filesystem::path(s)` |
| `std::filesystem::path` → `std::string` | `Utils::Utf8::toUtf8String(p)` | `p.string()` |
| 外部文本进入系统前 | 先调用 `Utils::Utf8::isValid(s)` 校验 | 直接信任外部字节 |

---

## 字符串操作准则

- **整体传递与比对**（拼接、哈希、排序、完整子串匹配）：对 UTF-8 字节序列透明安全，可直接使用标准 `std::string` 操作。
- **按字符拆分或大小写处理**：`std::string::size()` 与 `substr()` 按字节计数；需要忽略 ASCII 大小写时使用 `Path::toLowerASCII`。若未来出现按 Unicode 码点规范化、自然排序或国际化排版需求，可在 `Utils` 层按需引入 ICU `*_UTF8` 接口，保持引擎内 `std::string` 为 UTF-8 的约定不变。
