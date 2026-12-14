# FileIO 文件 I/O 模块

FileIO 模块为上层资源加载、场景持久化与日志系统提供平台无关且可 Mock 的底层文件与目录访问抽象，在 Windows 上通过宽字符 Win32 API 实现。

- **头文件**：`#include "runtime/platform/fileio/fileio.h"`、`#include "runtime/platform/fileio/file_handle.h"`
- **命名空间**：`Incubator::FileIO`

---

## 职责分工

| 模块 | 职责边界 |
|---|---|
| **Core (`Path`)** | 纯字符串路径规范化、拼接与扩展名判断，不访问文件系统 |
| **Platform (`FileIO`)** | 物理文件打开/读写、原子替换所需的临时文件、直接子目录枚举与元数据检查 |
| **Resource (`AssetSource` / `ResourceManager`)** | 虚拟路径映射、目录项排序/类型分类与资源加载持有 |

---

## 枚举与数据结构

```cpp
enum class OpenMode : uint8_t
{
    Read      = 1,
    Write     = 2,
    ReadWrite = Read | Write,
    Create    = 4,
    Truncate  = 8
};
// 支持 operator|、operator&、hasFlag(value, flag)

enum class ShareMode : uint8_t
{
    Exclusive = 0,
    Read      = 1,
    Write     = 2,
    ReadWrite = Read | Write
};

enum class SeekOrigin : uint8_t
{
    Begin   = 0,
    Current = 1,
    End     = 2
};

/// @brief 直接子项物理元数据（name 为 UTF-8，reparsePoint 标记符号链接/重解析点）
struct DirectoryEntry
{
    std::string name;
    bool directory = false;
    bool reparsePoint = false;
};
```

---

## 公开接口

### FileHandle（文件句柄抽象）

纯虚文件句柄接口，由 `FileIO::open` 返回 `std::unique_ptr<FileHandle>` 独占管理，析构时自动关闭底层句柄：

```cpp
class FileHandle
{
public:
    virtual ~FileHandle() = default;

    virtual bool isValid() const = 0;
    virtual size_t read(std::span<uint8_t> buffer) = 0;
    virtual size_t write(std::span<const uint8_t> data) = 0;
    virtual size_t seek(int64_t offset, SeekOrigin origin) = 0;
    virtual uint64_t tell() const = 0;
    virtual uint64_t size() const = 0;
    virtual void close() = 0;
    virtual void flush() = 0;
};
```

> **短读注意**：`read()` 返回实际读取的字节数，可能小于请求缓冲区长度；需要完整读满的调用方（如 Loader）应循环累积直到读足或遇到 EOF。

### FileIO（文件服务抽象与工厂）

```cpp
class FileIO
{
public:
    virtual ~FileIO() = default;

    // 文件读写与删除
    virtual bool exists(const std::filesystem::path& path) = 0;
    virtual uint64_t getFileSize(const std::filesystem::path& path) = 0;
    virtual bool remove(const std::filesystem::path& path) = 0;
    virtual std::unique_ptr<FileHandle> open(
        const std::filesystem::path& path,
        OpenMode mode,
        ShareMode share = ShareMode::Exclusive) = 0;

    // 同目录安全替换辅助（用于场景保存等场景）
    virtual std::pair<std::filesystem::path, std::unique_ptr<FileHandle>> createTemporarySibling(
        const std::filesystem::path& target);
    virtual void replaceFile(const std::filesystem::path& source, const std::filesystem::path& target);

    // 目录枚举与元数据
    virtual std::vector<DirectoryEntry> listDirectory(const std::filesystem::path& path) = 0;
    virtual std::optional<DirectoryEntry> inspect(const std::filesystem::path& path);
    virtual bool directoryExists(const std::filesystem::path& path) = 0;
    virtual bool createDirectory(const std::filesystem::path& path) = 0;
    virtual bool removeDirectory(const std::filesystem::path& path) = 0;
};

std::filesystem::path executableDirectory();
std::unique_ptr<FileIO> createPlatformFileIO();
```

### 行为与错误约定

- **`executableDirectory`** 返回当前可执行文件所在的绝对目录，调用本身不切换工作目录。获取路径失败时抛出 `Error::Exception(IO)`。
- **`exists`**：仅当目标为常规文件时返回 `true`；文件/父目录不存在或目标是目录时返回 `false`；权限不足等其他查询失败抛出 `Error::Exception(IO)`（携带路径与 Win32 错误码）。
- **`getFileSize`**：返回文件字节数；文件不存在或属性查询失败时返回 `0`（不抛异常）。
- **`remove`**：删除指定文件，成功返回 `true`，文件不存在或删除失败返回 `false`。
- **`open`**：当目标文件或父目录不存在导致系统返回未找到错误（`ERROR_FILE_NOT_FOUND` / `ERROR_PATH_NOT_FOUND`，包含携带 `OpenMode::Create` 但父目录不存在的情况）时统一返回 `nullptr`；其余错误抛出 `Error::Exception(IO)`。
- **`listDirectory`**：返回直接子项（不递归、不排序，空目录返回空列表）；路径不存在、非目录或访问失败抛出 `Error::Exception(IO)`。
- **`inspect`**：返回指定路径的 `DirectoryEntry`；路径不存在时返回 `std::nullopt`（基类默认通过 `listDirectory` 大小写无关匹配实现，`Win32FileIO` 直接查询文件属性）。
- **`createTemporarySibling` / `replaceFile`**：在目标文件同目录下创建独占临时写入文件并在刷盘关闭后替换目标，用于避免写入中途损坏原文件；基类默认实现直接抛出 `Error::Exception(IO)`，由 `Win32FileIO` 提供原生实现。
- **`directoryExists`**：仅当路径存在且为目录时返回 `true`。
- **`createDirectory` / `removeDirectory`**：仅处理单级目录，不自动递归创建父目录或删除非空目录。
- **平台编码**：Windows 平台实现通过 `CreateFileW` 等宽字符 API 执行，配合 `Utils::Utf8::toFsPath()` 与 `Utils::Utf8::toUtf8String()` 保证 UTF-8 路径无损往返。

---

## 使用示例

```cpp
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"

auto fileIO = Incubator::FileIO::createPlatformFileIO();
const auto path = Incubator::Utils::Utf8::toFsPath("assets/config/示例.json");

if (fileIO->exists(path))
{
    if (auto handle = fileIO->open(path, Incubator::FileIO::OpenMode::Read, Incubator::FileIO::ShareMode::Read))
    {
        std::vector<uint8_t> bytes(handle->size());
        size_t total = 0;
        while (total < bytes.size())
        {
            const size_t n = handle->read(std::span<uint8_t>(bytes).subspan(total));
            if (n == 0)
                break;
            total += n;
        }
    }
}
```

在单元测试中可继承 `FileIO` 与 `FileHandle` 编写 Mock 实现，以注入短读、提前 EOF 或 I/O 异常。
