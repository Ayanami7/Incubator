#include "app/editor/assets/asset_thumbnail_cache.h"

#include <algorithm>
#include <glm/gtc/quaternion.hpp>
#include <iterator>
#include <utility>

#include "app/common/orbit_camera.h"
#include "runtime/model/prepared_model.h"
#include "runtime/resource/loader/texture_resource.h"
#include "runtime/resource/resource_manager.h"

namespace Incubator::Editor
{
    namespace
    {
        constexpr uint32_t THUMBNAIL_SIZE = 128;

        Resource::TextureResource downsample(const Resource::TextureResource& source)
        {
            const auto largest = std::max(source.width(), source.height());
            const auto width = std::max(1u, source.width() * THUMBNAIL_SIZE / largest);
            const auto height = std::max(1u, source.height() * THUMBNAIL_SIZE / largest);
            std::vector<uint8_t> pixels(size_t(width) * height * 4);
            for (uint32_t y = 0; y < height; ++y)
            {
                const auto top = y * source.height() / height;
                const auto bottom = (y + 1) * source.height() / height;
                for (uint32_t x = 0; x < width; ++x)
                {
                    const auto left = x * source.width() / width;
                    const auto right = (x + 1) * source.width() / width;
                    std::array<uint64_t, 4> sum{};
                    for (auto sy = top; sy < bottom; ++sy)
                    {
                        for (auto sx = left; sx < right; ++sx)
                        {
                            const auto* pixel = &source.pixels()[(size_t(sy) * source.width() + sx) * 4];
                            // 按覆盖度平均颜色，避免透明像素的颜色渗入边缘。
                            for (size_t channel = 0; channel < 3; ++channel)
                                sum[channel] += pixel[channel] * pixel[3];
                            sum[3] += pixel[3];
                        }
                    }
                    auto* pixel = &pixels[(size_t(y) * width + x) * 4];
                    if (sum[3])
                        for (size_t channel = 0; channel < 3; ++channel)
                            pixel[channel] = static_cast<uint8_t>((sum[channel] + sum[3] / 2) / sum[3]);
                    const auto samples = (right - left) * (bottom - top);
                    pixel[3] = static_cast<uint8_t>((sum[3] + samples / 2) / samples);
                }
            }
            return Resource::TextureResource({}, width, height, std::move(pixels));
        }
    }  // namespace

    AssetThumbnailCache::AssetThumbnailCache(size_t capacity, Release release)
        : capacity_(capacity), release_(std::move(release))
    {}

    AssetThumbnailCache::~AssetThumbnailCache()
    {
        clear();
    }

    void AssetThumbnailCache::beginFrame() noexcept
    {
        attempted_ = false;
        for (auto& entry : entries_)
            entry.usedThisFrame = false;
    }

    AssetThumbnailPreview AssetThumbnailCache::request(std::string_view path, const Generate& generate)
    {
        auto key = Resource::canonicalizeResourceKey(path);
        if (key.empty() || failed_.contains(key))
            return {AssetThumbnailState::Failed};
        const auto it = std::ranges::find(entries_, key, &Entry::key);
        if (it != entries_.end())
        {
            it->usedThisFrame = true;
            entries_.splice(entries_.begin(), entries_, it);
            return it->image.preview;
        }
        if (attempted_ || capacity_ == 0 || (entries_.size() == capacity_ && entries_.back().usedThisFrame))
            return {};
        attempted_ = true;
        if (auto image = generate())
        {
            if (entries_.size() == capacity_)
                remove(std::prev(entries_.end()));
            entries_.push_front({std::move(key), std::move(*image), true});
            return entries_.front().image.preview;
        }
        failed_.insert(std::move(key));
        return {AssetThumbnailState::Failed};
    }

    AssetThumbnailPreview AssetThumbnailCache::find(std::string_view path) const
    {
        const auto key = Resource::canonicalizeResourceKey(path);
        if (const auto it = std::ranges::find(entries_, key, &Entry::key); it != entries_.end())
            return it->image.preview;
        if (failed_.contains(key))
            return {AssetThumbnailState::Failed};
        return {};
    }

    void AssetThumbnailCache::invalidate(std::string_view path, std::span<const std::string> texturePaths)
    {
        auto key = Resource::canonicalizeResourceKey(path);
        std::unordered_set<std::string> keys{key};
        for (const auto& related : texturePaths)
            keys.insert(Resource::canonicalizeResourceKey(related));
        if (const auto it = std::ranges::find(entries_, key, &Entry::key); it != entries_.end())
            keys.insert(it->image.texturePaths.begin(), it->image.texturePaths.end());
        for (auto it = entries_.begin(); it != entries_.end();)
        {
            const auto affected = [&](const auto& dependency) { return keys.contains(dependency); };
            if (affected(it->key) || std::ranges::any_of(it->image.texturePaths, affected))
                it = remove(it);
            else
                ++it;
        }
        for (const auto& affected : keys)
            failed_.erase(affected);
    }

    void AssetThumbnailCache::clear() noexcept
    {
        while (!entries_.empty())
            remove(entries_.begin());
        failed_.clear();
    }

    AssetThumbnailCache::Entries::iterator AssetThumbnailCache::remove(Entries::iterator entry) noexcept
    {
        release_(entry->image.preview.textureId);
        return entries_.erase(entry);
    }

    std::optional<AssetThumbnailImage> makeTextureThumbnail(Render::Renderer& renderer, std::string_view path)
    {
        const auto held = Resource::ResourceManager::instance().hold<Resource::TextureResource>(
            Resource::ResourceType::TEXTURE, path);
        const auto* source = held.get<Resource::TextureResource>();
        if (!source)
            return std::nullopt;
        const auto upload = [&](const Resource::TextureResource& image) {
            auto resources = renderer.createResources();
            // ImGui 直接在显示目标混合，保留源图的 sRGB 编码字节。
            const auto texture = renderer.createTexture(resources, image, Render::TextureMipMode::BaseLevel,
                                                        Render::TextureColorSpace::Linear);
            return AssetThumbnailImage{std::move(resources),
                                       {AssetThumbnailState::Ready, renderer.registerUiTexture(texture),
                                        {image.width(), image.height()}},
                                       {}};
        };
        if (std::max(source->width(), source->height()) > THUMBNAIL_SIZE)
            return upload(downsample(*source));
        return upload(*source);
    }

    std::optional<AssetThumbnailImage> makeModelThumbnail(Render::Renderer& renderer, const Model::PreparedModel& model)
    {
        constexpr Render::FrameExtent extent{THUMBNAIL_SIZE, THUMBNAIL_SIZE};
        const auto facing = glm::quatLookAtRH(glm::normalize(glm::vec3{-1, -0.8f, -1}), glm::vec3{0, 1, 0});
        Scene::Camera camera({0, 0, 0}, facing, {});
        if (!App::OrbitCamera{}.focus(camera, model.bounds(), extent))
            return std::nullopt;
        Render::FrameInput frame{extent, camera.matrices(extent), model.draws()};
        frame.lighting.direction = {-0.7f, -1.0f, -0.6f};
        frame.lighting.intensity = 1.6f;
        frame.lighting.ambient = 0.35f;
        auto resources = renderer.createResources();
        const auto texture = renderer.renderThumbnail(resources, frame, {0.16f, 0.17f, 0.20f, 1.0f}, extent);
        if (!texture)
            return std::nullopt;
        auto dependencies = model.texturePaths();
        return AssetThumbnailImage{std::move(resources),
                                   {AssetThumbnailState::Ready, renderer.registerUiTexture(*texture), extent},
                                   std::move(dependencies)};
    }
}  // namespace Incubator::Editor
