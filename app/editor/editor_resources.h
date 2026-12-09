#pragma once

#include <memory>

namespace Incubator::FileIO
{
    class FileIO;
}

namespace Incubator::Window
{
    class Window;
}

namespace Incubator::Resource
{
    class TextureResource;
}

namespace Incubator::Editor
{
    /// @brief 从编辑器专属部署目录加载应用图标并设置到当前窗口。
    void applyEditorWindowIcon(FileIO::FileIO& fileIO, Window::Window& window);
    /// @brief 读取部署目录中的品牌图标，缺少资源时返回空。
    std::unique_ptr<Resource::TextureResource> readEditorIcon(FileIO::FileIO& fileIO);
}
