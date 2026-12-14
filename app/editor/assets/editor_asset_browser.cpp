#include "app/editor/assets/editor_asset_browser.h"

#include <cmath>

#include "runtime/core/path/path.h"

namespace Incubator::Editor
{
    AssetType assetType(const Resource::AssetEntry& entry)
    {
        if (entry.kind == Resource::AssetKind::Directory)
            return AssetType::Directory;
        if (entry.kind == Resource::AssetKind::Model)
            return AssetType::Model;
        if (Path::hasExtension(entry.path, "hdr"))
            return AssetType::Hdri;
        if (entry.kind == Resource::AssetKind::Texture)
            return AssetType::Texture;
        if (Path::hasExtension(entry.path, "json"))
            return AssetType::Scene;
        if (entry.kind == Resource::AssetKind::Dependency)
            return AssetType::Dependency;
        return AssetType::Other;
    }

    bool matchesAssetFilter(const Resource::AssetEntry& entry, AssetType filter, std::string_view keyword)
    {
        const auto type = assetType(entry);
        if (type != AssetType::Directory && filter != AssetType::All && type != filter)
            return false;
        return keyword.empty() || Path::toLowerASCII(entry.name).find(Path::toLowerASCII(keyword)) != std::string::npos;
    }

    std::optional<glm::vec3> modelDropPosition(const Scene::Camera& camera, Render::FrameExtent extent,
                                               const App::ViewportRegion& region, Input::PointerValue screen)
    {
        if (region.size.x <= 0.0 || region.size.y <= 0.0)
            return std::nullopt;
        const glm::vec2 uv{(screen.x - region.origin.x) / region.size.x,
                           (screen.y - region.origin.y) / region.size.y};
        const auto ray = camera.viewportSegment(extent, uv);
        if (!ray)
            return std::nullopt;

        constexpr float MAX_GROUND_DISTANCE = 50.0f;
        constexpr float FALLBACK_DISTANCE = 5.0f;
        const auto span = ray->end - ray->start;
        if (std::abs(span.y) > glm::length(span) * 1e-5f)
        {
            const float t = -ray->start.y / span.y;
            if (t >= 0.0f && t <= 1.0f)
            {
                auto position = ray->start + t * span;
                if (glm::distance(camera.position(), position) <= MAX_GROUND_DISTANCE)
                {
                    position.y = 0.0f;
                    return position;
                }
            }
        }
        return camera.position() + camera.rotation() * glm::vec3(0.0f, 0.0f, -FALLBACK_DISTANCE);
    }
}  // namespace Incubator::Editor
