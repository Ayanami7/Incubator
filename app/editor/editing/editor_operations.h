#pragma once

#include "app/editor/ui/editor_toasts.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/editor/editing/editor_alignment.h"
#include "app/editor/editing/editor_selection.h"
#include "runtime/model/model_manager.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/render/display.h"
#include "runtime/render/lighting.h"
#include "runtime/scene/scene_rebuild.h"

namespace Incubator::Editor
{
    /// @brief 一次资产重载替换的缓存变体、场景实体和历史快照数量。
    struct ModelReloadReport
    {
        size_t reloadedVariants = 0;
        size_t updatedEntities = 0;
        size_t updatedHistorySnapshots = 0;
        std::vector<std::string> affectedTexturePaths;
    };

    /// @brief 编辑历史时间线单步摘要（用于工具栏 Tooltip 与历史下拉跳转）。
    struct HistoryEntry
    {
        size_t stepIndex = 0;     ///< 0 为基线状态，undoStack 长度为当前所在步骤。
        std::string label;        ///< 语义化操作名称。
        uint64_t revision = 0;    ///< 该步骤对应的文档修订号。
        bool isCurrent = false;   ///< 是否为当前所处步骤。
        bool isSaved = false;     ///< 是否与已保存修订号一致。
    };

    /// @brief 组合选择状态并执行场景编辑与文件操作，维护文档脏状态与编辑历史，不持有场景或实体指针。
    /// @note 历史恢复和事务结束遇到其他场景的记录时返回 false，保留原记录。
    class EditorOperations
    {
    public:
        static constexpr size_t MAX_HISTORY = 64;

        void initialize(Render::Renderer& renderer)
        {
            renderer_ = &renderer;
            cache_ = std::make_unique<Model::ModelManager>(renderer);
        }

        Scene::EntityId selected() const noexcept
        {
            return selection_.selected();
        }
        std::span<const Scene::EntityId> selectedEntities() const noexcept
        {
            return selection_.selectedEntities();
        }
        bool isSelected(Scene::EntityId id) const noexcept { return selection_.isSelected(id); }
        void select(Scene::EntityId id)
        {
            selection_.select(id);
        }
        void selectMany(std::span<const Scene::EntityId> ids, Scene::EntityId primary)
        {
            selection_.selectMany(ids, primary);
        }
        void toggleSelection(Scene::EntityId id) { selection_.toggleSelection(id); }
        void addSelection(Scene::EntityId id) { selection_.addSelection(id); }
        void clearSelection() noexcept { selection_.clearSelection(); }
        void pruneMissing(const Scene::Scene& scene) { selection_.pruneMissing(scene); }

        bool addModel(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string_view path,
                      const Scene::Transform& transform = Scene::Transform{});
        /// @brief 以 PBR 模式准备并添加基础几何体模型，自动使其世界底面贴合 `y = 0` 并记 1 步撤销。
        bool addPrimitiveModel(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string_view path,
                               std::string_view entityName);
        /// @brief 创建一个无模型的空节点并选中，压入一条撤销记录。
        Scene::EntityId createEmpty(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                    std::string name = "Empty Object");
        /// @brief 按当前观察视角创建并选中游戏相机，首台相机自动设为主相机。
        Scene::EntityId createCamera(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        /// @brief 添加、编辑或移除相机，主相机切换与旧主标记清除合并为一步历史。
        /// @param camera 添加时仅场景首台相机自动设为主相机，忽略传入的 primary。编辑时采用传入值，空值移除组件。
        bool setEntityCamera(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                             std::optional<Scene::CameraComponent> camera);
        /// @brief 为实体挂载、替换或移除（传 nullopt）Lua 脚本引用；非法路径记录状态并返回 false。
        bool setEntityScript(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                             std::optional<std::string_view> path);
        /// @brief 创建一个带局部光源组件的实体并选中；满额时在创建前拒绝且不改状态。
        Scene::EntityId createLight(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                    Render::LocalLightType type, std::string name = {});
        /// @brief 为指定实体添加、替换或卸下（传入 nullptr）模型组件；等值不入栈。
        bool setEntityModel(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                            std::shared_ptr<const Model::PreparedModel> model);
        /// @brief 从资产路径准备模型并挂载/替换至指定实体；准备失败时不修改场景或历史。
        bool setEntityModelFromPath(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                                    std::string_view path, Model::PrepareOptions options = PREVIEW_OPTIONS);
        /// @brief 为指定实体挂载或编辑局部光源组件；参数非法或超限拒绝且不改状态，等值不入栈。
        bool setEntityLight(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                            const Scene::LightComponent& light);
        /// @brief 移除指定实体的局部光源组件，保留实体、模型与层级。
        bool removeEntityLight(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id);
        bool rename(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string name);
        bool setVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool visible);
        /// @brief 统一设置选中实体的可见性，有实际修改时记为一次编辑。
        bool setSelectedVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool visible);
        /// @brief 显示场景内全部隐藏实体并折叠为单步撤销；无隐藏实体时不入栈、不置脏。
        bool showAll(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        bool setVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id, bool visible);
        /// @brief 为选中实体切换模型准备着色模式，成功替换后压入一条撤销记录；失败保留原模型与历史。
        bool setEntityShading(Scene::Scene& scene, const std::array<float, 4>& clearColor, Render::ShadingMode shading);
        /// @brief 为全部持有模型的选中实体批量切换着色模式并折叠为单步撤销；失败时保持原场景与历史。
        bool setSelectedShading(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                Render::ShadingMode shading);
        /// @brief 为选中实体批量重置局部位置、旋转或缩放，折叠为单步撤销；无变化时不入栈。
        bool resetSelectedTransform(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool resetPosition,
                                    bool resetRotation, bool resetScale);
        /// @brief 为选中实体指定源材质槽设置 PBR 覆盖，按需构建独立 GPU 材质并支持连续事务或单步历史。
        bool setMaterialOverride(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                 const Scene::MaterialOverride& overrideValue);
        /// @brief 重置选中实体指定源材质槽的覆盖并恢复源材质，压入一条撤销记录。
        bool resetMaterialOverride(Scene::Scene& scene, const std::array<float, 4>& clearColor, uint32_t materialSlot);
        /// @brief 清除选中实体全部材质槽覆盖并恢复源材质，压入一条撤销记录。
        bool resetAllMaterialOverrides(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        /// @brief 设置或解除实体父级（保留局部变换）；成功变更时压入一条撤销记录，无变化或拒绝不入栈。
        bool setParent(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                       Scene::EntityId parent);
        bool setTransform(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::Transform transform);
        /// @brief 批量应用局部变换更新并折叠为单条撤销记录；无实际变更时不入栈、不置脏。
        bool applyTransforms(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                             std::span<const TransformUpdate> updates, std::string statusMessage = {});
        Scene::EntityId duplicate(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        /// @brief 复制选中集合并保持集合内父子关系，返回主选中的副本。
        Scene::EntityId duplicateSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        bool remove(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        /// @brief 自底向上删除可删除的选中实体，保护仍有子级的实体。
        bool removeSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        bool clear(Scene::Scene& scene, const std::array<float, 4>& clearColor);

        /// @brief 打开空白未命名文档并重置文档编辑历史。
        void newDocument(Scene::Scene& scene, std::array<float, 4>& clearColor);
        /// @brief 切换项目前清空场景、编辑历史与模型缓存，释放全部旧项目 GPU/CPU 引用。
        void resetForProjectSwitch(Scene::Scene& scene, std::array<float, 4>& clearColor);
        bool setLighting(Scene::Scene& scene, const std::array<float, 4>& clearColor, Render::Lighting lighting);
        bool setDisplay(Scene::Scene& scene, const std::array<float, 4>& clearColor, Render::DisplaySettings display);
        bool setShadows(Scene::Scene& scene, const std::array<float, 4>& clearColor, Render::ShadowSettings shadows);
        bool setIblEnabled(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool enabled);
        bool setFxaaEnabled(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool enabled);
        bool setEnvironmentPath(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string_view path);
        bool setClearColor(const Scene::Scene& scene, std::array<float, 4>& clearColor,
                           const std::array<float, 4>& newColor);

        bool canUndo() const noexcept
        {
            return !undoStack_.empty();
        }
        bool canRedo() const noexcept
        {
            return !redoStack_.empty();
        }
        /// @brief 当前是否处于连续编辑事务中。
        bool inTransaction() const noexcept
        {
            return transaction_.has_value();
        }
        /// @brief 开始一次连续编辑事务，采集起始场景与背景色快照；若已在事务中则保持当前起始快照。
        void beginTransaction(const Scene::Scene& scene, const std::array<float, 4>& clearColor,
                              std::string label = "Edit");
        /// @brief 提交当前连续编辑事务；若状态相对起始快照发生变化则压入 1 条撤销记录，未变化则静默丢弃。
        bool commitTransaction(const Scene::Scene& scene, const std::array<float, 4>& clearColor,
                               std::string label = {});
        /// @brief 取消当前连续编辑事务并回滚场景与背景色到起始快照，不产生历史记录且不修改 revision。
        bool cancelTransaction(Scene::Scene& scene, std::array<float, 4>& clearColor);
        /// @brief 撤销最近一次历史记录并还原 Scene、clearColor、选中集合及主选中。
        bool undo(Scene::Scene& scene, std::array<float, 4>& clearColor);
        /// @brief 重做最近一次被撤销的记录并还原 Scene、clearColor、选中集合及主选中。
        bool redo(Scene::Scene& scene, std::array<float, 4>& clearColor);
        /// @brief 返回即将被撤销的操作名称；无撤销记录时返回空视图。
        std::string_view undoLabel() const noexcept;
        /// @brief 返回即将被重做的操作名称；无重做记录时返回空视图。
        std::string_view redoLabel() const noexcept;
        /// @brief 按时间顺序返回基线与全部可撤销/可重做历史步骤摘要。
        std::vector<HistoryEntry> historyEntries() const;
        /// @brief 跳转至指定历史步骤（`0` 为最早基线），自动复用撤销/重做并同步脏状态。
        bool jumpToHistory(Scene::Scene& scene, std::array<float, 4>& clearColor, size_t targetStepIndex);

        bool save(FileIO::FileIO& file, const Scene::Scene& scene, const std::array<float, 4>& color,
                  std::string_view path);

        /// @brief 重建成功后返回新场景，清空编辑历史并重置脏状态基线；失败保留原历史、选择及文件关联。
        std::optional<Scene::RebuiltScene> load(FileIO::FileIO& file, std::string_view path, bool rethrow = false);

        bool isDirty() const noexcept
        {
            return !savedRevision_.has_value() || currentRevision_ != *savedRevision_;
        }
        /// @brief 返回当前文档的编辑修订号。
        uint64_t currentRevision() const noexcept { return currentRevision_; }
        size_t cachedModels() const
        {
            return cache_->size();
        }
        size_t collectUnusedModels();
        /// @brief 重读指定资产，原地更新缓存、场景和编辑历史，保留文档修订号。
        /// @return 失败时为空，路径未缓存时返回计数均为零的报告。
        std::optional<ModelReloadReport> reloadModel(Scene::Scene& scene, std::string_view virtualPath);
        /// @brief 借用已缓存的预览变体，或在缓存外临时准备缩略图所需的模型。
        std::shared_ptr<const Model::PreparedModel> thumbnailModel(std::string_view virtualPath);
        const std::string& currentFile() const
        {
            return currentFile_;
        }
        const std::string& message() const
        {
            return message_;
        }
        bool messageError() const
        {
            return messageError_;
        }
        /// @brief 更新编辑器状态栏消息。
        void setStatus(std::string message, bool error = false);
        /// @brief 更新状态并将反馈交给当前会话的通知接收方。
        void setStatus(std::string message, NoticeLevel level);
        void setNoticeSink(std::function<void(NoticeLevel, std::string_view)> sink);

    private:
        struct HistorySnapshot
        {
            uint64_t owner;
            std::vector<Scene::EntitySnapshot> entities;
            Render::Lighting lighting{};
            Render::DisplaySettings display{};
            Render::ShadowSettings shadows = Scene::defaultSceneShadows();
            bool iblEnabled = false;
            bool fxaaEnabled = false;
            std::string environmentPath;
            std::array<float, 4> clearColor{0.12f, 0.16f, 0.22f, 1.0f};
            EditorSelection selection;
            uint64_t revision = 0;
            std::string label;
        };

        HistorySnapshot captureSnapshot(const Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                        uint64_t revision, std::string label = {}) const;
        void pushUndoSnapshot(HistorySnapshot before, std::string label = "Edit");
        void applySnapshot(Scene::Scene& scene, std::array<float, 4>& clearColor, const HistorySnapshot& snapshot);
        void resetDocumentHistory(std::string_view path);
        static std::string logPath(std::string_view path);

        static constexpr Model::PrepareOptions PREVIEW_OPTIONS{
            Render::TextureMipMode::FullChain,
            {Render::TextureFilter::Linear, Render::TextureFilter::Linear, Render::MipFilter::Linear},
            Render::ShadingMode::Lambert};
        EditorSelection selection_;
        Render::Renderer* renderer_ = nullptr;
        std::unique_ptr<Model::ModelManager> cache_;
        std::string currentFile_;
        std::string message_;
        bool messageError_ = false;
        std::function<void(NoticeLevel, std::string_view)> noticeSink_;
        std::vector<HistorySnapshot> undoStack_;
        std::vector<HistorySnapshot> redoStack_;
        std::optional<HistorySnapshot> transaction_;
        uint64_t initialRevision_ = 0;
        uint64_t currentRevision_ = 0;
        uint64_t nextRevision_ = 1;
        std::optional<uint64_t> savedRevision_ = 0;
    };
}  // namespace Incubator::Editor
