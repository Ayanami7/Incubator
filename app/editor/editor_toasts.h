#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Incubator::Editor
{
    enum class NoticeLevel { Info, Success, Warning, Error };

    /// @brief 在编辑器中短暂显示的操作反馈。
    struct EditorToast
    {
        uint64_t id = 0;
        NoticeLevel level = NoticeLevel::Info;
        std::string message;
        double remaining = 0.0;

        /// @brief 最后半秒线性淡出。
        float opacity() const noexcept { return static_cast<float>(std::min(1.0, remaining / 0.5)); }
    };

    /// @brief 按到达顺序保存至多四条通知。
    class EditorToastQueue
    {
    public:
        uint64_t push(NoticeLevel level, std::string message)
        {
            constexpr size_t CAPACITY = 4;
            if (entries_.size() == CAPACITY)
                entries_.erase(entries_.begin());
            const double duration = level == NoticeLevel::Warning || level == NoticeLevel::Error ? 6.0 : 3.5;
            entries_.push_back({++nextId_, level, std::move(message), duration});
            return nextId_;
        }

        /// @brief 推进通知时间并移除到期项。
        void advance(double seconds)
        {
            for (auto& entry : entries_)
                entry.remaining -= seconds;
            std::erase_if(entries_, [](const auto& entry) { return entry.remaining <= 0.0; });
        }

        void dismiss(uint64_t id)
        {
            std::erase_if(entries_, [id](const auto& entry) { return entry.id == id; });
        }

        std::span<const EditorToast> entries() const noexcept { return entries_; }

    private:
        std::vector<EditorToast> entries_;
        uint64_t nextId_ = 0;
    };
}  // namespace Incubator::Editor
