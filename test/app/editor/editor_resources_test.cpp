#include "editor_test_fixture.h"

#include "app/editor/editor_resources.h"

namespace Incubator::Test
{
    TEST_F(EditorAppTest, EditorWindowIconIsLoadedFromTheSeparateResourceDirectory)
    {
        fs::copy(previous_ / "editor_resources", sandbox_ / "editor_resources", fs::copy_options::recursive);
        auto fileIO = FileIO::createPlatformFileIO();
        Resource::AssetSource assets(*fileIO);
        EXPECT_FALSE(assets.exists("app_icon.png"));
        EXPECT_FALSE(assets.exists("editor_resources/app_icon.png"));

        Window::WindowDesc desc;
        desc.visible = false;
        auto window = Window::createPlatformWindow(desc);
        const HWND native = glfwGetWin32Window(static_cast<GLFWwindow*>(window->getNativeHandle()));
        ASSERT_NE(native, nullptr);
        EXPECT_EQ(SendMessageW(native, WM_GETICON, ICON_BIG, 0), 0);
        Editor::applyEditorWindowIcon(*fileIO, *window);
        EXPECT_NE(SendMessageW(native, WM_GETICON, ICON_BIG, 0), 0);
    }
}  // namespace Incubator::Test
