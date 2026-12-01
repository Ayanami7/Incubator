#pragma once

#include <algorithm>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "runtime/scene/scene.h"

namespace Incubator::Editor
{
    /// @brief 按实体标识执行选择和对象编辑，不持有场景或实体指针。
    class EditorSelection
    {
    public:
        Scene::EntityId selected() const noexcept { return primary_; }
        /// @brief 按选中顺序借用实体标识，修改选择后须重新获取。
        std::span<const Scene::EntityId> selectedEntities() const noexcept { return selectedIds_; }
        bool isSelected(Scene::EntityId id) const noexcept
        {
            return std::ranges::find(selectedIds_, id) != selectedIds_.end();
        }
        /// @brief 用单个实体替换选择，无效标识清空选择。
        void select(Scene::EntityId id)
        {
            if (id.valid())
            {
                selectedIds_.assign(1, id);
                primary_ = id;
            }
            else
                clearSelection();
        }
        /// @brief 按首次出现的顺序替换选择。主选中不在集合时，使用最后一个选中实体。
        void selectMany(std::span<const Scene::EntityId> ids, Scene::EntityId primary)
        {
            EditorSelection replacement;
            replacement.selectedIds_.reserve(ids.size());
            for (const auto id : ids)
                replacement.addSelection(id);
            if (replacement.isSelected(primary))
                replacement.primary_ = primary;
            *this = std::move(replacement);
        }
        /// @brief 追加尚未选中的有效实体，并将其设为主选中。
        void addSelection(Scene::EntityId id)
        {
            if (id.valid() && !isSelected(id))
            {
                selectedIds_.push_back(id);
                primary_ = id;
            }
        }
        /// @brief 切换一个实体的选中状态，移除主选中时按选择顺序取最后一项。
        void toggleSelection(Scene::EntityId id)
        {
            if (const auto found = std::ranges::find(selectedIds_, id); found != selectedIds_.end())
            {
                selectedIds_.erase(found);
                if (primary_ == id)
                    primary_ = selectedIds_.empty() ? Scene::EntityId{} : selectedIds_.back();
            }
            else
                addSelection(id);
        }
        void clearSelection() noexcept
        {
            selectedIds_.clear();
            primary_ = {};
        }
        /// @brief 移除场景中已不存在的选中标识，保留其余顺序。
        void pruneMissing(const Scene::Scene& scene)
        {
            std::erase_if(selectedIds_, [&](Scene::EntityId id) { return scene.find(id) == nullptr; });
            if (!isSelected(primary_))
                primary_ = selectedIds_.empty() ? Scene::EntityId{} : selectedIds_.back();
        }
        bool rename(Scene::Scene& scene, std::string name) { return scene.setName(primary_, std::move(name)); }
        bool setVisible(Scene::Scene& scene, bool visible) { return scene.setVisible(primary_, visible); }
        bool setTransform(Scene::Scene& scene, Scene::Transform transform)
        {
            return scene.setTransform(primary_, std::move(transform));
        }
        /// @brief 复制选中实体并选中新实体；无效选择不改变场景和选择。
        Scene::EntityId duplicate(Scene::Scene& scene)
        {
            const auto id = duplicateEntity(scene, primary_);
            if (id.valid())
                select(id);
            return id;
        }
        /// @brief 复制指定实体并按编辑器约定设置副本名称。
        static Scene::EntityId duplicateEntity(Scene::Scene& scene, Scene::EntityId sourceId)
        {
            const auto* source = scene.find(sourceId);
            if (!source)
                return {};
            auto name = source->name.empty() ? std::string("未命名 副本") : source->name + " 副本";
            const auto id = scene.duplicateEntity(sourceId);
            scene.setName(id, std::move(name));
            return id;
        }
        void remove(Scene::Scene& scene)
        {
            scene.destroyEntity(primary_);
            toggleSelection(primary_);
        }
        void clear(Scene::Scene& scene)
        {
            scene.clear();
            clearSelection();
        }

    private:
        std::vector<Scene::EntityId> selectedIds_;
        Scene::EntityId primary_;
    };
}  // namespace Incubator::Editor
