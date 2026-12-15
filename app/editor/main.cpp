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
        const auto target = Editor::resolveStartupTarget(
            launch, *fileIO, Utils::Utf8::toFsPath(userConfig.recentFilePath), config.startupScene, templateRoot);

        if (!target.projectRoot.empty())
        {
            const std::filesystem::path projectRoot = Utils::Utf8::toFsPath(target.projectRoot);
            config.options.projectAssetRoot = Utils::Utf8::toUtf8String(projectRoot / "assets");
            log.info("Project root: {}", target.projectRoot);
            log.info("Startup scene: {}", target.scenePath.empty() ? "(none)" : target.scenePath);

            Editor::EditorLaunchConfig launchConfig;
            launchConfig.startupScene = target.scenePath;
            launchConfig.projectRoot = projectRoot;
            launchConfig.openScenePrompt = target.openScenePrompt;

            Editor::EditorApp app(config.options, std::move(fileIO));
            app.run(Editor::makeCallbacks(std::move(launchConfig)));
        }
        else
        {
            log.info("Startup scene: {}", target.scenePath);
            Editor::EditorApp app(config.options, std::move(fileIO));
            app.run(Editor::makeCallbacks(target.scenePath));
        }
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
