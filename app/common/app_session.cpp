#include "app_session.h"

#include <imgui.h>

#include <chrono>
#include <thread>
#include <utility>

#include "app/common/ui_input.h"
#include "app/common/viewport.h"
#include "runtime/core/error/error.h"
#include "runtime/core/log/logger.h"
#include "runtime/core/path/path.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/game/game_session.h"
#include "runtime/render/integration/imgui_renderer.h"
#include "runtime/resource/loader/model_loader.h"
#include "runtime/resource/loader/float_texture_resource.h"
#include "runtime/resource/loader/shader_loader.h"
#include "runtime/resource/loader/shader_resource.h"
#include "runtime/resource/loader/texture_loader.h"
#include "runtime/resource/resource_manager.h"
#include "runtime/resource/resource_registry.h"
#include "runtime/scene/scene_frame.h"

namespace Incubator::App
{
    namespace
    {
        template <class ResourceT, size_t N>
        std::array<Resource::CpuResource, N> requireResources(Resource::ResourceType type,
                                                              const std::array<std::string_view, N>& paths,
                                                              const char* errorMessage)
        {
            auto& manager = Resource::ResourceManager::instance();
            std::array<Resource::CpuResource, N> holds;
            bool ok = true;
            for (size_t i = 0; i < N; ++i)
            {
                holds[i] = manager.hold<ResourceT>(type, paths[i]);
                ok &= holds[i].template get<ResourceT>() != nullptr;
            }
            if (!ok)
                throw Error::Exception(Error::Code::RENDER, errorMessage);
            return holds;
        }
    }  // namespace

    AppSession::AppSession(std::string name, const SessionOptions& options, std::unique_ptr<FileIO::FileIO> fileIO)
        : name_(std::move(name)),
          options_(options),
          fileIO_(std::move(fileIO)),
          clearColor_(options.clearColor)
    {
        auto& manager = Resource::ResourceManager::instance();
        // 注册任何路由或启用路由清理前，先检查完整路由表。
        if (!manager.loadersEmpty() || manager.assetSource())
            throw Error::Exception(Error::Code::CONFIG, name_ + " requires an empty Loader route table");
        if (!fileIO_)
            throw Error::Exception(Error::Code::CONFIG, name_ + " requires FileIO");
        if (options_.engineAssetRoot.empty() || !Utils::Utf8::isValid(options_.engineAssetRoot))
            throw Error::Exception(Error::Code::CONFIG, name_ + " requires a valid engineAssetRoot");
        if (options_.projectAssetRoot.empty() || !Utils::Utf8::isValid(options_.projectAssetRoot))
            throw Error::Exception(Error::Code::CONFIG, name_ + " requires a valid projectAssetRoot");
        engineAssetSource_ =
            std::make_unique<Resource::AssetSource>(*fileIO_, Utils::Utf8::toFsPath(options_.engineAssetRoot));
        assetSource_ =
            std::make_unique<Resource::AssetSource>(*fileIO_, Utils::Utf8::toFsPath(options_.projectAssetRoot));
        manager.bindAssetSource(assetSource_.get());
        ownsRoutes_ = true;
        try
        {
            registerDefaultLoaders();
            const auto shaders = requireResources<Resource::ShaderResource, 4>(
                Resource::ResourceType::SHADER,
                {options_.vertexShader, options_.fragmentShader, options_.displayVertexShader,
                 options_.displayFragmentShader},
                "Cannot load application scene shaders");
            window_ = Window::createPlatformWindow(options.window);
            renderer_ = std::make_unique<Render::Renderer>(*window_, options.validation);
            renderer_->prepareSceneResources(*shaders[0].get<Resource::ShaderResource>(),
                                             *shaders[1].get<Resource::ShaderResource>());
            renderer_->prepareDisplayResources(*shaders[2].get<Resource::ShaderResource>(),
                                               *shaders[3].get<Resource::ShaderResource>());
            scene_ = std::make_unique<Scene::Scene>();
        }
        catch (...)
        {
            close();
            throw;
        }
    }

    AppSession::~AppSession()
    {
        close();
    }

    bool AppSession::isOpen() const
    {
        return renderer_ != nullptr;
    }

    void AppSession::requireOpen() const
    {
        if (!isOpen())
            throw Error::Exception(Error::Code::CONFIG, name_ + " is closed");
    }

    Window::Window& AppSession::window()
    {
        requireOpen();
        return *window_;
    }

    Render::Renderer& AppSession::renderer()
    {
        requireOpen();
        return *renderer_;
    }

    FileIO::FileIO& AppSession::fileIO()
    {
        requireOpen();
        return *fileIO_;
    }

    Resource::AssetSource& AppSession::engineAssetSource()
    {
        requireOpen();
        return *engineAssetSource_;
    }

    Resource::AssetSource& AppSession::assetSource()
    {
        requireOpen();
        return *assetSource_;
    }

    void AppSession::registerDefaultLoaders()
    {
        auto& manager = Resource::ResourceManager::instance();
        manager.registerLoader(Resource::ResourceType::SHADER,
                               std::make_unique<Resource::ShaderLoader>(*engineAssetSource_));
        manager.registerLoader(
            Resource::ResourceType::ENGINE_TEXTURE,
            std::make_unique<Resource::TextureLoader>(*engineAssetSource_, Resource::ResourceType::ENGINE_TEXTURE));
        manager.registerLoader(Resource::ResourceType::TEXTURE,
                               std::make_unique<Resource::TextureLoader>(*assetSource_));
        manager.registerLoader(Resource::ResourceType::MODEL,
                               std::make_unique<Resource::ModelLoader>(*assetSource_));
    }

    void AppSession::rebindProjectAssetRoot(const std::filesystem::path& projectAssetRoot)
    {
        requireOpen();
        if (projectAssetRoot.empty())
            throw Error::Exception(Error::Code::CONFIG, name_ + " requires a non-empty projectAssetRoot");
        const std::string rootUtf8 = Utils::Utf8::toUtf8String(projectAssetRoot);
        if (rootUtf8.empty() || !Utils::Utf8::isValid(rootUtf8))
            throw Error::Exception(Error::Code::CONFIG, name_ + " requires a valid UTF-8 projectAssetRoot");

        std::error_code ec;
        const auto absRoot = std::filesystem::absolute(projectAssetRoot, ec).lexically_normal();
        if (ec || !std::filesystem::exists(absRoot, ec) || !std::filesystem::is_directory(absRoot, ec))
        {
            throw Error::Exception(Error::Code::IO,
                                   name_ + " project asset root does not exist: '" + rootUtf8 + "'");
        }
        if (scene_ && scene_->entityCount() != 0)
        {
            throw Error::Exception(Error::Code::CONFIG,
                                   name_ + " requires an empty Scene before rebinding project asset root");
        }
        if (Resource::ResourceRegistry::instance().hasLiveResources())
        {
            throw Error::Exception(Error::Code::CONFIG,
                                   name_ + " requires zero live CPU resources before rebinding project asset root");
        }

        auto newSource = std::make_unique<Resource::AssetSource>(*fileIO_, absRoot);
        const std::string normalizedUtf8 = Utils::Utf8::toUtf8String(absRoot);

        // 先释放与旧项目绑定的 HDRI 环境缓存，避免新项目存在同名路径时误复用旧环境贴图。
        customIblResources_.reset();
        prepared_.ibl = false;
        activeEnvironmentPath_.clear();
        requestedEnvironmentPath_.reset();

        auto& manager = Resource::ResourceManager::instance();
        auto oldSource = std::move(assetSource_);
        const std::string oldRoot = options_.projectAssetRoot;
        try
        {
            manager.reset();
            manager.bindAssetSource(nullptr);
            assetSource_ = std::move(newSource);
            options_.projectAssetRoot = normalizedUtf8;
            manager.bindAssetSource(assetSource_.get());
            registerDefaultLoaders();
            sceneChanged_ = true;
            Log::Registry::get("app").info("Rebound project asset root to '{}'", normalizedUtf8);
        }
        catch (...)
        {
            manager.reset();
            if (manager.assetSource())
                manager.bindAssetSource(nullptr);
            assetSource_ = std::move(oldSource);
            options_.projectAssetRoot = oldRoot;
            if (assetSource_)
            {
                manager.bindAssetSource(assetSource_.get());
                registerDefaultLoaders();
            }
            throw;
        }
    }

    Scene::Scene& AppSession::scene()
    {
        requireOpen();
        return *scene_;
    }

    void AppSession::setScene(std::unique_ptr<Scene::Scene> scene)
    {
        requireOpen();
        if (!scene)
            throw Error::Exception(Error::Code::CONFIG, name_ + " requires a Scene");

        // 重开场景时允许失败的 HDRI 重试，并复用已加载的同路径环境。
        const auto& environmentPath = scene->environmentPath();
        if (requestedEnvironmentPath_ && *requestedEnvironmentPath_ == environmentPath &&
            activeEnvironmentPath_ != environmentPath)
            requestedEnvironmentPath_.reset();

        scene_ = std::move(scene);
        sceneChanged_ = true;
    }

    std::array<float, 4>& AppSession::clearColor()
    {
        requireOpen();
        return clearColor_;
    }

    const Render::ShadowSettings& AppSession::shadowSettings() const
    {
        requireOpen();
        return scene_->shadows();
    }

    bool AppSession::fxaaEnabled() const
    {
        requireOpen();
        return scene_->fxaaEnabled();
    }

    bool AppSession::iblEnabled() const
    {
        requireOpen();
        return scene_->iblEnabled();
    }

    bool& AppSession::wireframeEnabled()
    {
        requireOpen();
        return wireframeEnabled_;
    }

    void AppSession::setDebugLineBuilder(
        std::function<void(const Scene::SceneFrame&, std::vector<Render::DebugLine>&)> builder)
    {
        requireOpen();
        debugLineBuilder_ = std::move(builder);
        if (debugLineBuilder_)
            ensureDebugLineResources();
    }

    void AppSession::setSelectedEntitiesProvider(std::function<std::span<const Scene::EntityId>()> provider)
    {
        requireOpen();
        selectedEntitiesProvider_ = std::move(provider);
    }

    void AppSession::ensureOutlineResources()
    {
        if (prepared_.outline)
            return;
        const auto outlineShaders = requireResources<Resource::ShaderResource, 2>(
            Resource::ResourceType::SHADER,
            {options_.outlineMaskFragmentShader, options_.outlineCompositeFragmentShader},
            "Cannot load application outline shaders");
        renderer_->prepareOutlineResources(*outlineShaders[0].get<Resource::ShaderResource>(),
                                           *outlineShaders[1].get<Resource::ShaderResource>());
        prepared_.outline = true;
    }

    void AppSession::ensureFxaaResources()
    {
        if (prepared_.fxaa)
            return;
        const auto fxaa = requireResources<Resource::ShaderResource, 1>(
            Resource::ResourceType::SHADER, {options_.fxaaFragmentShader}, "Cannot load application FXAA shader");
        renderer_->prepareFxaaResources(*fxaa[0].get<Resource::ShaderResource>());
        prepared_.fxaa = true;
    }

    void AppSession::ensureDebugLineResources()
    {
        if (prepared_.debugLine)
            return;
        const auto debugShaders = requireResources<Resource::ShaderResource, 2>(
            Resource::ResourceType::SHADER, {options_.debugLineVertexShader, options_.debugLineFragmentShader},
            "Cannot load application debug line shaders");
        renderer_->prepareDebugLineResources(*debugShaders[0].get<Resource::ShaderResource>(),
                                             *debugShaders[1].get<Resource::ShaderResource>());
        prepared_.debugLine = true;
    }

    void AppSession::ensureEnvironment(std::string_view path)
    {
        if (requestedEnvironmentPath_ && *requestedEnvironmentPath_ == path)
            return;

        const auto engineTextureType = Resource::ResourceType::ENGINE_TEXTURE;
        const auto projectTextureType = Resource::ResourceType::TEXTURE;
        if (!brdfLut_.valid())
        {
            const auto lut = requireResources<Resource::FloatTextureResource, 1>(
                engineTextureType, {options_.iblBrdfLut}, "Cannot load application IBL BRDF LUT");
            brdfLut_ = renderer_->createTexture(*lut[0].get<Resource::FloatTextureResource>());
        }

        if (!path.empty())
        {
            try
            {
                if (!Path::hasExtension(path, "hdr"))
                    throw Error::Exception(Error::Code::CONFIG, "Expected a Radiance .hdr environment");
                // 文件读取和解码错误由 ResourceManager 记录，应用层负责回退。
                const auto hdr =
                    Resource::ResourceManager::instance().hold<Resource::FloatTextureResource>(projectTextureType, path);
                if (hdr)
                {
                    if (!prepared_.iblPrecompute)
                    {
                        const auto shaders = requireResources<Resource::ShaderResource, 3>(
                            Resource::ResourceType::SHADER,
                            {options_.iblEquirectFragmentShader, options_.iblIrradianceFragmentShader,
                             options_.iblPrefilterFragmentShader}, "Cannot load IBL precomputation shaders");
                        renderer_->prepareEnvironmentPrecomputeResources(*shaders[0].get<Resource::ShaderResource>(),
                                                                         *shaders[1].get<Resource::ShaderResource>(),
                                                                         *shaders[2].get<Resource::ShaderResource>());
                        prepared_.iblPrecompute = true;
                    }
                    auto upload = renderer_->createResources();
                    auto environment = renderer_->createResources();
                    const auto texture = renderer_->createTexture(upload, *hdr.get<Resource::FloatTextureResource>());
                    const auto ibl = renderer_->buildIblFromEquirectangular(environment, texture);
                    renderer_->prepareIblResources(ibl.irradiance, ibl.prefiltered, brdfLut_);
                    customIblResources_ = std::move(environment);
                    activeEnvironmentPath_ = path;
                    requestedEnvironmentPath_ = activeEnvironmentPath_;
                    prepared_.ibl = true;
                    return;
                }
            }
            catch (const Error::Exception& error)
            {
                Log::Registry::get("app").error("Cannot prepare HDRI '{}': {}", path, error.message());
            }
        }

        if (!prepared_.ibl || !activeEnvironmentPath_.empty())
        {
            if (!studioIrradiance_.valid())
            {
                const auto textures = requireResources<Resource::FloatTextureResource, 2>(
                    engineTextureType, {options_.iblIrradiance, options_.iblPrefiltered}, "Cannot load studio IBL");
                studioPrefiltered_ = renderer_->createTexture(*textures[1].get<Resource::FloatTextureResource>());
                studioIrradiance_ = renderer_->createTexture(*textures[0].get<Resource::FloatTextureResource>());
            }
            renderer_->prepareIblResources(studioIrradiance_, studioPrefiltered_, brdfLut_);
            customIblResources_.reset();
            activeEnvironmentPath_.clear();
            prepared_.ibl = true;
        }
        requestedEnvironmentPath_ = std::string(path);
    }

    void AppSession::ensureFrameResources(const Scene::SceneFrame& frame, std::string_view environment, bool hasLayout)
    {
        if (frame.iblEnabled || frame.display.skyboxEnabled)
            ensureEnvironment(environment);
        if (!hasLayout)
            return;
        if (frame.display.skyboxEnabled && !prepared_.skybox)
        {
            const auto skyboxShaders = requireResources<Resource::ShaderResource, 2>(
                Resource::ResourceType::SHADER, {options_.skyboxVertexShader, options_.skyboxFragmentShader},
                "Cannot load application skybox shaders");
            renderer_->prepareSkyboxResources(*skyboxShaders[0].get<Resource::ShaderResource>(),
                                              *skyboxShaders[1].get<Resource::ShaderResource>());
            prepared_.skybox = true;
        }
        if (frame.display.bloomEnabled && !prepared_.bloom)
        {
            const auto bloomShaders = requireResources<Resource::ShaderResource, 3>(
                Resource::ResourceType::SHADER,
                {options_.bloomPrefilterShader, options_.bloomDownsampleShader, options_.bloomUpsampleShader},
                "Cannot load application bloom shaders");
            renderer_->prepareBloomResources(*bloomShaders[0].get<Resource::ShaderResource>(),
                                             *bloomShaders[1].get<Resource::ShaderResource>(),
                                             *bloomShaders[2].get<Resource::ShaderResource>());
            prepared_.bloom = true;
        }
        if (frame.display.ssaoEnabled && !prepared_.ssao)
        {
            const auto shaders = requireResources<Resource::ShaderResource, 2>(
                Resource::ResourceType::SHADER, {options_.ssaoFragmentShader, options_.ssaoBlurFragmentShader},
                "Cannot load application SSAO shaders");
            renderer_->prepareSsaoResources(*shaders[0].get<Resource::ShaderResource>(),
                                             *shaders[1].get<Resource::ShaderResource>());
            prepared_.ssao = true;
        }
        if ((frame.shadow || Render::hasActiveSpotShadow(frame.lighting)) && !prepared_.shadow)
        {
            const auto shadowShaders = requireResources<Resource::ShaderResource, 3>(
                Resource::ResourceType::SHADER,
                {options_.shadowVertexShader, options_.shadowMaskVertexShader, options_.shadowMaskFragmentShader},
                "Cannot load application shadow shader");
            renderer_->prepareShadowResources(*shadowShaders[0].get<Resource::ShaderResource>(),
                                              *shadowShaders[1].get<Resource::ShaderResource>(),
                                              *shadowShaders[2].get<Resource::ShaderResource>());
            prepared_.shadow = true;
        }
    }

    const Render::SceneOutput& AppSession::sceneOutput() const
    {
        requireOpen();
        return sceneOutput_;
    }

    void AppSession::drawSceneImage()
    {
        const auto size = ImGui::GetContentRegionAvail();
        int w, h, fw, fh;
        window_->getWindowSize(w, h);
        window_->getFramebufferSize(fw, fh);
        sceneExtent_ = App::viewportExtent(size.x, size.y, w > 0 ? double(fw) / w : 0, h > 0 ? double(fh) / h : 0);
        if (sceneExtent_.width && sceneExtent_.height)
        {
            const bool fxaaEnabled = (layoutGameScene_ ? layoutGameScene_ : scene_.get())->fxaaEnabled();
            if (fxaaEnabled)
                ensureFxaaResources();
            sceneOutput_ = renderer_->prepareSceneTarget(sceneExtent_, fxaaEnabled);
            const auto origin = ImGui::GetCursorScreenPos();
            ImGui::Image(static_cast<ImTextureID>(renderer_->sceneImage(sceneOutput_)), size);
            const bool hovered = ImGui::IsItemHovered();
            if (hovered && (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1) || ImGui::IsMouseClicked(2)))
                ImGui::SetWindowFocus();
            viewportRegion_ = {{origin.x, origin.y}, {size.x, size.y}, hovered, ImGui::IsWindowFocused()};
            if (!layoutGameScene_)
                sceneDrawList_ = ImGui::GetWindowDrawList();
        }
    }

    void AppSession::requestExit()
    {
        exitRequested_ = true;
    }

    void AppSession::run(FrameCallbacks& callbacks)
    {
        requireOpen();
        try
        {
            if (!exitRequested_ && !window_->shouldClose() && callbacks.initialize)
                callbacks.initialize();
            auto previous = Clock::now();
            App::UiInputAdapter inputAdapter;
            while (!exitRequested_ && !window_->shouldClose())
            {
                window_->beginInputFrame();
                window_->pollEvents();
                if (!exitRequested_ && window_->shouldClose() && callbacks.closeRequested)
                    callbacks.closeRequested();
                if (exitRequested_ || window_->shouldClose())
                    break;
                const auto now = Clock::now();
                const FrameTime time{now, now - previous};
                previous = now;  // 每轮循环都推进时间，包括跳过渲染的循环。
                lastFrameTime_ = time;
                auto* game = callbacks.beginFrame ? callbacks.beginFrame() : nullptr;
                if (callbacks.update)
                    callbacks.update(time);
                if (exitRequested_ || window_->shouldClose())
                    break;
                const auto extent = renderer_->beginUiFrame();
                const bool unavailable = !extent || !window_->input().focused() || window_->input().focusLost();
                const bool cancelInput = unavailable || (!game && callbacks.layout && sceneChanged_);
                sceneChanged_ = false;
                const auto cancelInteraction = [&] {
                    if (game)
                        game->pause();
                    inputAdapter.cancel();
                    if (callbacks.cancelInteraction)
                        callbacks.cancelInteraction();
                };
                if (cancelInput)
                    cancelInteraction();
                if (!extent)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    continue;
                }
                sceneExtent_ = {};
                sceneOutput_ = {};
                viewportRegion_ = {};
                sceneDrawList_ = nullptr;
                if (callbacks.layout)
                {
                    layoutGameScene_ = game ? &game->scene() : nullptr;
                    callbacks.layout();
                    layoutGameScene_ = nullptr;
                }
                const auto renderExtent = callbacks.layout ? sceneExtent_ : *extent;
                const bool validViewport = renderExtent.width && renderExtent.height;
                if (!cancelInput && !validViewport)
                    cancelInteraction();
                const auto input = callbacks.layout ? inputAdapter.sampleViewport(window_->input(), viewportRegion_)
                                                    : inputAdapter.sample(window_->input());
                if (!cancelInput && validViewport)
                {
                    if (callbacks.input)
                        callbacks.input(renderExtent, input);
                    if (game)
                        game->tick(lastFrameTime_.deltaSeconds(), input.movement());
                }
                if (callbacks.ui)
                    callbacks.ui();
                if (exitRequested_ || window_->shouldClose())
                {
                    renderer_->imgui().endFrame();
                    break;
                }
                // 编辑回调可通过 setScene 替换场景，至此才借用编辑来源。
                const auto& source = game ? game->scene() : *scene_;
                const auto& background = game ? game->clearColor() : clearColor_;
                const bool editViewport = callbacks.layout && !game;
                const auto selected = (editViewport && selectedEntitiesProvider_) ? selectedEntitiesProvider_()
                                                                                 : std::span<const Scene::EntityId>{};
                const auto frame = Scene::extractSceneFrame(source, renderExtent, true, selected);
                renderer_->imgui().endFrame();
                if (frame)
                    ensureFrameResources(*frame, source.environmentPath(), static_cast<bool>(callbacks.layout));
                if (callbacks.layout && frame && !frame->outlineDraws.empty())
                    ensureOutlineResources();
                debugLines_.clear();
                if (editViewport && frame && debugLineBuilder_)
                    debugLineBuilder_(*frame, debugLines_);
                if (callbacks.layout && !debugLines_.empty())
                    ensureDebugLineResources();
                auto* data = renderer_->imgui().drawData();
                const auto record = [&](void* commands) { renderer_->imgui().recordDrawData(data, commands); };
                if (callbacks.layout && frame)
                {
                    auto frameInput = frame->input();
                    frameInput.debugLines = debugLines_;
                    frameInput.wireframe = !game && wireframeEnabled_;
                    renderer_->drawSceneTarget(sceneOutput_, frameInput, background, record);
                }
                else if (callbacks.layout)
                    renderer_->drawFrame({*extent, {}, {}}, background, record);
                else
                {
                    auto frameInput = frame->input();
                    frameInput.wireframe = !game && wireframeEnabled_;
                    // 直接渲染到交换链时不支持离屏阴影Pass，关闭本次帧输入的阴影字段以免越界提交。
                    frameInput.shadow.reset();
                    renderer_->drawFrame(frameInput, background, record);
                }
            }
            callbacks = {};
            close();
        }
        catch (...)
        {
            layoutGameScene_ = nullptr;
            callbacks = {};
            close();
            throw;
        }
    }

    void AppSession::setGpuCleanup(std::function<void()> cleanup)
    {
        gpuCleanup_ = std::move(cleanup);
    }

    void AppSession::close() noexcept
    {
        if (auto cleanup = std::move(gpuCleanup_))
            cleanup();
        debugLineBuilder_ = {};
        selectedEntitiesProvider_ = {};
        debugLines_.clear();
        sceneDrawList_ = nullptr;
        scene_.reset();
        if (ownsRoutes_)
        {
            Resource::ResourceManager::instance().reset();
            Resource::ResourceManager::instance().bindAssetSource(nullptr);
            ownsRoutes_ = false;
        }
        customIblResources_.reset();
        renderer_.reset();
        window_.reset();
        assetSource_.reset();
        engineAssetSource_.reset();
        fileIO_.reset();
    }
}  // namespace Incubator::App
