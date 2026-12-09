#pragma once

namespace Incubator::FileIO
{
    class FileIO;
}

namespace Incubator::Window
{
    class Window;
}

namespace Incubator::Editor
{
    /// @brief 从编辑器专属部署目录加载应用图标并设置到当前窗口。
    void applyEditorWindowIcon(FileIO::FileIO& fileIO, Window::Window& window);
}
