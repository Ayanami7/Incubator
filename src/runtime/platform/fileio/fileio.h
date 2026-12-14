#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "runtime/platform/fileio/file_handle.h"

namespace Incubator
{
    namespace FileIO
    {
        /// @brief 文件打开模式（位标志组合）
        enum class OpenMode : uint8_t
        {
            Read = 1,
            Write = 2,
            ReadWrite = Read | Write,  // 3
            Create = 4,
            Truncate = 8
        };

        /// @brief 文件共享模式
        enum class ShareMode : uint8_t
        {
            Exclusive = 0,
            Read = 1,
            Write = 2,
            ReadWrite = Read | Write  // 3
        };

        /// @brief 直接子项的物理元数据；名称为 UTF-8，重解析标志不表示可进入目录。
        struct DirectoryEntry
        {
            std::string name;
            bool directory = false;
            bool reparsePoint = false;
        };

        /// @brief 文件 I/O 抽象基类
        ///
        /// 封装平台相关的文件系统操作，提供可 Mock 的接口。
        /// 使用 createPlatformFileIO() 工厂函数获取平台实例。
        class FileIO
        {
        public:
            virtual ~FileIO() = default;

            // ---- 文件操作 ----

            /// @brief 检查文件是否存在
            /// @return 文件存在时为 true；文件或父路径不存在、目标是目录时为 false。
            /// @throws Error::Exception 其他属性查询错误抛 IO，保留路径和平台错误原因。
            virtual bool exists(const std::filesystem::path& path) = 0;

            /// @brief 获取文件大小
            /// @return 字节数，文件不存在时返回 0
            virtual uint64_t getFileSize(const std::filesystem::path& path) = 0;

            /// @brief 删除文件
            /// @return 成功返回 true，文件不存在返回 false
            virtual bool remove(const std::filesystem::path& path) = 0;

            /// @brief 打开文件
            /// @param path 文件路径
            /// @param mode 打开模式（支持位组合：Read | Create 等）
            /// @param share 共享模式
            /// @return 文件句柄；文件不存在返回 nullptr，其他错误抛出 Error::Exception
            virtual std::unique_ptr<FileHandle> open(
                const std::filesystem::path& path,
                OpenMode mode,
                ShareMode share = ShareMode::Exclusive
            ) = 0;

            /// @brief 在目标所在目录独占创建临时文件，返回路径和写入句柄。
            /// @throws Error::Exception 无法创建时抛 IO。
            virtual std::pair<std::filesystem::path, std::unique_ptr<FileHandle>> createTemporarySibling(
                const std::filesystem::path& target);

            /// @brief 将同目录内已关闭的源文件移动到目标路径，可替换现有文件。
            /// @throws Error::Exception 发生错误时抛 IO。
            virtual void replaceFile(const std::filesystem::path& source, const std::filesystem::path& target);

            /// @brief 枚举直接子项，不递归；空目录返回空列表，访问失败抛 IO。
            virtual std::vector<DirectoryEntry> listDirectory(const std::filesystem::path& path) = 0;

            /// @brief 查询指定项的物理元数据，路径不存在时返回空值。
            virtual std::optional<DirectoryEntry> inspect(const std::filesystem::path& path);

            // ---- 目录操作 ----

            /// @brief 检查目录是否存在
            virtual bool directoryExists(const std::filesystem::path& path) = 0;

            /// @brief 创建目录（不会递归创建父目录）
            /// @return 成功返回 true，已存在返回 false
            virtual bool createDirectory(const std::filesystem::path& path) = 0;

            /// @brief 删除空目录
            /// @return 成功返回 true，目录不存在或不空返回 false
            virtual bool removeDirectory(const std::filesystem::path& path) = 0;

        protected:
            FileIO() = default;
        };

        // ---- 位运算重载 ----

        constexpr OpenMode operator|(OpenMode a, OpenMode b) noexcept
        {
            return static_cast<OpenMode>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
        }

        constexpr OpenMode operator&(OpenMode a, OpenMode b) noexcept
        {
            return static_cast<OpenMode>(static_cast<uint8_t>(a) & static_cast<uint8_t>(b));
        }

        constexpr bool hasFlag(OpenMode value, OpenMode flag) noexcept
        {
            return (static_cast<uint8_t>(value) & static_cast<uint8_t>(flag)) != 0;
        }

        /// @brief 返回当前进程可执行文件所在的绝对目录，不改变工作目录。
        /// @throws Error::Exception 无法取得完整路径时抛出 IO。
        std::filesystem::path executableDirectory();

        /// @brief 创建平台相关的 FileIO 实例
        /// @return unique_ptr<FileIO> 指向平台特定实现的实例
        std::unique_ptr<FileIO> createPlatformFileIO();

    }  // namespace FileIO
}  // namespace Incubator
