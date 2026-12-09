#include "editor_resources.h"

#include <exception>

#include "runtime/core/log/logger.h"
#include "runtime/platform/window/window.h"
#include "runtime/resource/loader/texture_loader.h"
#include "runtime/resource/loader/texture_resource.h"

namespace Incubator::Editor
{
    void applyEditorWindowIcon(FileIO::FileIO& fileIO, Window::Window& window)
    {
        constexpr auto ICON_PATH = "app_icon.png";
        try
        {
            Resource::AssetSource source(fileIO, "editor_resources");
            if (!source.exists(ICON_PATH))
            {
                Log::Registry::get("editor").debug("Editor window icon is missing: editor_resources/{}", ICON_PATH);
                return;
            }
            Resource::TextureLoader loader(source);
            const auto icon = loader.load(Resource::ResourceId::fromPath(Resource::ResourceType::TEXTURE, ICON_PATH),
                                          ICON_PATH);
            const auto& texture = static_cast<const Resource::TextureResource&>(*icon);
            window.setIcon(texture.width(), texture.height(), texture.pixels());
        }
        catch (const std::exception& error)
        {
            Log::Registry::get("editor").warn("Cannot set editor window icon 'editor_resources/{}': {}",
                                              ICON_PATH, error.what());
        }
    }
}  // namespace Incubator::Editor
