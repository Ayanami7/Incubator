#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "runtime/ecs/registry.h"
#include "runtime/render/display.h"
#include "runtime/render/lighting.h"
#include "runtime/render/shadow.h"
#include "runtime/scene/camera.h"
#include "runtime/scene/entity.h"

namespace Incubator::Scene
{
    /// @brief 生成与 1.0–1.4 旧应用启动状态一致的场景默认阴影设置（开启方向光阴影，depthBias = 0.003）。
    inline constexpr Render::ShadowSettings defaultSceneShadows() noexcept
    {
        Render::ShadowSettings settings{};
        settings.enabled = true;
        settings.depthBias = 0.003f;
        return settings;
    }

    /// @brief 规范化相对资产虚拟路径，空串表示内置棚拍环境，路径非法时抛 CONFIG。
    std::string normalizeEnvironmentPath(std::string_view path);
    /// @brief 由线段查询得到的实体 ID 和 [0, 1] 命中参数；值不持有实体。
    struct PickHit
    {
        EntityId id;
        double parameter;
    };

    /// @brief 运行场景及可选目标在副本中的新身份。
    struct PlaySceneCopy
    {
        std::unique_ptr<Scene> scene;
        EntityId target;  ///< 未指定源目标时为无效 ID。
    };

    /// @brief 扁平、单线程的逻辑场景。
    /// @note 共享 PreparedModel 不会转移 GPU 资源的所有权。实体视图仅供当前读取，修改后须重新查询。
    class Scene
    {
    public:
        Scene();
        Scene(const Scene&) = delete;
        Scene& operator=(const Scene&) = delete;
        Scene(Scene&&) = delete;
        Scene& operator=(Scene&&) = delete;

        /// @brief 创建独立的运行场景，保留实体顺序与层级，共享已准备的模型和覆盖材质。
        /// @param target 可选的源实体 ID，用于在副本中定位同一对象。
        /// @return 拥有全新实体身份和快照归属的场景及映射后的目标 ID。
        /// @throws Error::Exception 指定的目标不属于当前场景或已被删除时抛出 CONFIG。
        PlaySceneCopy cloneForPlay(std::optional<EntityId> target = std::nullopt) const;

        /// @brief 在场景中创建实体。
        /// @param model 实体使用的模型；为空时仍会创建有效的逻辑实体。
        /// @param transform 实体的初始变换。
        /// @param visible 实体的初始可见状态。
        /// @param name 自有 UTF-8 名称；允许空名和重名，不含 NUL。
        /// @return 新实体的场景内标识。实体删除、清空或销毁后，该 ID 不会复用。
        EntityId createEntity(std::shared_ptr<const Model::PreparedModel> model = {}, Transform transform = Transform{},
                              bool visible = true, std::string name = {});

        /// @brief 复制单个实体及其组件，保留父级，清除副本相机的主标记。
        /// @return 新实体 ID；源 ID 无效时返回无效 ID。
        /// @note 结构变化后必须重新获取实体视图；不会加载或准备模型。
        EntityId duplicateEntity(EntityId id);

        /// @brief 用于校验整份历史快照的场景归属，空场景也有效。仅限进程内比较。
        uint64_t snapshotOwner() const noexcept { return snapshotOwner_; }

        /// @brief 按创建顺序捕获所有实体的自有快照，供编辑历史保存。
        /// @note 快照共享已准备的资源，不依赖场景实体的借用期，不包含相机或环境设置。
        std::vector<EntitySnapshot> captureEntities() const;

        /// @brief 按快照顺序完整替换当前场景实体列表并保留原有 EntityId 与父子关系。
        /// @param entities 本场景捕获的实体快照，允许重排，禁止替换 ID 或混入其他场景的记录。
        /// @throws Error::Exception 校验失败时抛出 CONFIG，且不改变原实体列表。
        /// @note 常规 createEntity/duplicateEntity 不会复用已删除实体 ID；本接口仅用于编辑历史恢复既有实体身份，
        /// 不改变 ID 分配进度。结构变化后必须重新获取实体视图。
        void restoreEntities(std::span<const EntitySnapshot> entities);

        /// @brief 返回当前存活的实体数量。
        size_t entityCount() const;
        /// @brief 按创建顺序从零开始借用实体。
        /// @throws std::out_of_range 索引大于或等于 entityCount()。
        EntityView entityAt(size_t index) const;
        /// @brief 按 ID 借用实体，无效、外部或已删除的 ID 返回 std::nullopt。有效实体可以没有模型。
        std::optional<EntityView> lookup(EntityId id) const;

        bool setTransform(EntityId id, Transform transform);
        bool setVisible(EntityId id, bool visible);
        /// @brief 修改名称；无效 ID 返回 false，非法名称抛 CONFIG 并保留原值。
        bool setName(EntityId id, std::string name);
        /// @brief 替换实体模型；若更换为不同模型则清理原有材质覆盖。
        bool setModel(EntityId id, std::shared_ptr<const Model::PreparedModel> model);
        /// @brief 原地提交已准备的重载模型及覆盖，保留实体的其他字段。
        /// @param id 已存在的实体标识。
        /// @param model 替换后的模型。
        /// @param overrides 已针对新模型验证并准备的材质覆盖，按源槽位排序。
        /// @return 实体不存在时返回 false，其余情况提交成功。
        bool setReloadedModel(EntityId id, std::shared_ptr<const Model::PreparedModel> model,
                              std::vector<EntityMaterialOverride> overrides) noexcept;
        /// @brief 为实体指定源模型材质槽设置或更新 PBR 覆盖；需要有效模型且槽位支持 PBR。
        bool setMaterialOverride(EntityId id, MaterialOverride overrideValue,
                                 std::shared_ptr<const Model::PreparedMaterialOverride> compiled = {});
        /// @brief 移除实体指定源材质槽的显式覆盖并恢复源材质。
        bool clearMaterialOverride(EntityId id, uint32_t materialSlot);
        /// @brief 清除实体的全部材质覆盖。
        bool clearMaterialOverrides(EntityId id);
        /// @brief 返回当前已挂载的局部光源组件数量（包含隐藏与禁用实体）。
        size_t lightCount() const noexcept;
        /// @brief 判断当前场景是否还能再挂载指定数量的局部光源组件。
        bool canAddLights(size_t count) const noexcept;
        /// @brief 为实体挂载或更新局部光源组件；无效 ID 返回 false，参数非法或超限抛 CONFIG 并保留原状态。
        bool setLight(EntityId id, LightComponent light);
        /// @brief 移除实体的局部光源组件；无效 ID 或未挂载时返回 false，不影响模型与实体层级。
        bool removeLight(EntityId id);

        /// @brief 挂载或更新相机。设为主相机时取消其他主标记，传 false 仅取消自身标记。
        /// @return 实体不存在时返回 false，投影无效时抛 CONFIG 并保留原状态。
        bool setCameraComponent(EntityId id, CameraComponent camera);
        /// @brief 卸下相机，不自动指定其他主相机。实体或相机不存在时返回 false。
        bool removeCameraComponent(EntityId id);
        /// @brief 按层级解析主相机的世界位姿与投影。无主相机时返回空，不修改观察相机。
        std::optional<Camera> primaryCamera() const;
        /// @brief 挂载或替换实体的 Lua 脚本引用（规范化路径）；实体不存在返回 false，非法路径抛 CONFIG 并保留原值。
        bool setScriptComponent(EntityId id, std::string_view path);
        /// @brief 移除实体的脚本引用；实体或脚本不存在时返回 false。
        bool removeScriptComponent(EntityId id);
        /// @brief 设置或解除实体的父级（传入无效 EntityId 表示解除挂接），保留局部 Transform。
        /// @return 实体或非空父级不存在、自挂接或形成循环时返回 false 且保持原关系；重复设置同一父级返回 true。
        bool setParent(EntityId id, EntityId parent);
        /// @brief 查询实体是否拥有直接子级。
        bool hasChildren(EntityId id) const;
        /// @brief 按需计算实体的世界变换矩阵（parentWorld * localMatrix）；实体不存在时返回 std::nullopt。
        std::optional<glm::mat4> worldMatrix(EntityId id) const;
        /// @brief 复用本场景当前有效视图中的局部变换和父级，计算世界矩阵。
        glm::mat4 worldMatrix(const EntityView& entity) const;
        /// @brief 按需计算实体含自身的世界旋转（双精度四元数父乘子累乘并归一化）；实体不存在时返回 std::nullopt。
        std::optional<glm::dquat> worldRotation(EntityId id) const;
        /// @brief 复用本场景当前有效视图中的局部变换和父级，计算含自身的世界旋转。
        glm::dquat worldRotation(const EntityView& entity) const;
        /// @brief 删除实体；实体不存在或拥有直接子级时返回 false。
        bool destroyEntity(EntityId id);
        /// @brief 清除实体和模型持有，保留相机、光照、显示设置、阴影、环境路径与渲染开关。
        void clear();

        /// @brief 以世界空间线段查询可见模型的最近三角形命中，相同参数按实体创建顺序。
        /// @note 无拾取几何时使用世界 AABB 入盒参数；ID 在实体删除或场景销毁后失效。
        std::optional<PickHit> pick(const Math::LineSegment& segment) const;
        /// @brief 使用当前相机及图像内归一化位置进行近远裁剪范围拾取。
        std::optional<PickHit> pick(Render::FrameExtent extent, glm::vec2 position) const;

        const Camera& camera() const;
        void setCamera(Camera camera);

        /// @brief 只读借用当前光照值。
        const Render::Lighting& lighting() const;
        /// @brief 整体替换场景光照，保留输入方向的长度。
        /// @throws Error::Exception 光照无效时抛出 CONFIG，且不改变原值。
        void setLighting(Render::Lighting lighting);

        /// @brief 只读借用当前显示（色调映射与曝光）设置。
        const Render::DisplaySettings& display() const;
        /// @brief 整体替换场景显示设置。
        /// @throws Error::Exception 模式非法或曝光超出 [-8, +8] EV / 非有限时抛出 CONFIG，且不改变原值。
        void setDisplay(Render::DisplaySettings display);
        /// @brief 返回场景的规范化环境资产路径，空串选择内置棚拍环境。
        const std::string& environmentPath() const noexcept { return environmentPath_; }
        /// @brief 设置环境资产路径，按虚拟资源键规范化并拒绝绝对路径及越根路径。
        void setEnvironmentPath(std::string_view path);

        /// @brief 只读借用当前全局阴影设置。
        const Render::ShadowSettings& shadows() const noexcept
        {
            return shadows_;
        }
        /// @brief 整体替换全局阴影设置；参数非法时抛出 CONFIG 并保持原值。
        void setShadows(Render::ShadowSettings shadows);

        /// @brief 是否启用场景 PBR IBL 环境光照。
        bool iblEnabled() const noexcept
        {
            return iblEnabled_;
        }
        void setIblEnabled(bool enabled) noexcept
        {
            iblEnabled_ = enabled;
        }

        /// @brief 是否启用离屏视口 FXAA 抗锯齿。
        bool fxaaEnabled() const noexcept
        {
            return fxaaEnabled_;
        }
        void setFxaaEnabled(bool enabled) noexcept
        {
            fxaaEnabled_ = enabled;
        }

    private:
        // 整批恢复时一起替换组件和索引，公开顺序独立于组件池的交换删除。
        struct EntityStorage
        {
            ECS::Registry registry;
            std::unordered_map<uint64_t, ECS::Entity> handles;
            std::vector<EntityId> order;

            void append(EntitySnapshot entity);
            ECS::Entity handle(EntityId id) const noexcept;
            EntityView read(ECS::Entity handle) const;
        };
        EntityId createFromValues(EntitySnapshot entity);
        glm::mat4 composeWorld(const Transform& local, EntityId parent) const;
        glm::dquat composeWorldRotation(const Transform& local, EntityId parent) const;
        const uint64_t snapshotOwner_;
        EntityStorage storage_;
        Camera camera_;
        Render::Lighting lighting_{};
        Render::DisplaySettings display_{};
        Render::ShadowSettings shadows_ = defaultSceneShadows();
        bool iblEnabled_ = false;
        bool fxaaEnabled_ = false;
        std::string environmentPath_;
    };
}  // namespace Incubator::Scene
