#include "app/editor/assets/editor_script_creation.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>

#include "runtime/core/error/error.h"
#include "runtime/core/path/path.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/resource/asset_source.h"
#include "runtime/resource/script_source.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace Incubator::Editor
{
    namespace
    {
        namespace fs = std::filesystem;

        bool isAsciiAlpha(unsigned char ch) noexcept
        {
            return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
        }

        bool isAsciiDigit(unsigned char ch) noexcept
        {
            return ch >= '0' && ch <= '9';
        }

        bool isWindowsReservedName(std::string_view stem) noexcept
        {
            std::string upper;
            upper.reserve(stem.size());
            for (unsigned char ch : stem)
                upper.push_back(static_cast<char>(std::toupper(ch)));
            constexpr std::array<std::string_view, 22> kReserved{
                "CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
                "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
            return std::ranges::find(kReserved, upper) != kReserved.end();
        }

        std::string toDisplayPath(const fs::path& path)
        {
            std::string text = Utils::Utf8::toUtf8String(path.lexically_normal());
            std::replace(text.begin(), text.end(), '\\', '/');
            return text;
        }

        void ensureScriptsDirectory(const fs::path& scriptsDir)
        {
#ifdef _WIN32
            const std::wstring wideDir = scriptsDir.wstring();
            const DWORD attrs = GetFileAttributesW(wideDir.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES)
            {
                if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
                {
                    throw Error::Exception(
                        Error::Code::IO,
                        fmt::format("Cannot create script directory '{}': occupied by a file", toDisplayPath(scriptsDir)));
                }
                if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                {
                    throw Error::Exception(
                        Error::Code::IO,
                        fmt::format("Refusing to write into linked directory '{}'", toDisplayPath(scriptsDir)));
                }
                return;
            }
            const DWORD err = GetLastError();
            if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND)
            {
                throw Error::Exception(
                    Error::Code::IO,
                    fmt::format("Cannot inspect script directory '{}' (error {})", toDisplayPath(scriptsDir), err));
            }
#else
            std::error_code ec;
            const auto status = fs::symlink_status(scriptsDir, ec);
            if (!ec && status.type() != fs::file_type::not_found)
            {
                if (status.type() == fs::file_type::symlink)
                {
                    throw Error::Exception(
                        Error::Code::IO,
                        fmt::format("Refusing to write into linked directory '{}'", toDisplayPath(scriptsDir)));
                }
                if (status.type() != fs::file_type::directory)
                {
                    throw Error::Exception(
                        Error::Code::IO,
                        fmt::format("Cannot create script directory '{}': occupied by a file", toDisplayPath(scriptsDir)));
                }
                return;
            }
#endif
            std::error_code mkdirEc;
            if (!fs::create_directories(scriptsDir, mkdirEc) && mkdirEc)
            {
                throw Error::Exception(
                    Error::Code::IO,
                    fmt::format("Cannot create script directory '{}': {}", toDisplayPath(scriptsDir), mkdirEc.message()));
            }
        }

        void writeFileExclusiveNew(const fs::path& filePath, std::string_view content, std::string_view virtualPath)
        {
#ifdef _WIN32
            const std::wstring widePath = filePath.wstring();
            HANDLE handle = CreateFileW(widePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                                        nullptr);
            if (handle == INVALID_HANDLE_VALUE)
            {
                const DWORD err = GetLastError();
                if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS)
                {
                    throw Error::Exception(Error::Code::IO,
                                           fmt::format("Script '{}' already exists", virtualPath));
                }
                throw Error::Exception(
                    Error::Code::IO,
                    fmt::format("Cannot create script '{}' (Windows error {})", virtualPath, err));
            }

            size_t totalWritten = 0;
            bool writeOk = true;
            DWORD writeErr = 0;
            while (totalWritten < content.size())
            {
                const DWORD chunk = static_cast<DWORD>(std::min<size_t>(content.size() - totalWritten, 1u << 20));
                DWORD written = 0;
                if (!WriteFile(handle, content.data() + totalWritten, chunk, &written, nullptr) || written == 0)
                {
                    writeOk = false;
                    writeErr = GetLastError();
                    break;
                }
                totalWritten += written;
            }
            CloseHandle(handle);

            if (!writeOk)
            {
                // 仅清理本次 CREATE_NEW 新建但未写完的文件。
                DeleteFileW(widePath.c_str());
                throw Error::Exception(
                    Error::Code::IO,
                    fmt::format("Failed to write script '{}' (Windows error {})", virtualPath, writeErr));
            }
#else
            const std::string nativePath = filePath.string();
            const int fd = ::open(nativePath.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
            if (fd < 0)
            {
                if (errno == EEXIST)
                    throw Error::Exception(Error::Code::IO, fmt::format("Script '{}' already exists", virtualPath));
                throw Error::Exception(
                    Error::Code::IO,
                    fmt::format("Cannot create script '{}': {}", virtualPath, std::strerror(errno)));
            }
            size_t totalWritten = 0;
            bool writeOk = true;
            int writeErr = 0;
            while (totalWritten < content.size())
            {
                const ssize_t written = ::write(fd, content.data() + totalWritten, content.size() - totalWritten);
                if (written <= 0)
                {
                    writeOk = false;
                    writeErr = errno;
                    break;
                }
                totalWritten += static_cast<size_t>(written);
            }
            ::close(fd);
            if (!writeOk)
            {
                ::unlink(nativePath.c_str());
                throw Error::Exception(
                    Error::Code::IO,
                    fmt::format("Failed to write script '{}': {}", virtualPath, std::strerror(writeErr)));
            }
#endif
        }
    }  // namespace

    std::string normalizeNewScriptPath(std::string_view rawName)
    {
        if (rawName.empty())
            throw Error::Exception(Error::Code::CONFIG, "Script name must not be empty.");
        if (!Utils::Utf8::isValid(rawName) || rawName.find('\0') != std::string_view::npos)
            throw Error::Exception(Error::Code::CONFIG, "Script name must be valid UTF-8.");
        if (rawName.find('/') != std::string_view::npos || rawName.find('\\') != std::string_view::npos ||
            rawName.find(':') != std::string_view::npos)
        {
            throw Error::Exception(Error::Code::CONFIG, "Enter a file name only, without directory separators.");
        }
        for (unsigned char ch : rawName)
        {
            if (std::isspace(ch))
                throw Error::Exception(Error::Code::CONFIG, "Script name must not contain whitespace.");
        }

        std::string_view stem = rawName;
        if (stem.size() >= 4 && Path::toLowerASCII(stem.substr(stem.size() - 4)) == ".lua")
            stem.remove_suffix(4);

        if (stem.empty())
            throw Error::Exception(Error::Code::CONFIG, "Script name must not be empty.");
        if (stem.find('.') != std::string_view::npos)
            throw Error::Exception(Error::Code::CONFIG,
                                   "Use only letters, digits, underscores, and at most one .lua extension.");

        const unsigned char first = static_cast<unsigned char>(stem.front());
        if (!isAsciiAlpha(first) && first != '_')
            throw Error::Exception(Error::Code::CONFIG,
                                   "Script name must start with an ASCII letter or underscore.");
        for (unsigned char ch : stem)
        {
            if (!isAsciiAlpha(ch) && !isAsciiDigit(ch) && ch != '_')
                throw Error::Exception(Error::Code::CONFIG,
                                       "Script name may contain only ASCII letters, digits, and underscores.");
        }
        if (isWindowsReservedName(stem))
            throw Error::Exception(Error::Code::CONFIG,
                                   fmt::format("'{}' is a reserved Windows device name.", stem));

        const std::string candidate = fmt::format("{}/{}.lua", DEFAULT_SCRIPT_DIRECTORY, stem);
        return Resource::normalizeScriptPath(candidate);
    }

    std::string createProjectScript(const Resource::AssetSource& source, std::string_view rawName)
    {
        const std::string virtualPath = normalizeNewScriptPath(rawName);
        const fs::path scriptsDir = source.resolve(DEFAULT_SCRIPT_DIRECTORY);
        const fs::path targetFile = source.resolve(virtualPath);
        ensureScriptsDirectory(scriptsDir);
        writeFileExclusiveNew(targetFile, DEFAULT_SCRIPT_TEMPLATE, virtualPath);
        return virtualPath;
    }
}  // namespace Incubator::Editor
