#include "app/editor/assets/editor_lua_definitions.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <string>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/file_handle.h"
#include "runtime/platform/fileio/fileio.h"

namespace Incubator::Editor
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string toDisplayPath(const fs::path& path)
        {
            std::string text = Utils::Utf8::toUtf8String(path.lexically_normal());
            std::replace(text.begin(), text.end(), '\\', '/');
            return text;
        }

        std::string readWholeBinaryFile(FileIO::FileIO& fileIO, const fs::path& path, const char* role)
        {
            auto handle = fileIO.open(path, FileIO::OpenMode::Read, FileIO::ShareMode::Read);
            if (!handle)
                throw Error::Exception(Error::Code::IO,
                                       fmt::format("{} '{}' is missing.", role, toDisplayPath(path)));
            const uint64_t size = handle->size();
            if (size > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
                throw Error::Exception(Error::Code::IO,
                                       fmt::format("{} '{}' is too large.", role, toDisplayPath(path)));
            std::string content;
            if (size > 0)
            {
                content.resize(static_cast<size_t>(size));
                const size_t readBytes =
                    handle->read(std::span<uint8_t>(reinterpret_cast<uint8_t*>(content.data()), content.size()));
                if (readBytes != content.size())
                    throw Error::Exception(Error::Code::IO,
                                           fmt::format("Failed to read {} '{}'.", role, toDisplayPath(path)));
            }
            return content;
        }

        void writeFileAtomic(FileIO::FileIO& fileIO, const fs::path& target, std::string_view content)
        {
            const fs::path parent = target.parent_path();
            if (!parent.empty())
            {
                std::error_code ec;
                if (!fileIO.directoryExists(parent) && !fs::create_directories(parent, ec) && ec)
                {
                    throw Error::Exception(
                        Error::Code::IO,
                        fmt::format("Cannot create directory '{}': {}", toDisplayPath(parent), ec.message()));
                }
            }

            auto [tempPath, handle] = fileIO.createTemporarySibling(target);
            if (!handle)
                throw Error::Exception(Error::Code::IO,
                                       fmt::format("Cannot create temporary file for '{}'.", toDisplayPath(target)));
            try
            {
                if (!content.empty())
                {
                    const auto bytes = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()),
                                                                content.size());
                    const size_t written = handle->write(bytes);
                    if (written != bytes.size())
                    {
                        throw Error::Exception(
                            Error::Code::IO,
                            fmt::format("Failed to write complete file '{}'.", toDisplayPath(target)));
                    }
                }
                handle->flush();
                handle.reset();
                fileIO.replaceFile(tempPath, target);
            }
            catch (...)
            {
                handle.reset();
                try
                {
                    fileIO.remove(tempPath);
                }
                catch (...)
                {
                }
                throw;
            }
        }
    }  // namespace

    fs::path deployedLuaDefinitionsPath()
    {
        return (fs::absolute("editor_resources") / "incubator.lua").lexically_normal();
    }

    fs::path projectLuaDefinitionsPath(const fs::path& projectRoot)
    {
        std::error_code ec;
        const fs::path absRoot = fs::absolute(projectRoot, ec);
        return ((ec ? projectRoot : absRoot) / ".incubator" / "scripting" / "incubator.lua").lexically_normal();
    }

    LuaDefinitionsResult exportLuaApiDefinitions(FileIO::FileIO& fileIO,
                                                 const fs::path& projectRoot,
                                                 const fs::path& sourcePath,
                                                 bool confirmOverwrite)
    {
        if (projectRoot.empty())
            throw Error::Exception(Error::Code::CONFIG, "Open or create a project before generating Lua API definitions.");

        const fs::path targetPath = projectLuaDefinitionsPath(projectRoot);
        const std::string sourceContent = readWholeBinaryFile(fileIO, sourcePath, "Lua API definitions source");

        const bool targetExists = fileIO.exists(targetPath);
        if (targetExists)
        {
            const std::string existingContent = readWholeBinaryFile(fileIO, targetPath, "Existing Lua API definitions");
            if (existingContent == sourceContent)
            {
                return {LuaDefinitionsStatus::UpToDate, targetPath,
                        fmt::format("Lua API definitions are already up to date: {}", toDisplayPath(targetPath))};
            }
            if (!confirmOverwrite)
            {
                return {LuaDefinitionsStatus::NeedsOverwriteConfirmation, targetPath,
                        fmt::format("Lua API definitions differ from the bundled version:\n{}",
                                    toDisplayPath(targetPath))};
            }
        }

        writeFileAtomic(fileIO, targetPath, sourceContent);
        return {targetExists ? LuaDefinitionsStatus::Updated : LuaDefinitionsStatus::Created, targetPath,
                fmt::format("{} Lua API definitions: {}", targetExists ? "Updated" : "Generated",
                            toDisplayPath(targetPath))};
    }
}  // namespace Incubator::Editor
