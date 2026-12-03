# Error 错误与异常模块

Error 模块提供引擎统一的异常类型与错误分类，基于 `std::source_location` 在抛出点自动捕获调用上下文。

- **头文件**：`#include "runtime/core/error/error.h"`（实现位于 `error.cpp`）
- **命名空间**：`Incubator::Error`

---

## 设计定位

- **不可恢复或契约违背的失败**（文件读取异常、非法配置、Vulkan 初始化/提交失败等）抛出 `Error::Exception`，由负责处理的调用边界统一捕获并通过 `Log::logError` 记录。
- **预期内的查询未命中或业务态加载失败**（如查找不存在的资源条目、`ResourceManager::hold` 加载失败）通过 `bool`、`std::optional` 或带 `failure()` 的返回值表达，不以异常作为常规分支。

---

## 公开接口

### Code 错误分类

```cpp
enum class Code
{
    UNKNOWN,  ///< 未知或未分类错误
    IO,       ///< 文件、目录或资源读取错误
    CONFIG,   ///< 参数校验、场景/配置解析或状态契约错误
    NETWORK,  ///< 网络通信错误
    RENDER    ///< Vulkan 设备、着色器、材质或帧渲染错误
};

std::string toString(Code code);  // 例如 Code::IO → "IO"
```

### Exception 异常类

```cpp
class Exception : public std::exception
{
public:
    Exception(Code code, std::string message,
              std::source_location loc = std::source_location::current());

    const char* what() const noexcept override;
    Code code() const noexcept;
    const std::string& message() const noexcept;
    const std::source_location& location() const noexcept;
};
```

- **自动位置捕获**：默认参数 `std::source_location::current()` 在构造点记录文件名、行号与函数名。
- **格式缓存**：`what()` 返回 `[CODE]  message  @file(line:function_name)`（构造时一次性格式化，文件名仅保留末段），例如：
  ```text
  [IO]  Failed to open file  @fileio.cpp(45:openFile)
  ```

---

## 使用示例

```cpp
#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"

// 抛出异常
if (!valid)
{
    throw Incubator::Error::Exception(Incubator::Error::Code::CONFIG, "Invalid viewport extent");
}

// 在处理边界捕获并记录
try
{
    // ...
}
catch (const Incubator::Error::Exception& e)
{
    Incubator::Log::logError(logger, e, Incubator::Log::Level::ERROR);
}
```
