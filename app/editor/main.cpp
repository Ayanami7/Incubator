#include <exception>
#include <filesystem>
#include <string_view>
#include <utility>
#include <vector>

#include "app/common/startup_config.h"
#include "app/common/validation_mode.h"
#include "app/editor/editor_app.h"
#include "app/editor/editor_user_data.h"
#include "app/editor/ui/editor_view.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"

int main(int argc, char** argv)
{
    using namespace Incubator;
    Log::Registry::init(Log::Level::DEBUG);
    auto log = Log::Registry::get("editor");
    try
    {
        const std::filesystem::path launchDirectory = std::filesystem::current_path();
        const auto args = App::collectCommandLineArgs(argc, argv);
        std::vector<std::string_view> argViews;
        argViews.reserve(args.size());
        for (const auto& arg : args)
            argViews.push_back(arg);
        const auto launch = App::parseEditorLaunchArgs(argViews, launchDirectory);

        std::filesystem::current_path(FileIO::executableDirectory());
        log.info("Editor working directory: {}", Utils::Utf8::toUtf8String(std::filesystem::current_path()));
        auto fileIO = FileIO::createPlatformFileIO();
        auto config = App::readStartupConfig(*fileIO);
        config.options.validation = App::VALIDATION_MODE;

        const auto userConfig = Editor::prepareUserConfigLayout(Editor::defaultUserConfigDirectory());
        const auto templateRoot = Utils::Utf8::toFsPath(config.options.engineAssetRoot) / "templates";
        const auto studioTemplateRoot = Editor::resolveStudioTemplateRoot(config.startupScene, templateRoot);
        const auto defaultStudioRoot = Editor::defaultStudioProjectDirectory();
        const auto target = Editor::resolveStartupTarget(
            launch, *fileIO, Utils::Utf8::toFsPath(userConfig.recentFilePath), config.startupScene, templateRoot,
            defaultStudioRoot);

        Editor::EditorLaunchConfig launchConfig;
        launchConfig.defaultStudioRoot = defaultStudioRoot;
        launchConfig.studioTemplateRoot = studioTemplateRoot;
        launchConfig.openScenePrompt = target.openScenePrompt;
        launchConfig.startupNotice = target.startupNotice;
        launchConfig.startupNoticeError = target.startupNoticeError;

        const bool studioRecoveryNeeded =
            !target.fromExplicitArgs && !target.fromRecent &&
            (target.studioStatus == Editor::StudioProjectStatus::PartialMissing ||
             target.studioStatus == Editor::StudioProjectStatus::TemplateMissing ||
             target.studioStatus == Editor::StudioProjectStatus::CopyFailed);

        if (studioRecoveryNeeded)
        {
            if (target.studioStatus == Editor::StudioProjectStatus::PartialMissing && !target.projectRoot.empty())
            {
                const std::filesystem::path studioProjectRoot = Utils::Utf8::toFsPath(target.projectRoot);
                const std::filesystem::path studioAssets = studioProjectRoot / "assets";
                if (std::filesystem::is_directory(studioAssets))
                {
                    config.options.projectAssetRoot = Utils::Utf8::toUtf8String(studioAssets);
                    launchConfig.projectRoot = studioProjectRoot;
                }
                launchConfig.offerStudioRestorePrompt = Editor::isValidStudioTemplate(studioTemplateRoot);
            }
            else if (target.studioStatus == Editor::StudioProjectStatus::CopyFailed)
            {
                launchConfig.offerStudioRestorePrompt = Editor::isValidStudioTemplate(studioTemplateRoot);
            }
            // 模板或默认 Studio 异常时进入空白可编辑状态并提示，不覆写用户目录也不崩溃退出。
            launchConfig.startupScene.clear();
            log.warn("Starting Editor in blank state: {}", target.startupNotice);
        }
        else if (!target.projectRoot.empty())
        {
            const std::filesystem::path projectRoot = Utils::Utf8::toFsPath(target.projectRoot);
            config.options.projectAssetRoot = Utils::Utf8::toUtf8String(projectRoot / "assets");
            log.info("Project root: {}", target.projectRoot);
            log.info("Startup scene: {}", target.scenePath.empty() ? "(none)" : target.scenePath);

            launchConfig.startupScene = target.scenePath;
            launchConfig.projectRoot = projectRoot;
        }
        else
        {
            log.info("Startup scene: {}", target.scenePath);
            launchConfig.startupScene = target.scenePath;
        }

        Editor::EditorApp app(config.options, std::move(fileIO));
        app.run(Editor::makeCallbacks(std::move(launchConfig)));
    }
    catch (const Model::LoadError&)
    {
        // 资源门面已经记录模型或依赖的具体加载原因。
        return 1;
    }
    catch (const std::exception& error)
    {
        log.error("Editor failed: {}", error.what());
        return 1;
    }
    log.info("Editor shutdown complete");
    return 0;
}
