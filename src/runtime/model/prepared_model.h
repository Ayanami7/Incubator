#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "runtime/core/error/error.h"
#include "runtime/core/math/aabb.h"
#include "runtime/model/model_reference.h"
#include "runtime/render/frame_input.h"
#include "runtime/render/gpu_resources.h"
#include "runtime/render/material.h"
#include "runtime/render/texture.h"
#include "runtime/resource/loader/model_resource.h"

namespace Incubator
{
    namespace Render
    {
        class Renderer;
    }

    namespace Model
    {
        class PreparedModel;

        /// @brief 准备模型中单个活跃材质槽的源索引与原始准备描述。
        struct PreparedMaterialSlot
        {
            uint32_t sourceMaterialIndex = 0;  ///< 对应 ModelResource::materials() 中的源材质槽索引。
            Render::MaterialDesc sourceDesc;   ///< 源材质描述，含共享贴图及材质覆盖继承的透明度、双面和自发光属性。
        };

        /// @brief 按独立资源组按需构建并持有的实体材质覆盖绑定；替换或销毁时仍受在途帧 Fence 保护。
        struct PreparedMaterialOverride
        {
            Render::GpuResources resources;
            Render::Material material;
        };

        /// @brief 单个绘制项用于精确拾取的局部几何及其模型空间变换。
        struct PreparedPickMesh
        {
            std::vector<glm::vec3> positions;  ///< 网格局部顶点位置。
            std::vector<uint32_t> indices;     ///< 每三个索引组成一个三角形。
            glm::mat4 modelMatrix;             ///< 包含源根节点的累积模型矩阵。
            Math::Aabb bounds;                 ///< 网格局部包围盒。
        };

        /// @brief 为 PreparedModel 指定源材质槽构建不可变覆盖材质，复用原模型贴图，由独立资源组持有。
        /// @throws Error::Exception 源槽位不存在、非 PBR 槽位或参数非法时抛出 RENDER。
        std::shared_ptr<const PreparedMaterialOverride> prepareMaterialOverride(
            Render::Renderer& renderer, const PreparedModel& model, uint32_t sourceMaterialIndex,
            const std::array<float, 3>& color, Render::MaterialParameterMode roughnessMode, float roughness,
            Render::MaterialParameterMode metallicMode, float metallic,
            std::optional<bool> doubleSided = std::nullopt);

        /// @brief 模型加载或重载失败，保留模型上下文与原始原因。
        class LoadError final : public Error::Exception
        {
        public:
            explicit LoadError(std::string message) : Error::Exception(Error::Code::RENDER, std::move(message)) {}
        };

        /// @brief 选择复用 CPU 资源或要求从磁盘重新读取。
        enum class ModelReadMode
        {
            ReuseCpu,
            ReloadFromDisk
        };

        /// @brief 通过资源门面准备可供场景使用的模型。
        /// @param renderer 已初始化且已准备场景着色器的 Renderer。
        /// @param virtualPath 虚拟模型路径。
        /// @param options 模型纹理的 mip、采样及着色配置。
        /// @param readMode 重读磁盘时，模型或本次使用的贴图存在 CPU 持有或载荷即拒绝准备。
        /// @return 可共享的不可变模型数据。
        /// @throws Error::Exception 加载或准备失败时抛出异常。
        /// @note 需要 MODEL/TEXTURE Loader 路由；成功释放本次 CPU 持有，失败同时释放本次未发布 GPU 资源。
        std::shared_ptr<const PreparedModel> prepareModel(Render::Renderer& renderer, std::string_view virtualPath,
                                                          PrepareOptions options = {},
                                                          ModelReadMode readMode = ModelReadMode::ReuseCpu);

        /// @brief 通过 shared_ptr 共享的不可变元数据、拾取几何和 GPU 资源组。
        /// @note 拾取几何为自有副本，准备结束即释放本次 ModelResource 持有。
        /// 最后模型持有结束后撤销本组 GPU 持有，在途帧另受 Fence 保护。
        /// 提取至提交期间须保留模型；Renderer 先关闭时 GPU 引用失效，模型晚析构安全。
        class PreparedModel final
        {
        public:
            /// @brief 返回准备时请求的来源路径与配置。
            const ModelReference& source() const noexcept
            {
                return source_;
            }
            const std::vector<Render::Mesh>& meshes() const noexcept
            {
                return meshes_;
            }
            const std::vector<Render::Material>& materials() const noexcept
            {
                return materials_;
            }
            /// @brief 返回各活跃材质槽的源索引与原始参数描述（与 materials() 一一对应）。
            const std::vector<PreparedMaterialSlot>& materialSlots() const noexcept
            {
                return materialSlots_;
            }
            /// @brief 按源模型材质槽索引查找已准备槽位；未找到返回空指针。
            const PreparedMaterialSlot* findMaterialSlot(uint32_t sourceMaterialIndex) const noexcept;
            const std::vector<Render::Texture>& textures() const noexcept
            {
                return textures_;
            }
            /// @brief 返回模型已使用的外部贴图虚拟路径，便于关联预览失效。
            const std::vector<std::string>& texturePaths() const noexcept
            {
                return texturePaths_;
            }
            const std::vector<Resource::ModelPart>& parts() const noexcept
            {
                return parts_;
            }
            const std::vector<Resource::ModelNode>& nodes() const noexcept
            {
                return nodes_;
            }
            uint32_t rootNode() const noexcept
            {
                return rootNode_;
            }
            /// @brief 返回按深度优先、父节点先于子节点排列的模型绘制项。
            /// @note 模型矩阵包含源根节点变换。
            const std::vector<Render::DrawItem>& draws() const noexcept
            {
                return draws_;
            }
            /// @brief 返回各绘制项对应的 materialSlots() 下标（与 draws() 一一对应）。
            const std::vector<uint32_t>& drawMaterialSlots() const noexcept
            {
                return drawMaterialSlots_;
            }

            /// @brief 返回各绘制项在模型空间（已含源节点变换）中的包围盒（与 draws() 一一对应）。
            const std::vector<std::optional<Math::Aabb>>& drawBounds() const noexcept
            {
                return drawBounds_;
            }

            /// @brief 返回与 draws() 一一对应的拾取几何，借用期与当前模型一致。
            const std::vector<PreparedPickMesh>& pickMeshes() const noexcept
            {
                return pickMeshes_;
            }

            /// @brief 返回包含源节点变换的模型整体边界。
            /// @note 不包含实例变换。绘制内容为空或无法计算边界时返回空值；调用方必须保留对应绘制项。
            const std::optional<Math::Aabb>& bounds() const noexcept
            {
                return bounds_;
            }

        private:
            friend std::shared_ptr<const PreparedModel> prepareModel(Render::Renderer&, std::string_view,
                                                                     PrepareOptions, ModelReadMode);
            explicit PreparedModel(ModelReference source) : source_(std::move(source)) {}

            ModelReference source_;
            Render::GpuResources resources_;
            std::vector<Render::Mesh> meshes_;
            std::vector<Render::Material> materials_;
            std::vector<PreparedMaterialSlot> materialSlots_;
            std::vector<Render::Texture> textures_;
            std::vector<std::string> texturePaths_;
            std::vector<Resource::ModelPart> parts_;
            std::vector<Resource::ModelNode> nodes_;
            uint32_t rootNode_ = 0;
            std::vector<Render::DrawItem> draws_;
            std::vector<uint32_t> drawMaterialSlots_;
            std::vector<std::optional<Math::Aabb>> drawBounds_;
            std::vector<PreparedPickMesh> pickMeshes_;
            std::optional<Math::Aabb> bounds_;
        };
    }  // namespace Model
}  // namespace Incubator
