#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "runtime/platform/fileio/fileio.h"
#include "session_options.h"

namespace Incubator::App
{
    inline constexpr char DEFAULT_STARTUP_SCENE[] = "assets/templates/studio/scenes/studio.json";

    /// @brief 应用启动参数；场景内容由独立的场景文件保存。
    struct StartupConfig
    {
        SessionOptions options;
        std::string startupScene = DEFAULT_STARTUP_SCENE;

        StartupConfig();
    };

    /// @brief 解析 UTF-8 启动配置，省略字段使用默认值，未知字段忽略。
    /// @throws Error::Exception 格式或字段无效时抛出 CONFIG。
    StartupConfig decodeStartupConfig(std::string_view json);

    /// @brief 通过现有文件服务读取启动配置；文件不存在时返回默认值。
    /// @note 相对配置路径及其场景路径均按当前工作目录解析，不切换目录。
    /// @throws Error::Exception 读取失败时抛出 IO，配置无效时抛出 CONFIG；消息包含文件路径。
    StartupConfig readStartupConfig(FileIO::FileIO& fileIO, std::string_view path = "incubator.json");

    /// @brief 编辑器启动参数解析模式。
    enum class EditorLaunchMode
    {
        Default,  ///< 未显式指定 --project 或 --scene，交由默认/恢复策略处理。
        Project,  ///< 显式指定了 --project <目录>。
        Scene     ///< 显式指定了 --scene <场景文件>。
    };

    /// @brief 解析命令行启动目标后的结果（UTF-8 绝对规范路径）。
    struct EditorLaunchTarget
    {
        EditorLaunchMode mode = EditorLaunchMode::Default;
        std::string projectRoot;                 ///< 项目根目录；Default 模式下为空。
        std::string scenePath;                   ///< 确定直开的场景路径；多场景未选中或无场景时为空。
        std::vector<std::string> projectScenes;  ///< --project 目录下扫描到的场景文件路径列表。
    };

    /// @brief 收集当前进程命令行参数并统一转为 UTF-8（Windows 使用宽字符命令行接口，忽略可执行程序名）。
    std::vector<std::string> collectCommandLineArgs(int argc, const char* const* argv);

    /// @brief 从场景路径向上查找最近的 scenes 与 assets 同级目录，兼容只有 scenes 的项目。
    /// @throws Error::Exception 路径无效、非 .json 或不在有效项目 `scenes/` 结构下时抛出 CONFIG。
    std::filesystem::path deriveProjectRootFromSceneFile(const std::filesystem::path& scenePath);

    /// @brief 在切换工作目录前解析编辑器命令行参数（支持互斥的 `--project <dir>` 与 `--scene <file>`）。
    /// @throws Error::Exception 参数语法错误、互斥冲突或目标项目/场景无效时抛出 CONFIG。
    EditorLaunchTarget parseEditorLaunchArgs(std::span<const std::string_view> args,
                                             const std::filesystem::path& launchWorkingDirectory);
}  // namespace Incubator::App
