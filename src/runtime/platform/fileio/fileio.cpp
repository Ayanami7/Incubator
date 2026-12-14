#include "runtime/platform/fileio/fileio.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "runtime/core/error/error.h"
#include "runtime/core/path/path.h"
#include "runtime/core/utils/utf8.h"

#include <atomic>
#include <string>

namespace Incubator
{
    namespace FileIO
    {
        std::pair<std::filesystem::path, std::unique_ptr<FileHandle>> FileIO::createTemporarySibling(
            const std::filesystem::path&)
        {
            throw Error::Exception(Error::Code::IO, "Temporary sibling creation is unavailable");
        }

        void FileIO::replaceFile(const std::filesystem::path&, const std::filesystem::path&)
        {
            throw Error::Exception(Error::Code::IO, "File replacement is unavailable");
        }

        std::optional<DirectoryEntry> FileIO::inspect(const std::filesystem::path& path)
        {
            const auto name = Path::toLowerASCII(Utils::Utf8::toUtf8String(path.filename()));
            for (auto& entry : listDirectory(path.parent_path()))
            {
                if (Path::toLowerASCII(entry.name) == name)
                    return std::move(entry);
            }
            return std::nullopt;
        }

        namespace Detail
        {

            // ============================================================
            //  Win32 API 转换辅助
            // ============================================================

            DWORD toWin32Access(OpenMode mode)
            {
                DWORD access = 0;
                if (hasFlag(mode, OpenMode::Read))
                    access |= GENERIC_READ;
                if (hasFlag(mode, OpenMode::Write))
                    access |= GENERIC_WRITE;
                return access;
            }

            DWORD toWin32CreationDisposition(OpenMode mode)
            {
                OpenMode flags = static_cast<OpenMode>(
                    static_cast<uint8_t>(mode) & ~(static_cast<uint8_t>(OpenMode::Read) | static_cast<uint8_t>(OpenMode::Write))
                );

                bool create = hasFlag(flags, OpenMode::Create);
                bool truncate = hasFlag(flags, OpenMode::Truncate);

                if (create && truncate)
                    return CREATE_ALWAYS;
                if (create)
                    return OPEN_ALWAYS;
                if (truncate)
                    return TRUNCATE_EXISTING;
                return OPEN_EXISTING;
            }

            DWORD toWin32ShareMode(ShareMode share)
            {
                DWORD flags = 0;
                if (share == ShareMode::Exclusive)
                    return 0;
                if (share == ShareMode::Read || share == ShareMode::ReadWrite)
                    flags |= FILE_SHARE_READ;
                if (share == ShareMode::Write || share == ShareMode::ReadWrite)
                    flags |= FILE_SHARE_WRITE;
                return flags;
            }

            DWORD toWin32MoveMethod(SeekOrigin origin)
            {
                switch (origin)
                {
                    case SeekOrigin::Begin:
                        return FILE_BEGIN;
                    case SeekOrigin::Current:
                        return FILE_CURRENT;
                    case SeekOrigin::End:
                        return FILE_END;
                    default:
                        return FILE_BEGIN;
                }
            }

            std::string formatWin32Error(DWORD errorCode, std::string_view context)
            {
                std::string msg(context);
                msg += " (error: ";
                msg += std::to_string(errorCode);
                msg += ")";
                return msg;
            }

            // ============================================================
            //  Win32 文件句柄实现
            // ============================================================

            class Win32FileHandle : public FileHandle
            {
            public:
                explicit Win32FileHandle(HANDLE handle)
                    : handle_(handle)
                {
                }

                ~Win32FileHandle() override
                {
                    if (isValid())
                    {
                        close();
                    }
                }

                Win32FileHandle(const Win32FileHandle&) = delete;
                Win32FileHandle& operator=(const Win32FileHandle&) = delete;

                Win32FileHandle(Win32FileHandle&& other) noexcept
                    : handle_(other.handle_)
                {
                    other.handle_ = INVALID_HANDLE_VALUE;
                }

                Win32FileHandle& operator=(Win32FileHandle&& other) noexcept
                {
                    if (this != &other)
                    {
                        if (isValid())
                            close();
                        handle_ = other.handle_;
                        other.handle_ = INVALID_HANDLE_VALUE;
                    }
                    return *this;
                }

                bool isValid() const override
                {
                    return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
                }

                size_t read(std::span<uint8_t> buffer) override
                {
                    if (!isValid())
                    {
                        throw Error::Exception(Error::Code::IO,
                                               "Read on invalid file handle");
                    }

                    DWORD bytesRead = 0;
                    DWORD toRead = static_cast<DWORD>(
                        std::min<size_t>(buffer.size(), static_cast<size_t>(UINT32_MAX))
                    );

                    if (!ReadFile(handle_, buffer.data(), toRead, &bytesRead, nullptr))
                    {
                        DWORD err = GetLastError();
                        throw Error::Exception(Error::Code::IO,
                                               formatWin32Error(err, "ReadFile failed"));
                    }

                    return static_cast<size_t>(bytesRead);
                }

                size_t write(std::span<const uint8_t> data) override
                {
                    if (!isValid())
                    {
                        throw Error::Exception(Error::Code::IO,
                                               "Write on invalid file handle");
                    }

                    DWORD bytesWritten = 0;
                    DWORD toWrite = static_cast<DWORD>(
                        std::min<size_t>(data.size(), static_cast<size_t>(UINT32_MAX))
                    );

                    if (!WriteFile(handle_, data.data(), toWrite, &bytesWritten, nullptr))
                    {
                        DWORD err = GetLastError();
                        throw Error::Exception(Error::Code::IO,
                                               formatWin32Error(err, "WriteFile failed"));
                    }

                    return static_cast<size_t>(bytesWritten);
                }

                size_t seek(int64_t offset, SeekOrigin origin) override
                {
                    if (!isValid())
                    {
                        throw Error::Exception(Error::Code::IO,
                                               "Seek on invalid file handle");
                    }

                    LARGE_INTEGER liOffset;
                    liOffset.QuadPart = offset;

                    LARGE_INTEGER liNewPtr;
                    if (!SetFilePointerEx(handle_, liOffset, &liNewPtr,
                                          toWin32MoveMethod(origin)))
                    {
                        DWORD err = GetLastError();
                        throw Error::Exception(Error::Code::IO,
                                               formatWin32Error(err, "SetFilePointerEx failed"));
                    }

                    return static_cast<size_t>(liNewPtr.QuadPart);
                }

                uint64_t tell() const override
                {
                    if (!isValid())
                    {
                        throw Error::Exception(Error::Code::IO,
                                               "Tell on invalid file handle");
                    }

                    LARGE_INTEGER liOffset;
                    liOffset.QuadPart = 0;

                    LARGE_INTEGER liNewPtr;
                    if (!SetFilePointerEx(handle_, liOffset, &liNewPtr, FILE_CURRENT))
                    {
                        DWORD err = GetLastError();
                        throw Error::Exception(Error::Code::IO,
                                               formatWin32Error(err, "SetFilePointerEx (tell) failed"));
                    }

                    return static_cast<uint64_t>(liNewPtr.QuadPart);
                }

                uint64_t size() const override
                {
                    if (!isValid())
                    {
                        throw Error::Exception(Error::Code::IO,
                                               "Size on invalid file handle");
                    }

                    LARGE_INTEGER fileSize;
                    if (!GetFileSizeEx(handle_, &fileSize))
                    {
                        DWORD err = GetLastError();
                        throw Error::Exception(Error::Code::IO,
                                               formatWin32Error(err, "GetFileSizeEx failed"));
                    }

                    return static_cast<uint64_t>(fileSize.QuadPart);
                }

                void close() override
                {
                    if (isValid())
                    {
                        CloseHandle(handle_);
                        handle_ = INVALID_HANDLE_VALUE;
                    }
                }

                void flush() override
                {
                    if (!isValid())
                    {
                        throw Error::Exception(Error::Code::IO,
                                               "Flush on invalid file handle");
                    }

                    if (!FlushFileBuffers(handle_))
                    {
                        DWORD err = GetLastError();
                        throw Error::Exception(Error::Code::IO,
                                               formatWin32Error(err, "FlushFileBuffers failed"));
                    }
                }

            private:
                HANDLE handle_ = INVALID_HANDLE_VALUE;
            };

            // ============================================================
            //  Win32 文件系统实现
            // ============================================================

            class Win32FileIO : public FileIO
            {
            public:
                bool exists(const std::filesystem::path& path) override
                {
                    const DWORD attrs = GetFileAttributesW(path.c_str());
                    if (attrs == INVALID_FILE_ATTRIBUTES)
                    {
                        const DWORD error = GetLastError();
                        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                            return false;
                        throw Error::Exception(
                            Error::Code::IO,
                            formatWin32Error(error, "GetFileAttributesW failed: " + Utils::Utf8::toUtf8String(path)));
                    }
                    return !(attrs & FILE_ATTRIBUTE_DIRECTORY);
                }

                uint64_t getFileSize(const std::filesystem::path& path) override
                {
                    WIN32_FILE_ATTRIBUTE_DATA attr;
                    if (!GetFileAttributesExW(path.c_str(),
                                              GetFileExInfoStandard, &attr))
                    {
                        return 0;
                    }
                    return (static_cast<uint64_t>(attr.nFileSizeHigh) << 32) |
                           static_cast<uint64_t>(attr.nFileSizeLow);
                }

                bool remove(const std::filesystem::path& path) override
                {
                    return DeleteFileW(path.c_str()) != FALSE;
                }

                std::unique_ptr<FileHandle> open(
                    const std::filesystem::path& path,
                    OpenMode mode,
                    ShareMode share) override
                {
                    HANDLE h = CreateFileW(
                        path.c_str(),
                        toWin32Access(mode),
                        toWin32ShareMode(share),
                        nullptr,
                        toWin32CreationDisposition(mode),
                        FILE_ATTRIBUTE_NORMAL,
                        nullptr
                    );

                    if (h == INVALID_HANDLE_VALUE)
                    {
                        DWORD err = GetLastError();
                        // 文件不存在等预期情况直接返回空
                        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
                        {
                            return nullptr;
                        }
                        std::string pathStr = Utils::Utf8::toUtf8String(path);
                        throw Error::Exception(Error::Code::IO,
                                               formatWin32Error(err, "CreateFileW failed: " + pathStr));
                    }

                    return std::make_unique<Win32FileHandle>(h);
                }

                std::pair<std::filesystem::path, std::unique_ptr<FileHandle>> createTemporarySibling(
                    const std::filesystem::path& target) override
                {
                    static std::atomic_uint64_t nextId{0};
                    const auto prefix = L".incubator-save-" + std::to_wstring(GetCurrentProcessId()) + L"-";
                    for (;;)
                    {
                        auto path = target.parent_path() / (prefix + std::to_wstring(nextId++) + L".tmp");
                        auto file = std::make_unique<Win32FileHandle>(INVALID_HANDLE_VALUE);
                        const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                                          FILE_ATTRIBUTE_NORMAL, nullptr);
                        if (handle != INVALID_HANDLE_VALUE)
                        {
                            *file = Win32FileHandle(handle);
                            return {std::move(path), std::move(file)};
                        }
                        const DWORD error = GetLastError();
                        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
                            throw Error::Exception(Error::Code::IO, formatWin32Error(error, "Cannot create temporary file"));
                    }
                }

                void replaceFile(const std::filesystem::path& source, const std::filesystem::path& target) override
                {
                    if (!MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
                        throw Error::Exception(Error::Code::IO,
                                               formatWin32Error(GetLastError(), "Cannot replace target file"));
                }

                std::vector<DirectoryEntry> listDirectory(const std::filesystem::path& path) override
                {
                    try
                    {
                        std::vector<DirectoryEntry> result;
                        for (const auto& item : std::filesystem::directory_iterator(path))
                        {
                            const auto attributes = GetFileAttributesW(item.path().c_str());
                            if (attributes == INVALID_FILE_ATTRIBUTES)
                                throw Error::Exception(
                                    Error::Code::IO, formatWin32Error(GetLastError(), "Cannot inspect directory item"));
                            result.push_back({Utils::Utf8::toUtf8String(item.path().filename()),
                                              bool(attributes & FILE_ATTRIBUTE_DIRECTORY),
                                              bool(attributes & FILE_ATTRIBUTE_REPARSE_POINT)});
                        }
                        return result;
                    }
                    catch (const std::filesystem::filesystem_error& error)
                    {
                        throw Error::Exception(Error::Code::IO, "Cannot enumerate '" + Utils::Utf8::toUtf8String(path) +
                                                                    "': " + error.what());
                    }
                }

                std::optional<DirectoryEntry> inspect(const std::filesystem::path& path) override
                {
                    const DWORD attributes = GetFileAttributesW(path.c_str());
                    if (attributes == INVALID_FILE_ATTRIBUTES)
                    {
                        const DWORD error = GetLastError();
                        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                            return std::nullopt;
                        throw Error::Exception(
                            Error::Code::IO,
                            formatWin32Error(error, "GetFileAttributesW failed: " + Utils::Utf8::toUtf8String(path)));
                    }
                    return DirectoryEntry{Utils::Utf8::toUtf8String(path.filename()),
                                          bool(attributes & FILE_ATTRIBUTE_DIRECTORY),
                                          bool(attributes & FILE_ATTRIBUTE_REPARSE_POINT)};
                }

                bool directoryExists(const std::filesystem::path& path) override
                {
                    DWORD attrs = GetFileAttributesW(path.c_str());
                    return attrs != INVALID_FILE_ATTRIBUTES &&
                           (attrs & FILE_ATTRIBUTE_DIRECTORY);
                }

                bool createDirectory(const std::filesystem::path& path) override
                {
                    return CreateDirectoryW(path.c_str(), nullptr) != FALSE;
                }

                bool removeDirectory(const std::filesystem::path& path) override
                {
                    return RemoveDirectoryW(path.c_str()) != FALSE;
                }
            };

        }  // namespace Detail

        std::filesystem::path executableDirectory()
        {
            std::wstring path(MAX_PATH, L'\0');
            for (;;)
            {
                const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
                if (length == 0)
                    throw Error::Exception(Error::Code::IO,
                                           Detail::formatWin32Error(GetLastError(), "GetModuleFileNameW failed"));
                if (length < path.size())
                {
                    path.resize(length);
                    return std::filesystem::path(path).parent_path();
                }
                path.resize(path.size() * 2);
            }
        }

        std::unique_ptr<FileIO> createPlatformFileIO()
        {
            return std::make_unique<Detail::Win32FileIO>();
        }

    }  // namespace FileIO
}  // namespace Incubator
