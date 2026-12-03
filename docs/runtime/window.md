# Window 窗口模块

Window 模块封装 GLFW 窗口的创建、尺寸查询、原始输入采集与生命周期管理，向引擎其他层暴露可 Mock 的平台无关抽象接口。Vulkan Surface 与 ImGui 后端接入分别由 Render 模块的 `GlfwSurface` 与 `ImGuiRenderer` 负责。

- **头文件**：`#include "runtime/platform/window/window.h"`（实现位于 `window.cpp`）
- **命名空间**：`Incubator::Window`

---

## 公开接口

### WindowDesc（创建描述符）

```cpp
struct WindowDesc
{
    std::string title = "Incubator";  // UTF-8 窗口标题
    int32_t width = 1280;             // 逻辑宽度
    int32_t height = 720;             // 逻辑高度
    bool resizable = true;            // 是否允许调整大小
    bool visible = true;              // 创建后是否立即可见
};
```

### Window 抽象基类与工厂

只可移动、禁止拷贝，调用方通过 `createPlatformWindow()` 取得 `std::unique_ptr<Window>`：

```cpp
class Window
{
public:
    virtual ~Window() = default;

    // 生命周期与事件
    virtual bool shouldClose() const = 0;
    virtual void setShouldClose(bool value) = 0;
    virtual void pollEvents() = 0;
    virtual void beginInputFrame() = 0;
    virtual const Input::InputState& input() const = 0;

    // 尺寸与状态查询
    virtual void getFramebufferSize(int& width, int& height) const = 0;
    virtual void getWindowSize(int& width, int& height) const = 0;
    virtual bool isIconified() const = 0;
    virtual float getContentScale() const = 0;
    virtual void setTitle(std::string_view title) = 0;
    virtual void* getNativeHandle() const = 0;
};

std::unique_ptr<Window> createPlatformWindow(const WindowDesc& desc);
```

| 接口 | 说明 |
|---|---|
| `pollEvents()` | 调用 `glfwPollEvents()` 分发窗口事件并填充内部 `InputState`，不会清空上一轮状态 |
| `beginInputFrame()` | 重置 `InputState` 瞬态边沿（`pressed`、`released`、`mouseDelta`、`scroll`、`focusLost`） |
| `getFramebufferSize()` | 返回物理像素尺寸（用于 Vulkan Swapchain 与视口渲染目标） |
| `getWindowSize()` | 返回窗口逻辑坐标尺寸（与鼠标位置及增量单位一致） |
| `getContentScale()` | 返回当前显示器 X 轴 DPI 缩放系数（用于 UI 字体与样式缩放） |
| `setTitle()` | 接收 UTF-8 字符串视图（支持非 NUL 结尾子串），更新窗口标题 |
| `getNativeHandle()` | 返回底层 `GLFWwindow*`（以 `void*` 封装），仅用于创建 Vulkan Surface 与集成 ImGui 后端 |

---

## 实现与生命周期约定

1. **GLFW 初始化与引用计数**：`WindowGlfw` 定义于 `window.cpp` 匿名命名空间内，使用共享引用计数管理 `glfwInit()` 与 `glfwTerminate()`——首个窗口创建时初始化 GLFW，最后一个窗口析构时自动终止，创建失败抛 `Error::Exception(IO)` 并回退引用计数。
2. **图形上下文**：创建窗口时强制设置 `GLFW_CLIENT_API = GLFW_NO_API`，不创建 OpenGL 上下文，专供 Vulkan Surface 绑定。
3. **错误日志**：GLFW 非致命错误回调绑定到 `Log::Registry::get("platform.window")`，以 `ERROR` 级别记录而不中断进程。
4. **所有权顺序**：Render 的 Surface 与 Swapchain 借用窗口句柄，因此应用退出时必须**先销毁 `Renderer`，再销毁 `Window`**。
5. **回调与 ImGui 链式共存**：`WindowGlfw` 创建时独占 GLFW `user pointer` 并安装键盘、鼠标按钮、光标位置、滚轮与焦点回调（同时保留文本输入字符回调通道）；ImGui GLFW 后端初始化后会自动链式调用原有回调，退出时恢复，使两方各自接收一次事件。

---

## 使用示例

```cpp
#include "runtime/core/error/error.h"
#include "runtime/platform/window/window.h"

try
{
    Incubator::Window::WindowDesc desc;
    desc.title = "Incubator Window";
    desc.width = 1920;
    desc.height = 1080;

    auto window = Incubator::Window::createPlatformWindow(desc);
    while (!window->shouldClose())
    {
        window->beginInputFrame();
        window->pollEvents();

        if (!window->isIconified())
        {
            int fbWidth = 0, fbHeight = 0;
            window->getFramebufferSize(fbWidth, fbHeight);
            // ... 驱动渲染
        }
    }
}
catch (const Incubator::Error::Exception& e)
{
    // 处理窗口创建失败
}
```
