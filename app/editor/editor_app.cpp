#include "app/editor/editor_app.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <commdlg.h>
#include <objbase.h>
#include <shobjidl.h>
#ifdef ERROR
#undef ERROR
#endif
#include <imgui.h>

#include <array>
#include <utility>

#include "app/common/startup_config.h"
#include "app/editor/ui/editor_view.h"
#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"

namespace Incubator::Editor
{
    EditorApp::EditorApp(App::SessionOptions options, std::unique_ptr<FileIO::FileIO> fileIO,
                         std::optional<std::filesystem::path> userConfigDirectory)
        : userConfig_(prepareUserConfigLayout(
              userConfigDirectory ? *userConfigDirectory : defaultUserConfigDirectory())),
          thumbnails_(AssetThumbnailCache::CAPACITY, [this](uint64_t id) { renderer().unregisterUiTexture(id); }),
          session_("EditorApp", options, std::move(fileIO))
    {
        if (!userConfig_.warning.empty())
            Log::Registry::get("editor").warn("{}", userConfig_.warning);
        session_.setGpuCleanup([this] { thumbnails_.clear(); });
    }

    EditorApp::EditorApp(App::SessionOptions options, std::filesystem::path userConfigDirectory)
        : EditorApp(std::move(options), FileIO::createPlatformFileIO(), std::move(userConfigDirectory))
    {}

    std::optional<std::filesystem::path> EditorApp::pickExternalModelFile()
    {
        std::array<wchar_t, 32768> path{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = glfwGetWin32Window(static_cast<GLFWwindow*>(window().getNativeHandle()));
        dialog.lpstrFilter = L"Model files (*.gltf;*.glb;*.obj)\0*.gltf;*.glb;*.obj\0";
        dialog.lpstrFile = path.data();
        dialog.nMaxFile = static_cast<DWORD>(path.size());
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (GetOpenFileNameW(&dialog))
            return std::filesystem::path(path.data());
        if (const DWORD error = CommDlgExtendedError())
            throw Error::Exception(Error::Code::IO, fmt::format("Cannot open model file picker (error: {})", error));
        return std::nullopt;
    }

    std::optional<std::filesystem::path> EditorApp::pickScreenshotSavePath()
    {
        std::array<wchar_t, 32768> path{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = glfwGetWin32Window(static_cast<GLFWwindow*>(window().getNativeHandle()));
        dialog.lpstrFilter = L"PNG image (*.png)\0*.png\0";
        dialog.lpstrDefExt = L"png";
        dialog.lpstrFile = path.data();
        dialog.nMaxFile = static_cast<DWORD>(path.size());
        dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (GetSaveFileNameW(&dialog))
            return std::filesystem::path(path.data());
        if (const DWORD error = CommDlgExtendedError())
            throw Error::Exception(Error::Code::IO, fmt::format("Cannot open screenshot save picker (error: {})", error));
        return std::nullopt;
    }

    void EditorApp::rebindProjectAssetRoot(const std::filesystem::path& projectAssetRoot)
    {
        thumbnails_.clear();
        session_.rebindProjectAssetRoot(projectAssetRoot);
    }

    std::optional<std::filesystem::path> EditorApp::pickDirectory(std::string_view title)
    {
        const HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        const bool shouldUninitialize = SUCCEEDED(initHr);
        if (FAILED(initHr) && initHr != RPC_E_CHANGED_MODE)
            throw Error::Exception(Error::Code::IO, fmt::format("Cannot initialize COM for folder picker ({:#x})",
                                                                static_cast<uint32_t>(initHr)));
        struct ComUninitGuard
        {
            bool active = false;
            ~ComUninitGuard()
            {
                if (active)
                    CoUninitialize();
            }
        } comGuard{shouldUninitialize};

        IFileOpenDialog* rawDialog = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&rawDialog));
        if (FAILED(hr) || !rawDialog)
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Cannot create folder picker dialog ({:#x})", static_cast<uint32_t>(hr)));
        struct DialogGuard
        {
            IFileOpenDialog* ptr = nullptr;
            ~DialogGuard()
            {
                if (ptr)
                    ptr->Release();
            }
        } dialogGuard{rawDialog};

        DWORD options = 0;
        if (SUCCEEDED(rawDialog->GetOptions(&options)))
            rawDialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);

        if (!title.empty())
        {
            const std::filesystem::path titlePath = Utils::Utf8::toFsPath(title);
            rawDialog->SetTitle(titlePath.c_str());
        }

        const HWND owner = glfwGetWin32Window(static_cast<GLFWwindow*>(window().getNativeHandle()));
        hr = rawDialog->Show(owner);
        if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return std::nullopt;
        if (FAILED(hr))
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Folder picker dialog failed ({:#x})", static_cast<uint32_t>(hr)));

        IShellItem* rawItem = nullptr;
        hr = rawDialog->GetResult(&rawItem);
        if (FAILED(hr) || !rawItem)
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Cannot read selected folder ({:#x})", static_cast<uint32_t>(hr)));
        struct ItemGuard
        {
            IShellItem* ptr = nullptr;
            ~ItemGuard()
            {
                if (ptr)
                    ptr->Release();
            }
        } itemGuard{rawItem};

        PWSTR rawPath = nullptr;
        hr = rawItem->GetDisplayName(SIGDN_FILESYSPATH, &rawPath);
        if (FAILED(hr) || !rawPath)
            throw Error::Exception(Error::Code::IO,
                                   fmt::format("Cannot read selected folder path ({:#x})", static_cast<uint32_t>(hr)));
        struct PathGuard
        {
            PWSTR ptr = nullptr;
            ~PathGuard()
            {
                if (ptr)
                    CoTaskMemFree(ptr);
            }
        } pathGuard{rawPath};

        return std::filesystem::path(rawPath);
    }

    void EditorApp::sceneViewport(const char* title, bool* open, const std::function<void()>& header,
                                  const std::function<void()>& afterImage)
    {
        session_.requireOpen();
        if (open && !*open)
            return;
        ImGui::SetNextWindowPos({380, 12}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({800, 600}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin(title, open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) &&
            (!open || *open))
        {
            if (header)
                header();
            session_.drawSceneImage();
            if (afterImage && session_.sceneExtent().width && session_.sceneExtent().height)
                afterImage();
        }
        ImGui::End();
    }

    void EditorApp::run()
    {
        run(makeCallbacks(App::DEFAULT_STARTUP_SCENE));
    }

    void EditorApp::run(Callbacks callbacks)
    {
        session_.run(*this, callbacks);
    }
}  // namespace Incubator::Editor
