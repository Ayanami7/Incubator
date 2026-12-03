# Input 输入状态模块

Input 模块定义引擎统一的键盘/鼠标枚举、GLFW 常量转换函数，以及按轮次累计窗口原始输入的 `InputState`。公开头文件不暴露 `<GLFW/glfw3.h>`、Vulkan 或 ImGui 类型。

- **头文件**：`#include "runtime/platform/input/input.h"`、`#include "runtime/platform/input/input_state.h"`
- **命名空间**：`Incubator::Input`

---

## 枚举与转换接口（`input.h`）

### 枚举定义

- **`KeyCode`（`uint16_t`，范围 `0–120`）**：包含 `Unknown(0)`、字母 `A–Z(1–26)`、数字 `Num0–Num9(27–36)`、功能键 `F1–F25(37–61)`、方向与导航键（`Up/Down/Left/Right/PageUp/PageDown/Home/End/Insert/Delete`）、动作键（`Space/Enter/Escape/Tab/Backspace/CapsLock`）、符号键（`Apostrophe` 到 `GraveAccent`）、修饰键（`Left/Right` 的 `Shift/Control/Alt/Super`）、小键盘（`Kp0–Kp9/KpDecimal/KpDivide/KpMultiply/KpSubtract/KpAdd/KpEnter/KpEqual`）以及系统键（`ScrollLock/NumLock/PrintScreen/Pause/Menu/World1/World2`）。
- **`MouseButton`（`uint8_t`）**：`Unknown(0)`、`Left(1)`、`Right(2)`、`Middle(3)`、`X1(4)`、`X2(5)`。
- **`KeyState`（`uint8_t`）**：`Release(0)`、`Press(1)`、`Repeat(2)`。

### 平台转换函数

```cpp
KeyCode     fromGlfwKey(int glfwKey);          // 未识别常量返回 Unknown
MouseButton fromGlfwMouseButton(int glfwButton); // 未识别常量返回 Unknown
KeyState    fromGlfwAction(int glfwAction);    // 未识别常量返回 Release
```

---

## 按轮次原始状态（`input_state.h`）

`InputState` 为可按值复制的独立状态容器，由所属 `Window` 实例在回调中填充，或在测试中直接驱动：

```cpp
struct ButtonState
{
    bool down = false;      // 本轮结束时是否仍处于按住状态
    bool pressed = false;   // 本轮内是否发生过“从未按住 → 按住”的边沿
    bool released = false;  // 本轮内是否发生过“从按住 → 松开”的边沿
};

struct PointerValue
{
    double x = 0;
    double y = 0;
    bool operator==(const PointerValue&) const = default;
};

class InputState
{
public:
    void beginFrame() noexcept;
    void onKey(KeyCode key, KeyState action) noexcept;
    void onMouseButton(MouseButton button, KeyState action) noexcept;
    void onMousePosition(double x, double y) noexcept;
    void onScroll(double x, double y) noexcept;
    void onFocus(bool focused) noexcept;

    ButtonState  key(KeyCode key) const noexcept;
    ButtonState  mouseButton(MouseButton button) const noexcept;
    PointerValue mousePosition() const noexcept;
    PointerValue mouseDelta() const noexcept;
    PointerValue scroll() const noexcept;
    bool         focused() const noexcept;
    bool         focusLost() const noexcept;
};
```

### 状态更新约定

1. **轮次与边沿**：
   - `beginFrame()` 清理上一轮的 `pressed`、`released`、`mouseDelta`、`scroll` 与 `focusLost`，保留 `down`、当前光标位置与焦点状态。`pollEvents()` 本身不会隐式重置状态。
   - `Press` 仅在按键从未按住变为按住时置位 `pressed`；`Release` 仅在结束按住时置位 `released`；`Repeat` 不生成新的 `pressed` 边沿。
   - 查询函数（`key()`、`mouseButton()` 等）均为只读访问，不消费状态；越界或 `Unknown` 查询安全返回全 `false`。
2. **坐标与增量**：
   - `onMousePosition(x, y)` 使用窗口客户区逻辑坐标；首次定位仅建立基准，后续位置差值累计到 `mouseDelta`。
   - `onScroll(x, y)` 在本轮内累加水平/垂直滚轮增量。
3. **焦点丢失处理**：
   - 初始焦点默认为 `true`，窗口创建时同步实际焦点。
   - 调用 `onFocus(false)` 失焦时：为所有当前处于 `down` 状态的键/按钮置位 `released` 并清零 `down`，清除 `pressed`、`mouseDelta` 与 `scroll`，重置指针定位基准并置位 `focusLost`。
   - 失焦期间忽略新的按键、按钮、移动与滚轮输入；同轮内失焦再恢复时 `focusLost()` 仍保持 `true`，以便上层及时取消悬空手势。

---

## 与应用层 UI 输入的协作

Runtime 的 `InputState` 只记录与 UI 无关的窗口原始状态；在 `app/common/` 中，[AppSession](../app/common.md) 与 `UiInputAdapter`（`app/common/ui_input.h`）在此基础上协调 ImGui 捕获与视口手势：

```text
Window::beginInputFrame() → Window::pollEvents() → update() → Renderer::beginUiFrame()
                                                                      │
                                       ┌──────────────────────────────┴──────────────────────────────┐
                                       ▼ (失焦 / 最小化 / 无效 extent)                               ▼ (正常帧)
                     Callbacks::cancelInteraction()                                      UiInputAdapter::consume()
                     (等待队列排空且键鼠释放后恢复中性帧)                                    → Callbacks::input()
```

- 正常帧中，应用读取 ImGui 本批次已消费的按键边沿与 UI 捕获标志，判断交互是归属面板控件还是场景视口。
- 当发生失焦、最小化或场景切换时，触发取消通知并要求在“ImGui 待处理输入队列排空 + 原始 `InputState` 与 ImGui 的关键键鼠全部释放”后进入中性帧，防止历史残余位移在恢复焦点时发生跳变。
