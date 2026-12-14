#include "app/editor/editor_resources.h"

#include <exception>

#include "runtime/core/log/logger.h"
#include "runtime/platform/window/window.h"
#include "runtime/resource/loader/texture_loader.h"
#include "runtime/resource/loader/texture_resource.h"

namespace Incubator::Editor
{
    std::unique_ptr<Resource::TextureResource> readEditorIcon(FileIO::FileIO& fileIO)
    {
        constexpr auto ICON_PATH = "app_icon.png";
        Resource::AssetSource source(fileIO, "editor_resources");
        if (!source.exists(ICON_PATH))
            return {};
        Resource::TextureLoader loader(source);
        auto icon = loader.load(Resource::ResourceId::fromPath(Resource::ResourceType::TEXTURE, ICON_PATH), ICON_PATH);
        return std::unique_ptr<Resource::TextureResource>(static_cast<Resource::TextureResource*>(icon.release()));
    }

    void applyEditorWindowIcon(FileIO::FileIO& fileIO, Window::Window& window)
    {
        try
        {
            if (const auto icon = readEditorIcon(fileIO))
                window.setIcon(icon->width(), icon->height(), icon->pixels());
            else
                Log::Registry::get("editor").debug("Editor window icon is missing: editor_resources/app_icon.png");
        }
        catch (const std::exception& error)
        {
            Log::Registry::get("editor").warn("Cannot set editor window icon 'editor_resources/app_icon.png': {}",
                                              error.what());
        }
    }
}  // namespace Incubator::Editor
