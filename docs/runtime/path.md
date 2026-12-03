# Path 路径字符串工具

Path 模块提供平台无关、无状态的纯字符串路径处理函数，直接操作 UTF-8 路径文本而不访问文件系统。

- **头文件**：`#include "runtime/core/path/path.h"`（实现位于 `path.cpp`）
- **命名空间**：`Incubator::Path`
- **依赖**：仅依赖标准库

---

## 公开接口

```cpp
namespace Incubator::Path
{
    // 拼接与规范化
    std::string join(std::string_view a, std::string_view b);
    std::string join(std::string_view a, std::string_view b, std::string_view c);
    std::string normalize(std::string_view path);

    // 组件提取
    std::string getFileName(std::string_view path);
    std::string getStem(std::string_view path);
    std::string getExtension(std::string_view path);
    std::string getParentPath(std::string_view path);

    // 路径判断与规范化辅助
    bool isAbsolute(std::string_view path);
    bool hasRootName(std::string_view path);
    bool hasExtension(std::string_view path, std::string_view ext);
    std::string toLowerASCII(std::string_view s);
}
```

---

## 行为说明与示例

### 拼接与规范化

- **`join`**：基于 `std::filesystem::path::operator/` 拼接并以 `/` 分隔返回 UTF-8 字符串，不自动折叠 `.` 或 `..`；当 `b` 为空时直接原样返回 `a`；当 `b` 为带根路径（如以 `/` 开头）时，按 `std::filesystem::path` 规则替换基准路径。
- **`normalize`**：将 `\` 转换为 `/`、合并多余斜杠、折叠 `.` 与 `..`、保留 UNC 双斜杠前缀 `//server`，并去除末尾多余 `/`（单斜杠根路径 `/` 除外）。

```cpp
Path::join("folder", "file.txt");              // "folder/file.txt"
Path::join("folder/", "file.txt");             // "folder/file.txt"
Path::join("assets", "textures", "ui.png");    // "assets/textures/ui.png"

Path::normalize("a\\b/../c/./d//e/");          // "a/c/d/e"
```

### 组件提取

```cpp
Path::getFileName("folder/file.txt");   // "file.txt"
Path::getFileName("folder/");           // ""
Path::getStem("folder/file.txt");       // "file"
Path::getExtension("folder/file.txt");  // "txt"（不含前导点）
Path::getExtension("folder/file");      // ""
Path::getParentPath("folder/file.txt"); // "folder"
Path::getParentPath("folder/");         // ""
```

### 根路径与扩展名判断

- `isAbsolute`：检测路径是否为绝对路径（Windows 盘符根路径如 `C:/dir` 或 UNC 路径如 `//server/share`）。
- `hasRootName`：检测路径是否携带宿主文件系统“名称根”，包括仅含盘符而无根目录的 drive-relative 路径（如 `C:foo`，此时 `isAbsolute` 为 `false`，但 `hasRootName` 为 `true`）。资源虚拟键规范化（`canonicalizeResourceKey`）使用 `hasRootName` 严拒一切宿主根信息。
- `hasExtension`：大小写不敏感地比较扩展名（第二参数可带或不带前导 `.`）：
  ```cpp
  Path::hasExtension("Model.GLTF", "gltf");   // true
  Path::hasExtension("Model.GLTF", ".gltf");  // true
  ```

### ASCII 小写折叠

`toLowerASCII` 仅将 ASCII 大写字母 `A–Z` 转为小写，非 ASCII 字符（如中文）、数字和符号保持原样，从而避免受运行环境 `locale` 影响：

```cpp
Path::toLowerASCII("Textures/中文_01.PNG"); // "textures/中文_01.png"
```
