# Clock 时钟模块

Clock 模块封装 C++20 `std::chrono::steady_clock`，为引擎提供单调递增、与系统校时无关的轻量时间工具。

- **头文件**：`#include "runtime/core/clock/clock.h"`（全内联实现）
- **命名空间**：`Incubator::Clock`
- **依赖**：仅依赖标准库 `<chrono>`

---

## 公开接口

```cpp
namespace Incubator::Clock
{
    using TimePoint = std::chrono::time_point<std::chrono::steady_clock>;
    using Duration  = std::chrono::steady_clock::duration;

    TimePoint now();
    Duration  elapsedSince(TimePoint start);
    double    elapsedSeconds(TimePoint start);
    int64_t   elapsedMilliseconds(TimePoint start);
    int64_t   elapsedMicroseconds(TimePoint start);
}
```

| 接口 | 说明 |
|---|---|
| `now()` | 获取当前单调时钟时间点 |
| `elapsedSince(start)` | 返回自 `start` 起经过的 `Duration` |
| `elapsedSeconds(start)` | 返回自 `start` 起经过的秒数（`double` 精度） |
| `elapsedMilliseconds(start)` | 返回自 `start` 起经过的毫秒数（`int64_t` 截断） |
| `elapsedMicroseconds(start)` | 返回自 `start` 起经过的微秒数（`int64_t` 截断） |

---

## 使用示例

```cpp
#include "runtime/core/clock/clock.h"

const auto start = Incubator::Clock::now();
// ... 执行加载或计算
const double costSec = Incubator::Clock::elapsedSeconds(start);
```

> **职责边界**：Clock 只提供无状态的原始时间点与耗时计算；主循环帧间隔结构体 `FrameTime` 由应用层会话管理。
