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
        std::string projectsRootFilePath;
        bool layoutWritable = false;
        bool recentWritable = false;
        bool projectsRootWritable = false;
        std::string warning;
    };

    /// @brief 默认 Studio 用户副本的初始化与状态检查结果。
    enum class StudioProjectStatus
    {
        Ready,                ///< 用户副本已存在且可用。
        CreatedFromTemplate,  ///< 用户副本原先不存在，已从模板完整创建。
        PartialMissing,       ///< 用户副本已存在但部分必需目录或资产缺失。
        TemplateMissing,      ///< 内置模板目录缺失或无效。
        CopyFailed            ///< 复制模板到用户目录时发生 I/O 或冲突错误。
    };

    /// @brief 默认 Studio 用户副本检查/初始化结果与提示信息。
    struct StudioProjectResult
    {
        StudioProjectStatus status = StudioProjectStatus::TemplateMissing;
        std::string projectRoot;
        std::string scenePath;
        std::string message;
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
        StudioProjectStatus studioStatus = StudioProjectStatus::Ready;
        std::string startupNotice;
        bool startupNoticeError = false;
    };

    /// @brief 获取系统默认个人配置目录（Windows 为 `%LOCALAPPDATA%/Incubator`，Debug 与 Release 共用）。
    std::filesystem::path defaultUserConfigDirectory();

    /// @brief 获取默认项目根目录；显式配置有效时优先使用，否则回退至系统文档目录 `Documents/Incubator`。
    std::filesystem::path defaultProjectsDirectory(const std::filesystem::path& configuredProjectsRoot = {});

    /// @brief 获取默认 Studio 用户副本目录（`<默认项目根目录>/Studio`）。
    std::filesystem::path defaultStudioProjectDirectory(const std::filesystem::path& configuredProjectsRoot = {});

    /// @brief 判断目录是否包含完整可读的内置 Studio 模板（`scenes/studio.json` 与 `assets/`）。
    bool isValidStudioTemplate(const std::filesystem::path& templateRoot);

    /// @brief 判断目录是否为有效项目目录（存在且包含 `assets/` 与 `scenes/` 目录）。
    bool isValidProjectDirectory(const std::filesystem::path& projectRoot, std::string* errorMessage = nullptr);

    /// @brief 扫描项目 `<projectRoot>/scenes/` 下的全部 `.json` 场景路径并排序去重（UTF-8 正斜杠）。
    std::vector<std::string> scanProjectScenes(const std::filesystem::path& projectRoot);

    /// @brief 在空或尚不存在的目标目录创建空白项目骨架（`assets/` 与 `scenes/main.json`），绝不覆写非空目录。
    bool createBlankProject(const std::filesystem::path& targetRoot, std::string& errorMessage,
                            FileIO::FileIO* fileIO = nullptr);

    /// @brief 将内置 Studio 模板完整复制到空或尚不存在的目标目录，不覆盖或递归清空已有用户内容。
    bool copyStudioTemplateToDirectory(const std::filesystem::path& targetRoot,
                                       const std::filesystem::path& templateRoot,
                                       std::string& errorMessage);

    /// @brief 按规则检查并初始化默认 Studio 用户副本：仅目录完全不存在时从模板复制，已存在则不覆盖。
    StudioProjectResult ensureStudioProject(const std::filesystem::path& studioRoot,
                                            const std::filesystem::path& templateRoot,
                                            FileIO::FileIO* fileIO = nullptr);

    /// @brief 准备编辑器配置目录并检查 `layout.ini`、`recent.txt` 的可写性；失败时保留提示而不阻断启动。
    /// @param directory 目标配置目录；显式传入空路径时不读写系统默认目录。
    UserConfigLayout prepareUserConfigLayout(const std::filesystem::path& directory);

    /// @brief 检查场景路径是否可记入用户 `recent.txt`（需可定位独立项目且排除内置模板与测试夹具输入）。
    bool isRecentSceneRecordable(const std::filesystem::path& scenePath,
                                 const std::filesystem::path& templateRoot = {});

    /// @brief 从 `projects_root.txt` 读取用户配置的项目根目录（仅接受绝对路径，缺失或无效时返回空路径）。
    std::filesystem::path readProjectsRootDirectory(FileIO::FileIO& fileIO, const std::filesystem::path& configPath);

    /// @brief 将用户配置的项目根目录写入 `projects_root.txt`；失败时写入可选错误说明并返回 false。
    bool writeProjectsRootDirectory(FileIO::FileIO& fileIO, const std::filesystem::path& configPath,
                                    const std::filesystem::path& projectsRoot, std::string* errorMessage = nullptr);

    /// @brief 从 `recent.txt` 读取原始记录条目（去空白并规范斜杠）。
    std::vector<std::string> readRecentSceneList(FileIO::FileIO& fileIO, const std::filesystem::path& recentPath);

    /// @brief 将最近场景列表写入 `recent.txt`；失败时写入可选错误说明并返回 false。
    bool writeRecentSceneList(FileIO::FileIO& fileIO, const std::filesystem::path& recentPath,
                              const std::vector<std::string>& entries, std::string* errorMessage = nullptr);

    /// @brief 按优先级决议编辑器启动目标：显式参数 > 最近有效用户场景 > 默认 Studio 用户副本/模板。
    ResolvedStartupTarget resolveStartupTarget(const App::EditorLaunchTarget& explicitLaunch,
                                               FileIO::FileIO& fileIO,
                                               const std::filesystem::path& recentPath,
                                               const std::string& defaultStartupScene,
                                               const std::filesystem::path& templateRoot = {},
                                               const std::filesystem::path& defaultStudioRoot = {});

    /// @brief 结合默认启动场景与模板根目录，解析内置 Studio 模板项目根路径。
    std::filesystem::path resolveStudioTemplateRoot(const std::string& defaultStartupScene,
                                                    const std::filesystem::path& templateRoot);

    /// @brief 生成尚不存在或为空的新 Studio 副本目录路径（若基目录已存在非空内容则顺延 `Studio (2)` 等），绝不覆写既有作品。
    std::filesystem::path suggestNewStudioDirectory(const std::filesystem::path& baseStudioRoot);
}  // namespace Incubator::Editor
