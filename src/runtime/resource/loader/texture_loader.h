#pragma once

#include "runtime/resource/asset_source.h"
#include "runtime/resource/loader/loader_base.h"

namespace Incubator
{
    namespace Resource
    {
        /// @brief 纹理加载器：将非隔行 8 位 PNG 或基线 JPEG 解码为 RGBA8 纹理（TextureResource），
        /// 并将 Radiance RGBE HDR 和受支持的浮点 KTX1 加载为 RGBA16F 纹理（FloatTextureResource）。
        /// @note 通过 FileIO 读取；失败时抛出异常，由 ResourceManager 记录一次日志并返回 nullptr。
        class TextureLoader final : public LoaderBase
        {
        public:
            /// @brief 构造绑定到指定资产源及资源槽位类型的纹理加载器。
            explicit TextureLoader(AssetSource& source, ResourceType resourceType = ResourceType::TEXTURE);

            std::unique_ptr<ResourceObject> load(const ResourceId& id, std::string_view virtualPath) override;

        private:
            AssetSource& source_;
            ResourceType resourceType_ = ResourceType::TEXTURE;
        };
    }  // namespace Resource
}  // namespace Incubator
