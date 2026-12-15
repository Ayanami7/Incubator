#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "app/common/startup_config.h"

namespace Incubator::FileIO
{
    class FileIO;
}

namespace Incubator::Editor
{
    /// @brief 解析后的编辑器用户配置路径与当前会话可写状态。
    struct UserConfigLayout
    {
        std::filesystem::path directory;
        std::string layoutIniPath;
        std::string recentFilePath;
        bool layoutWritable = false;
        bool recentWritable = false;
        std::string warning;
    };

    /// @brief 无参数或带参启动时按优先级决议后的编辑器初始目标。
    struct ResolvedStartupTarget
    {
        std::string projectRoot;
        std::string scenePath;
        std::vector<std::string> projectScenes;
        bool fromExplicitArgs = false;
        bool fromRecent = false;
        bool openScenePrompt = false;
    };

    /// @brief 获取系统默认个人配置目录（Windows 为 `%LOCALAPPDATA%/Incubator`，Debug 与 Release 共用）。
    std::filesystem::path defaultUserConfigDirectory();

    /// @brief 准备编辑器配置目录并检查 `layout.ini`、`recent.txt` 的可写性；失败时保留提示而不阻断启动。
    /// @param directory 目标配置目录；显式传入空路径时不读写系统默认目录。
    UserConfigLayout prepareUserConfigLayout(const std::filesystem::path& directory);

    /// @brief 检查场景路径是否可记入用户 `recent.txt`（需可定位独立项目且排除内置模板与测试夹具输入）。
    bool isRecentSceneRecordable(const std::filesystem::path& scenePath,
                                 const std::filesystem::path& templateRoot = {});

    /// @brief 从 `recent.txt` 读取原始记录条目（去空白并规范斜杠）。
    std::vector<std::string> readRecentSceneList(FileIO::FileIO& fileIO, const std::filesystem::path& recentPath);

    /// @brief 将最近场景列表写入 `recent.txt`；失败时写入可选错误说明并返回 false。
    bool writeRecentSceneList(FileIO::FileIO& fileIO, const std::filesystem::path& recentPath,
                              const std::vector<std::string>& entries, std::string* errorMessage = nullptr);

    /// @brief 按优先级决议编辑器启动目标：显式参数 > 最近有效用户场景 > 默认内置启动内容。
    ResolvedStartupTarget resolveStartupTarget(const App::EditorLaunchTarget& explicitLaunch,
                                               FileIO::FileIO& fileIO,
                                               const std::filesystem::path& recentPath,
                                               const std::string& defaultStartupScene,
                                               const std::filesystem::path& templateRoot = {});
}  // namespace Incubator::Editor
