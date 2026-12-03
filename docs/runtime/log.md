# Log 日志模块

Log 模块基于 `spdlog` 与 `fmt` 提供线程安全的模块化日志系统，支持控制台彩色输出、按大小轮转的 UTF-8 文件日志以及运行时自定义 Sink 注册。

- **头文件**：`#include "runtime/core/log/logger.h"`（实现位于 `logger.cpp`）
- **命名空间**：`Incubator::Log`

---

## 核心类型与接口

### Level 日志级别

```cpp
enum class Level : int
{
    TRACE = 0,     // 细节排查追踪
    DEBUG = 1,     // 调试摘要信息
    INFO = 2,      // 常规运行信息（默认级别）
    WARN = 3,      // 降级或需要注意的异常状态
    ERROR = 4,     // 操作失败或底层错误
    CRITICAL = 5,  // 严重错误
    OFF = 6        // 关闭输出
};
```

枚举数值与 `spdlog::level::level_enum` 一一对齐，便于映射与序列化。默认输出格式 `DEFAULT_PATTERN` 为：

```text
[%Y-%m-%d %H:%M:%S.%e] [%^%-8l%$] [%n] %v
```

### FileSinkConfig 文件日志配置

```cpp
struct FileSinkConfig
{
    std::string log_dir;                // UTF-8 输出目录；为空时禁用文件日志
    std::string basename = "app";       // UTF-8 文件名（不含扩展名）
    size_t max_size = 5 * 1024 * 1024;  // 单文件字节上限；0 表示追加写而不轮转
    size_t max_files = 3;               // 轮转保留的历史文件数（max_size > 0 时生效）
};
```

`log_dir` 与 `basename` 统一使用 UTF-8，内部经 `Utils::Utf8` 转换；Windows 构建启用 `SPDLOG_WCHAR_FILENAMES`，通过原生宽字符 API 打开与轮转文件。

### Registry 注册表（全局单例）

所有静态方法均为线程安全；未显式调用 `init()` 时，首次 `get()` 会按默认配置自动懒初始化：

```cpp
class Registry
{
public:
    static void init(Level default_level = Level::INFO,
                     std::string_view pattern = {},
                     const FileSinkConfig& file_config = {});
    static Logger get(std::string_view module_name);
    static void setGlobalLevel(Level level);
    static void setFileSinkConfig(const FileSinkConfig& config);
    static void addSink(std::shared_ptr<spdlog::sinks::sink> sink);
    static void removeSink(const std::shared_ptr<spdlog::sinks::sink>& sink);
    static void flushAll();
    static void reset();
};
```

- `addSink` / `removeSink` 通过全局带锁分发 Sink 转发全部模块日志，可在日志输出期间动态挂接/卸载（例如 Editor 的 Console 面板）。
- `Registry::init` 仅在首次初始化前生效，重复调用会被静默忽略；`file_config` 生成的文件 Sink 固定使用 `DEFAULT_PATTERN`。
- `setFileSinkConfig` 支持在运行时开启或关闭文件输出：传入空 `log_dir` 关闭当前文件 Sink；若文件 Sink 已开启且传入非空 `log_dir`，调用将被忽略（如需切换目录，需先传入空 `log_dir` 关闭后再重新设置）。

### Logger 句柄与辅助函数

`Logger` 为轻量值句柄（内部持有 `std::shared_ptr<spdlog::logger>` 与分发 Sink），拷贝开销极低：

```cpp
class Logger
{
public:
    bool isValid() const;
    void setLevel(Level level);
    Level getLevel() const;
    void addSink(std::shared_ptr<spdlog::sinks::sink> sink);

    template <typename... Args> void trace(fmt::format_string<Args...> fmt, Args&&... args);
    template <typename... Args> void debug(fmt::format_string<Args...> fmt, Args&&... args);
    template <typename... Args> void info(fmt::format_string<Args...> fmt, Args&&... args);
    template <typename... Args> void warn(fmt::format_string<Args...> fmt, Args&&... args);
    template <typename... Args> void error(fmt::format_string<Args...> fmt, Args&&... args);
    template <typename... Args> void critical(fmt::format_string<Args...> fmt, Args&&... args);
};

void logError(Logger& logger, const Error::Exception& err, Level level);
```

---

## 内置模块命名

模块名采用全小写，子模块以点分隔（`Registry::get` 区分大小写；子模块仅作命名分类，不继承父模块级别或 Sink）：

| 模块名 | 覆盖范围 |
|---|---|
| `app` | 公共会话启动配置加载与 `AppSession` 生命周期 |
| `demo` | Demo 启动、场景加载与退出 |
| `editor` | 编辑器场景打开/保存、模型重载与文档操作结果 |
| `model` | `ModelManager` 缓存清理与准备摘要 |
| `resource` | 资源登记、加载、解码与卸载 |
| `platform.window` | 窗口创建参数与 GLFW 错误回调 |
| `render` | Renderer 调度、模型 GPU 准备摘要与 ImGui 集成 |
| `render.vulkan` | Vulkan Instance、Device、Swapchain、Pipeline 与帧同步 |

---

## 调用约定

日志用于记录具有诊断价值的事件，遵循**按责记录、避免刷屏、上下文充分**原则：

### 级别分工

| 级别 | 适用场景 |
|---|---|
| **Info** | 用户可感知的操作结果与重要状态变化（如场景保存/加载、物理设备选定、交换链重建） |
| **Debug** | 资源加载、模型准备摘要及视口目标首次创建的详细参数 |
| **Warn** | 应用可继续运行但出现降级的状态（如可选 Validation 或字体缺失回退） |
| **Error** | 操作失败或必须处理的底层错误，需携带失败对象、原因与可用上下文 |
| **Trace** | 仅用于定向排查细节，常规运行不输出 |

### 错误记录边界

- **谁处理谁记录**：底层仅向上抛异常或补充上下文时，由最终捕获并处理失败的边界记录日志，避免同一错误沿调用栈重复打印。
- **资源门面边界**：`ResourceManager::hold()` 在内部将 Loader 异常转为 `nullptr` + `failure()` 时记录一次 `Error`；上层（如 Editor 界面）展示失败时补充操作上下文即可，不重复打印底层错误细节。
- **带足上下文**：涉及文件、资源或 GPU 操作时，尽量附带虚拟/物理路径、资源类型/ID、目标尺寸、格式或平台错误码。

### 频率与摘要控制

- 逐帧循环、常规缓存命中、正常输入事件、合法空场景、隐藏/离屏实体及最小化跳帧**不输出** Info 或警告日志。
- 资源创建与重建（如模型准备摘要、每帧槽首次创建视口目标）仅在实际执行并成功后记为 `Debug`。
- 外部诊断回调（如 Vulkan Validation Layer）保持原始输出，不由应用侧过滤丢弃。

---

## 使用示例

```cpp
#include "runtime/core/log/logger.h"

// 启动时初始化一次
Incubator::Log::Registry::init(Incubator::Log::Level::DEBUG);

auto renderLog = Incubator::Log::Registry::get("render");
renderLog.info("Swapchain recreated: {}x{}", width, height);
renderLog.warn("Optional validation unavailable; continuing without validation");

try
{
    // ...
}
catch (const Incubator::Error::Exception& e)
{
    Incubator::Log::logError(renderLog, e, Incubator::Log::Level::ERROR);
}
```
