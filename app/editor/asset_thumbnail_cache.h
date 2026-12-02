#pragma once

#include <functional>
#include <list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "runtime/render/renderer.h"

namespace Incubator
{
    namespace Model
    {
        class PreparedModel;
    }

    namespace Editor
    {
        enum class AssetThumbnailState { Missing, Ready, Failed };

        struct AssetThumbnailPreview
        {
            AssetThumbnailState state = AssetThumbnailState::Missing;
            uint64_t textureId = 0;
            Render::FrameExtent extent{};
        };

        struct AssetThumbnailImage
        {
            Render::GpuResources resources;
            AssetThumbnailPreview preview;
            std::vector<std::string> texturePaths;
        };

        /// @brief 缓存可见资产缩略图；每帧最多尝试生成一次。
        class AssetThumbnailCache
        {
        public:
            static constexpr size_t CAPACITY = 64;
            using Generate = std::function<std::optional<AssetThumbnailImage>()>;
            using Release = std::function<void(uint64_t)>;

            explicit AssetThumbnailCache(size_t capacity, Release release);
            ~AssetThumbnailCache();
            AssetThumbnailCache(const AssetThumbnailCache&) = delete;
            AssetThumbnailCache& operator=(const AssetThumbnailCache&) = delete;

            void beginFrame() noexcept;
            AssetThumbnailPreview request(std::string_view path, const Generate& generate);
            AssetThumbnailPreview find(std::string_view path) const;
            /// @brief 失效指定路径、关联贴图及依赖这些贴图的缩略图。
            void invalidate(std::string_view path, std::span<const std::string> texturePaths = {});
            void clear() noexcept;
            size_t size() const noexcept { return entries_.size(); }

        private:
            struct Entry
            {
                std::string key;
                AssetThumbnailImage image;
                bool usedThisFrame;
            };
            using Entries = std::list<Entry>;
            Entries::iterator remove(Entries::iterator entry) noexcept;

            size_t capacity_;
            Release release_;
            Entries entries_;
            std::unordered_set<std::string> failed_;
            bool attempted_ = false;
        };

        std::optional<AssetThumbnailImage> makeTextureThumbnail(Render::Renderer& renderer, std::string_view path);
        std::optional<AssetThumbnailImage> makeModelThumbnail(Render::Renderer& renderer,
                                                              const Model::PreparedModel& model);
    }  // namespace Editor
}  // namespace Incubator
