#include <exception>
#include <filesystem>
#include <utility>

#include "app/common/startup_config.h"
#include "app/common/validation_mode.h"
#include "demo_app.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/utils/utf8.h"
#include "showcase.h"

int main()
{
    using namespace Incubator;
    Log::Registry::init(Log::Level::DEBUG);
    auto log = Log::Registry::get("demo");
    try
    {
        std::filesystem::current_path(FileIO::executableDirectory());
        log.info("Demo working directory: {}", Utils::Utf8::toUtf8String(std::filesystem::current_path()));
        auto fileIO = FileIO::createPlatformFileIO();
        auto config = App::readStartupConfig(*fileIO);
        log.info("Startup scene: {}", config.startupScene);
        config.options.validation = App::VALIDATION_MODE;
        Demo::DemoApp app(config.options, std::move(fileIO));
        app.run(Demo::makeCallbacks(config.startupScene));
    }
    catch (const Model::LoadError&)
    {
        // 资源门面已经记录模型或依赖的具体加载原因。
        return 1;
    }
    catch (const std::exception& error)
    {
        log.error("Demo failed: {}", error.what());
        return 1;
    }
    log.info("Demo shutdown complete");
    return 0;
}
