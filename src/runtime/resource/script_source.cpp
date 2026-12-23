#include "runtime/resource/script_source.h"

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include "runtime/core/error/error.h"
#include "runtime/core/path/path.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/file_handle.h"
#include "runtime/resource/asset_source.h"

namespace Incubator::Resource
{
    std::string normalizeScriptPath(std::string_view path)
    {
        if (path.empty())
            throw Error::Exception(Error::Code::CONFIG, "Script path must not be empty");
        if (!Utils::Utf8::isValid(path) || path.find('\0') != std::string_view::npos)
            throw Error::Exception(Error::Code::CONFIG, "Script path must be valid UTF-8 without NUL");
        if (path.front() == '/' || path.front() == '\\' || path.find(':') != std::string_view::npos)
            throw Error::Exception(Error::Code::CONFIG, "Script path must be relative: " + std::string(path));

        const std::string normalized = Path::normalize(path);
        if (normalized.empty() || normalized == "." || normalized == ".." || normalized.starts_with("../") ||
            normalized.back() == '/')
        {
            throw Error::Exception(Error::Code::CONFIG,
                                   "Script path escapes asset root or does not name a file: " + std::string(path));
        }
        if (!Path::hasExtension(normalized, "lua"))
            throw Error::Exception(Error::Code::CONFIG, "Script path must have .lua extension: " + std::string(path));

        return Path::toLowerASCII(normalized);
    }

    std::string readScriptSource(const AssetSource& source, std::string_view path)
    {
        const std::string normalized = normalizeScriptPath(path);
        auto handle = source.open(normalized);
        if (!handle)
            throw Error::Exception(Error::Code::IO, "Script file not found: " + normalized);

        const uint64_t size = handle->size();
        if (size > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
            throw Error::Exception(Error::Code::IO, "Script file too large: " + normalized);

        std::string text;
        if (size > 0)
        {
            text.resize(static_cast<size_t>(size));
            const size_t readBytes =
                handle->read(std::span<uint8_t>(reinterpret_cast<uint8_t*>(text.data()), text.size()));
            if (readBytes != text.size())
                throw Error::Exception(Error::Code::IO, "Failed to read complete script file: " + normalized);
        }
        // handle 在函数退出时自动关闭释放，不保留跨会话缓存。

        if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        {
            text.erase(0, 3);
        }

        if (text.find('\0') != std::string::npos || !Utils::Utf8::isValid(text))
            throw Error::Exception(Error::Code::IO, "Script file must be valid UTF-8 text: " + normalized);

        return text;
    }
}  // namespace Incubator::Resource
