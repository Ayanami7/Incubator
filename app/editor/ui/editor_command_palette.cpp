#include "app/editor/ui/editor_command_palette.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "runtime/core/path/path.h"

namespace Incubator::Editor
{
    namespace
    {
        std::optional<int> match(std::string_view value, std::string_view needle)
        {
            if (value == needle)
                return 400;
            if (value.starts_with(needle))
                return 300;
            if (const auto position = value.find(needle); position != std::string_view::npos)
                return 250 - static_cast<int>(std::min<size_t>(position, 50));

            size_t end = 0;
            for (const char character : needle)
            {
                const auto next = value.find(character, end);
                if (next == std::string_view::npos)
                    return std::nullopt;
                end = next + 1;
            }
            return 100 - static_cast<int>(std::min<size_t>(end - needle.size(), 70));
        }
    }  // namespace

    void EditorCommandPalette::add(EditorCommand command)
    {
        commands_.push_back(std::move(command));
    }

    std::vector<size_t> EditorCommandPalette::search(std::string_view query) const
    {
        const auto needle = Path::toLowerASCII(query);
        std::vector<std::pair<size_t, int>> ranked;
        for (size_t index = 0; index < commands_.size(); ++index)
        {
            const auto& command = commands_[index];
            if (!command.execute || (command.available && !command.available()))
                continue;
            if (needle.empty())
                ranked.emplace_back(index, 0);
            else if (const auto score = match(Path::toLowerASCII(command.title), needle))
                ranked.emplace_back(index, *score);
            else if (const auto score = match(Path::toLowerASCII(std::string(command.category) + " " +
                                                                 std::string(command.title)), needle))
                ranked.emplace_back(index, *score - 390);
        }
        std::ranges::stable_sort(ranked, std::greater{}, &std::pair<size_t, int>::second);
        std::vector<size_t> results;
        results.reserve(ranked.size());
        for (const auto& [index, score] : ranked)
            results.push_back(index);
        return results;
    }

    bool EditorCommandPalette::execute(size_t index) const
    {
        if (index >= commands_.size())
            return false;
        const auto& command = commands_[index];
        if (!command.execute || (command.available && !command.available()))
            return false;
        command.execute();
        return true;
    }
}  // namespace Incubator::Editor
