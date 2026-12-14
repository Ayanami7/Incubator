#pragma once

#include <optional>

#include "app/common/viewport_input.h"
#include "runtime/resource/asset_source.h"
#include "runtime/scene/camera.h"

namespace Incubator::Editor
{
    enum class AssetType { All, Model, Texture, Hdri, Scene, Directory, Dependency, Other };

    /// @brief 将浏览器条目映射为显示和操作使用的类型。
    AssetType assetType(const Resource::AssetEntry& entry);

    /// @brief 按类型和名称筛选，类型筛选保留可导航的目录。
    bool matchesAssetFilter(const Resource::AssetEntry& entry, AssetType filter, std::string_view keyword);

    /// @brief 将屏幕逻辑坐标映射到视口内的世界落点；视口外返回空。
    /// @note 优先取有限距离内与地面的交点，否则取相机正前方。
    std::optional<glm::vec3> modelDropPosition(const Scene::Camera& camera, Render::FrameExtent extent,
                                               const App::ViewportRegion& region, Input::PointerValue screen);
}  // namespace Incubator::Editor
