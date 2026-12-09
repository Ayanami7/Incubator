#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace Incubator::Editor
{
    /// @brief 一个可搜索的编辑器命令，文本使用静态存储。
    struct EditorCommand
    {
        std::string_view category;
        std::string_view title;
        std::string_view shortcut;
        uint16_t icon = 0;
        std::function<void()> execute;
        std::function<bool()> available;
    };

    /// @brief 管理当前编辑会话的命令与模糊匹配，不依赖界面库。
    class EditorCommandPalette
    {
    public:
        void add(EditorCommand command);
        std::span<const EditorCommand> commands() const noexcept { return commands_; }

        /// @brief 返回当前可用命令的索引，按匹配程度排序，同分保留注册顺序。
        std::vector<size_t> search(std::string_view query) const;

        /// @brief 重新检查命令可用性并执行。
        bool execute(size_t index) const;

    private:
        std::vector<EditorCommand> commands_;
    };
}  // namespace Incubator::Editor
