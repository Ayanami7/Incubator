#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/common/orbit_camera.h"
#include "app/common/viewport_input.h"
#include "app/editor/assets/editor_lua_definitions.h"
#include "app/editor/assets/editor_primitives.h"
#include "app/editor/assets/editor_script_navigation.h"
#include "app/editor/editing/editor_operations.h"
#include "app/editor/viewport/camera_bookmarks.h"
#include "app/editor/viewport/gizmo.h"
#include "app/editor/viewport/orientation_gizmo.h"
#include "runtime/platform/input/input_state.h"
#include "runtime/render/frame_input.h"
#include "runtime/resource/asset_source.h"
#include "runtime/scene/entity.h"
#include "runtime/scene/transform.h"
#include "app/editor/viewport/selection_overlay.h"

namespace Incubator::FileIO
{
    class FileIO;
}

namespace Incubator::Render
{
    class Renderer;
}

namespace Incubator::Scene
{
    class Scene;
}

namespace Incubator::Editor
{
    class EditorApp;
    struct AssetThumbnailPreview;

    /// @brief 当前待确认的文件对话框动作类型。
    enum class FileAction
    {
        None,
        Open,
        SaveAs
    };

    /// @brief 因未保存修改而被拦截挂起的文档动作类型。
    enum class PendingAction
    {
        None,
        Open,
        Clear,
        New,
        Exit,
        SwitchProject,
        NewProject
    };

    /// @brief 新建项目时选用的模板类型。
    enum class ProjectTemplate
    {
        Studio,
        Blank
    };

    /// @brief Properties 面板连续属性编辑的互斥事务通道类型。
    enum class PanelTransactionKind
    {
        None,
        Entity,
        Material,
        Lighting,
        Shadows,
        Display,
        Background
    };

    /// @brief 不依赖 ImGui 的窗口级快捷键状态快照。
    struct ShortcutInput
    {
        bool focused = false;
        bool focusLost = false;
        bool inputQueueEmpty = true;
        bool wantTextInput = false;
        bool popupOpen = false;
        bool keyAlt = false;
        bool keySuper = false;
        bool keyCtrl = false;
        bool keyShift = false;
        bool mouseRightDown = false;
        bool mouseMiddleDown = false;
        bool wDown = false;
        bool eDown = false;
        bool rDown = false;
        bool xDown = false;
        bool zDown = false;
        bool yDown = false;
        bool sDown = false;
        bool dDown = false;
        bool deleteDown = false;
        bool endDown = false;
        bool hDown = false;
        bool f2Down = false;
        bool wPressed = false;
        bool ePressed = false;
        bool rPressed = false;
        bool xPressed = false;
        bool zPressed = false;
        bool yPressed = false;
        bool sPressed = false;
        bool dPressed = false;
        bool deletePressed = false;
        bool endPressed = false;
        bool hPressed = false;
        bool f2Pressed = false;
        bool escapePressed = false;
    };

    /// @brief 视口右键单击触发上下文菜单时携带的屏幕位置与命中实体。
    struct ViewportContextRequest
    {
        glm::vec2 screenPos{0.0f};
        Scene::EntityId hitEntity;
    };

    /// @brief 最近项目卡片条目摘要（零 ImGui 依赖）。
    struct RecentProjectEntry
    {
        std::string projectName;
        std::string sceneName;
        std::string scenePath;
        std::string projectRoot;
        bool exists = false;
    };

    /// @brief 视口一键专注最大化模式的纯 C++ 状态机（不污染 `layout.ini`）。
    struct FocusViewportState
    {
        bool active = false;
        bool savedObjects = true;
        bool savedProperties = true;
        bool savedAssets = true;
        bool savedConsole = true;

        void enter(bool& objectsOpen, bool& propertiesOpen, bool& assetsOpen, bool& consoleOpen) noexcept
        {
            if (active)
                return;
            savedObjects = objectsOpen;
            savedProperties = propertiesOpen;
            savedAssets = assetsOpen;
            savedConsole = consoleOpen;
            objectsOpen = false;
            propertiesOpen = false;
            assetsOpen = false;
            consoleOpen = false;
            active = true;
        }

        void exit(bool& objectsOpen, bool& propertiesOpen, bool& assetsOpen, bool& consoleOpen) noexcept
        {
            if (!active)
                return;
            objectsOpen = savedObjects;
            propertiesOpen = savedProperties;
            assetsOpen = savedAssets;
            consoleOpen = savedConsole;
            active = false;
        }

        void toggle(bool& objectsOpen, bool& propertiesOpen, bool& assetsOpen, bool& consoleOpen) noexcept
        {
            if (active)
                exit(objectsOpen, propertiesOpen, assetsOpen, consoleOpen);
            else
                enter(objectsOpen, propertiesOpen, assetsOpen, consoleOpen);
        }

        void clearOnManualPanelChange() noexcept
        {
            active = false;
        }
    };

    /// @brief 零 ImGui 依赖的编辑器纯 C++ 控制器。
    /// @note 统一承载文档工作流、未保存拦截、虚拟资产浏览、连续事务通道、视口 Gizmo/相机状态机与叠加图元组装。
    class EditorController
    {
    public:
        /// @brief 绑定当前编辑会话所属的项目根目录（场景位于 `<project>/scenes/`，资产位于 `<project>/assets/`）。
        void setProjectRoot(const std::filesystem::path& projectRoot);
        /// @brief 解除项目根目录绑定，恢复为无显式项目约束的过渡/沙盒模式。
        void clearProjectRoot() noexcept;
        /// @brief 获取当前绑定的项目根目录；未绑定时返回 std::nullopt。
        const std::optional<std::filesystem::path>& projectRoot() const noexcept
        {
            return projectRoot_;
        }
        /// @brief 将物理或项目路径转换为适合在当前会话界面显示的场景路径（项目内显示相对路径）。
        std::string displayScenePath(std::string_view path) const;

        /// @brief 初始化控制器关联的渲染器并在指定场景路径非空时加载初始场景。
        void initialize(EditorApp& app, std::string_view path);

        /// @brief 仅绑定渲染器（用于无窗口/测试场景下初始化底层操作）。
        void initialize(Render::Renderer& renderer);

        /// @brief 获取底层编辑操作与历史管理器。
        EditorOperations& operations() noexcept
        {
            return operations_;
        }

        /// @brief 获取底层编辑操作与历史管理器（只读）。
        const EditorOperations& operations() const noexcept
        {
            return operations_;
        }

        /// @brief 使用默认测试模型快捷创建实体。
        Scene::EntityId createEntity(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        Scene::EntityId createEntity(EditorApp& app);
        /// @brief 按需将内置基础几何体复制到当前项目并以 PBR 模式创建贴地实体。
        Scene::EntityId createPrimitive(EditorApp& app, PrimitiveKind kind);
        /// @brief 创建一个无模型的空节点并选中，记入 1 步撤销。
        Scene::EntityId createEmptyObject(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                          std::string name = "Empty Object");
        Scene::EntityId createEmptyObject(EditorApp& app, std::string name = "Empty Object");
        /// @brief 纯 CPU 校验：将 `childId` 挂接到 `newParentId`（无效表示解绑为根节点）是否合法且无循环。
        static bool canReparentEntity(const Scene::Scene& scene, Scene::EntityId childId,
                                      Scene::EntityId newParentId) noexcept;

        /// @brief 列出虚拟目录；失败显示独立错误，不将访问失败当作空目录。
        bool browseDirectory(std::string_view path = {});
        /// @brief 查询当前资产源中是否存在可定位的文件。
        bool canLocateAsset(const Resource::AssetSource& source, std::string_view path) const;
        /// @brief 浏览源文件的父目录并高亮其规范化虚拟路径。
        bool locateAsset(const Resource::AssetSource& source, std::string_view path);
        /// @brief 首次请求时枚举资产源的 HDRI，后续复用结果。
        const std::vector<std::string>& hdriAssets(const Resource::AssetSource& source);
        /// @brief 重新枚举并排序资产源内的 HDRI 虚拟路径。
        void refreshHdriAssets(const Resource::AssetSource& source);
        /// @brief 返回当前虚拟目录；空字符串表示资产根。
        const std::string& assetDirectory() const noexcept
        {
            return assetDirectory_;
        }
        /// @brief 返回本次目录发现结果；不表示 CPU 加载或 GPU 准备状态。
        const std::vector<Resource::AssetEntry>& assetEntries() const noexcept
        {
            return assetEntries_;
        }
        /// @brief 返回本次目录访问错误；成功列出空目录时为空。
        const std::string& assetError() const noexcept
        {
            return assetError_;
        }
        /// @brief 返回上一级虚拟目录；根目录保持为根。
        bool parentDirectory();

        /// @brief 导入外部模型，刷新并定位新模型，返回此次导入的虚拟路径。
        std::optional<std::string> importExternalModel(Resource::AssetSource& assetSource,
                                                       const std::filesystem::path& externalPath);
        std::optional<std::string> importExternalModel(EditorApp& app, const std::filesystem::path& externalPath);
        /// @brief 在当前活动项目的 assets/scripts/ 下独占新建默认 Lua 脚本并刷新聚焦。
        /// @note 文件操作不改变场景选择、脏状态或 Undo/Redo 历史；刷新失败时仍返回已创建路径。
        std::optional<std::string> createScript(Resource::AssetSource& assetSource, std::string_view rawName,
                                                std::string* outError = nullptr);
        std::optional<std::string> createScript(EditorApp& app, std::string_view rawName,
                                                std::string* outError = nullptr);
        /// @brief 注入外部编辑器查找与进程启动器（仅供测试捕获启动请求）。
        void setExternalLauncher(LaunchProcessFn launcher, ExternalToolPaths toolPaths = defaultExternalToolPaths(),
                                 FileExistsFn fileExists = {});
        /// @brief 使用 VS Code（回退 Notepad）打开活动项目内已存在的 Lua 脚本。
        bool openScript(const Resource::AssetSource& assetSource, std::string_view virtualPath,
                        std::optional<uint32_t> line = std::nullopt, std::string* outError = nullptr);
        bool openScript(EditorApp& app, std::string_view virtualPath,
                        std::optional<uint32_t> line = std::nullopt, std::string* outError = nullptr);
        /// @brief 在系统资源管理器中定位并选中活动项目内已存在的 Lua 脚本。
        bool revealScript(const Resource::AssetSource& assetSource, std::string_view virtualPath,
                          std::string* outError = nullptr);
        bool revealScript(EditorApp& app, std::string_view virtualPath, std::string* outError = nullptr);
        /// @brief 使用 VS Code 打开当前活动项目根目录（无 VS Code 时提示路径，不回退记事本）。
        bool openProjectInVsCode(std::string* outError = nullptr);
        /// @brief 对活动项目内脚本执行纯文本语法编译检查（不执行代码）；失败以 Script logger 记录一次。
        ScriptSyntaxCheckResult checkScriptSyntax(const Resource::AssetSource& assetSource,
                                                  std::string_view virtualPath);
        ScriptSyntaxCheckResult checkScriptSyntax(EditorApp& app, std::string_view virtualPath);
        /// @brief 将部署的 LuaLS API 声明导出到活动项目 .incubator/scripting/incubator.lua。
        std::optional<LuaDefinitionsResult> generateLuaApiDefinitions(FileIO::FileIO& fileIO,
                                                                      bool confirmOverwrite = false);
        std::optional<LuaDefinitionsResult> generateLuaApiDefinitions(EditorApp& app, bool confirmOverwrite = false);
        /// @brief 覆盖 LuaLS 声明源路径（主要用于测试缺失源与部署隔离）。
        void setLuaDefinitionsSourcePath(std::optional<std::filesystem::path> sourcePath) noexcept
        {
            luaDefinitionsSourcePath_ = std::move(sourcePath);
        }
        /// @brief 返回文档/项目切换递增序号（用于清除过期的脚本失败导航）。
        uint64_t documentGeneration() const noexcept
        {
            return documentGeneration_;
        }
        /// @brief 返回当前目录中最近导入并定位的模型路径，空串表示没有定位项。
        const std::string& focusedAssetPath() const noexcept
        {
            return focusedAssetPath_;
        }
        /// @brief 高亮目录列表中刚点击的虚拟路径。
        void focusAsset(std::string_view path) { focusedAssetPath_ = path; }
        /// @brief 显式重载此次会话已缓存的模型变体，返回操作是否成功。
        bool reloadAsset(Scene::Scene& scene, std::string_view virtualPath);
        bool reloadAsset(EditorApp& app, std::string_view virtualPath);
        /// @brief 获取可见资产的缩略图，并在本帧有预算时尝试生成。
        AssetThumbnailPreview assetThumbnail(EditorApp& app, const Resource::AssetEntry& entry);

        /// @brief 使用统一预览选项准备模型，成功后才创建并选中实体；失败保留原场景和文件关联。
        bool addModel(Scene::Scene& scene, const std::array<float, 4>& clearColor, std::string_view path,
                      const Scene::Transform& transform = Scene::Transform{});
        bool addModel(EditorApp& app, std::string_view path, const Scene::Transform& transform = Scene::Transform{});

        /// @brief 返回已准备模型的缓存项数。
        size_t cachedModels() const
        {
            return operations_.cachedModels();
        }
        /// @brief 显式清理未使用的模型缓存。
        size_t collectUnusedModels()
        {
            return operations_.collectUnusedModels();
        }

        void selectModel(bool useObj) noexcept
        {
            useObj_ = useObj;
        }
        bool useObjModel() const noexcept
        {
            return useObj_;
        }

        /// @brief 保存场景。省略扩展名时补充 .json，拒绝其他扩展名。
        bool save(const Scene::Scene& scene, const std::array<float, 4>& clearColor, FileIO::FileIO* fileIO,
                  std::string_view path);
        bool save(EditorApp& app, std::string_view path);

        /// @brief 保存到当前关联文件；没有文件关联时转入另存确认。
        bool save(const Scene::Scene& scene, const std::array<float, 4>& clearColor, FileIO::FileIO* fileIO);
        bool save(EditorApp& app);

        /// @brief 从指定路径加载场景并同步相机与控制器状态。
        bool load(std::unique_ptr<Scene::Scene>& scene, std::array<float, 4>& clearColor, FileIO::FileIO* fileIO,
                  std::string_view path, bool rethrow = false);
        bool load(EditorApp& app, std::string_view path, bool rethrow = false);

        void beginSaveAs() noexcept;
        void beginOpen() noexcept;
        void cancelFileAction() noexcept;

        FileAction fileAction() const noexcept
        {
            return fileAction_;
        }
        PendingAction pendingAction() const noexcept
        {
            return pendingAction_;
        }
        bool pendingSaveAs() const noexcept
        {
            return pendingSaveAs_;
        }
        bool exitRequested() const noexcept
        {
            return exitRequested_;
        }
        void clearExitRequested() noexcept
        {
            exitRequested_ = false;
        }

        void requestSave() noexcept
        {
            saveRequested_ = true;
        }
        bool consumeSaveRequested() noexcept;

        /// @brief 请求打开场景；若当前存在未保存修改则挂起 PendingAction::Open。
        bool requestOpen(Scene::Scene& scene, std::array<float, 4>& clearColor);
        void requestOpen(EditorApp& app);

        /// @brief 请求清空场景；若当前存在未保存修改则挂起 PendingAction::Clear。
        bool requestClear(Scene::Scene& scene, std::array<float, 4>& clearColor);
        void requestClear(EditorApp& app);

        /// @brief 经未保存确认开启空白文档。
        void requestNew(EditorApp& app);

        /// @brief 请求退出编辑器；无未保存修改时置位 exitRequested_，否则挂起 PendingAction::Exit。
        bool requestExit(Scene::Scene& scene, std::array<float, 4>& clearColor);
        void requestExit(EditorApp& app);

        /// @brief 响应窗口关闭请求；存在未保存修改时返回 true（需阻止关闭）并挂起 PendingAction::Exit。
        bool requestClose(Scene::Scene& scene, std::array<float, 4>& clearColor);
        void requestClose(EditorApp& app);

        /// @brief 在未保存确认弹窗中点击 Save：已有路径时直接保存并继续挂起动作，否则转入 SaveAs。
        bool resolveUnsavedSave(Scene::Scene& scene, std::array<float, 4>& clearColor, FileIO::FileIO* fileIO);
        bool resolveUnsavedSave(EditorApp& app);

        /// @brief 在未保存确认弹窗中点击 Discard：直接执行挂起动作并清理挂起状态。
        bool discardPendingAction(Scene::Scene& scene, std::array<float, 4>& clearColor);
        bool discardPendingAction(EditorApp& app);

        /// @brief 取消未保存确认流程并清理挂起状态。
        void cancelPendingAction() noexcept;

        void operationPath(std::string_view path);
        std::vector<char>& pathBufferData() noexcept
        {
            return scenePath_;
        }
        const std::vector<char>& pathBufferData() const noexcept
        {
            return scenePath_;
        }

        /// @brief 扫描 assets/scenes 及当前关联场景所在目录下的 .json 文件，目录缺失或异常时静默返回空列表。
        void refreshSceneFiles(FileIO::FileIO& fileIO);
        void refreshSceneFiles(EditorApp& app);
        /// @brief 返回最近一次扫描并去重排序后的规范化相对场景路径列表。
        const std::vector<std::string>& sceneFiles() const noexcept
        {
            return sceneFiles_;
        }

        /// @brief 配置最近场景持久化文件路径与可写状态（默认为空，不向工作目录写文件）。
        void setRecentStoragePath(std::string storagePath, bool writable = true);
        const std::string& recentStoragePath() const noexcept
        {
            return recentStoragePath_;
        }
        /// @brief 配置引擎内置模板目录根，用于将模板打开操作排除出最近记录。
        void setTemplateRoot(std::filesystem::path templateRoot);
        /// @brief 配置默认 Studio 副本目录与 Studio 模板项目目录，用于随时创建新副本或恢复缺失项目。
        void setStudioPaths(std::filesystem::path defaultStudioRoot, std::filesystem::path studioTemplateRoot);
        /// @brief 配置 `projects_root.txt` 路径、可写状态及当前生效的自定义项目根目录。
        void setProjectsRootConfig(std::filesystem::path configPath, bool writable,
                                   std::filesystem::path configuredRoot = {});
        /// @brief 获取用户显式配置的项目根目录（未配置时为空路径）。
        const std::filesystem::path& configuredProjectsRoot() const noexcept
        {
            return configuredProjectsRoot_;
        }
        /// @brief 获取当前生效的默认新建项目父目录。
        std::filesystem::path effectiveProjectsDirectory() const;
        /// @brief 注册项目切换前清理回调（用于释放视图层持有的旧模型材质预览等 GPU 纹理引用）。
        void setBeforeProjectSwitchCallback(std::function<void(EditorApp&)> callback);
        const std::filesystem::path& defaultStudioRoot() const noexcept
        {
            return defaultStudioRoot_;
        }
        const std::filesystem::path& studioTemplateRoot() const noexcept
        {
            return studioTemplateRoot_;
        }

        /// @brief 请求打开“新建项目”对话框；若当前存在未保存修改则挂起 PendingAction::NewProject。
        bool requestNewProject(Scene::Scene& scene, std::array<float, 4>& clearColor);
        void requestNewProject(EditorApp& app);
        /// @brief 直接打开“新建项目”对话框并填充默认模板、名称与默认项目父目录。
        void beginNewProject();
        /// @brief 取消新建项目流程。
        void cancelNewProject() noexcept;
        bool isNewProjectOpen() const noexcept
        {
            return newProjectOpen_;
        }
        ProjectTemplate newProjectTemplate() const noexcept
        {
            return newProjectTemplate_;
        }
        void setNewProjectTemplate(ProjectTemplate tmpl) noexcept
        {
            newProjectTemplate_ = tmpl;
        }
        std::vector<char>& newProjectNameBuffer() noexcept
        {
            return newProjectName_;
        }
        const std::vector<char>& newProjectNameBuffer() const noexcept
        {
            return newProjectName_;
        }
        void setNewProjectName(std::string_view name);
        std::vector<char>& newProjectParentDirBuffer() noexcept
        {
            return newProjectParentDir_;
        }
        const std::vector<char>& newProjectParentDirBuffer() const noexcept
        {
            return newProjectParentDir_;
        }
        void setNewProjectParentDir(std::string_view path);
        bool newProjectSetAsDefaultRoot() const noexcept
        {
            return newProjectSetAsDefaultRoot_;
        }
        void setNewProjectSetAsDefaultRoot(bool value) noexcept
        {
            newProjectSetAsDefaultRoot_ = value;
        }
        /// @brief 返回当前新建项目表单组合出的目标完整路径（无效时返回空路径）。
        std::filesystem::path resolvedNewProjectPath() const;
        /// @brief 创建新建项目（Studio 或 Blank）并按需写回 `projects_root.txt`。
        bool confirmCreateNewProject(FileIO::FileIO* fileIO, std::filesystem::path* outProjectRoot = nullptr,
                                     std::string* outInitialScene = nullptr);
        /// @brief 创建新建项目并在成功后立即切换至新项目会话。
        bool confirmCreateNewProject(EditorApp& app);

        /// @brief 请求运行期切换项目；若存在未保存修改则挂起 PendingAction::SwitchProject。
        bool requestSwitchProject(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                  const std::filesystem::path& projectRoot, std::string_view scenePath = {});
        bool requestSwitchProject(EditorApp& app, const std::filesystem::path& projectRoot,
                                  std::string_view scenePath = {});
        /// @brief 立即执行运行期项目切换（假设调用方已完成未保存确认）。
        bool switchProject(EditorApp& app, const std::filesystem::path& projectRoot,
                           std::string_view scenePath = {});
        const std::optional<std::filesystem::path>& pendingProjectRoot() const noexcept
        {
            return pendingProjectRoot_;
        }
        const std::optional<std::string>& pendingProjectScene() const noexcept
        {
            return pendingProjectScene_;
        }

        /// @brief 打开“从模板创建 Studio 副本”对话框并预填不覆盖现有作品的建议目录。
        void beginCreateStudioCopy(std::string_view initialMessage = {}, bool isError = false);
        /// @brief 取消创建 Studio 副本，保持现有项目目录和用户文件原样不动。
        void cancelCreateStudioCopy();
        bool isCreateStudioCopyOpen() const noexcept
        {
            return createStudioCopyOpen_;
        }
        std::vector<char>& studioCopyPathBuffer() noexcept
        {
            return studioCopyPath_;
        }
        const std::vector<char>& studioCopyPathBuffer() const noexcept
        {
            return studioCopyPath_;
        }
        void setStudioCopyPath(std::string_view path);
        const std::optional<std::string>& lastCreatedStudioScene() const noexcept
        {
            return lastCreatedStudioScene_;
        }
        /// @brief 执行从模板创建 Studio 副本；失败时报错且不写入最近场景记录，成功时登记新副本路径。
        bool confirmCreateStudioCopy(FileIO::FileIO* fileIO);
        bool confirmCreateStudioCopy(EditorApp& app);

        /// @brief 记录最近打开或保存的场景路径（去重并置顶，最多保留 8 条）。
        void recordRecentScene(std::string_view path);
        /// @brief 返回最近打开/保存的场景路径列表（按最近优先排序）。
        const std::vector<std::string>& recentScenes() const noexcept
        {
            return recentScenes_;
        }
        /// @brief 从已配置的轻量偏好文件读取最近场景列表；路径为空、文件不存在或读取失败时静默忽略。
        void loadRecentScenes(FileIO::FileIO* fileIO);
        /// @brief 从指定轻量偏好文件读取最近场景列表；文件不存在或读取失败时静默忽略。
        void loadRecentScenes(FileIO::FileIO* fileIO, std::string_view storagePath);
        /// @brief 将最近场景列表保存到已配置偏好文件；写入失败时提示且不阻断当前编辑。
        bool saveRecentScenes(FileIO::FileIO* fileIO);
        /// @brief 将最近场景列表保存到指定偏好文件；写入失败时返回 false。
        bool saveRecentScenes(FileIO::FileIO* fileIO, std::string_view storagePath) const;
        /// @brief 清空内存与持久化的最近场景列表。
        bool clearRecentScenes(FileIO::FileIO* fileIO);
        /// @brief 返回用于卡片式「Projects」弹窗展示的结构化最近项目条目。
        std::vector<RecentProjectEntry> recentProjectEntries() const;
        /// @brief 从最近记录中移除指定场景路径，并在配置可写时同步持久化。
        bool removeRecentScene(FileIO::FileIO* fileIO, std::string_view path);
        /// @brief 更新默认新建项目根目录并按需写回 `projects_root.txt`。
        bool updateDefaultProjectsDirectory(FileIO::FileIO* fileIO, const std::filesystem::path& directory);
        /// @brief 打开指定场景路径；有未保存修改时先进入确认流程（跨项目会拒绝）。
        void requestOpenPath(EditorApp& app, std::string_view path);
        /// @brief 从最近列表打开场景：同项目直接打开，跨项目走运行期项目切换。
        void requestOpenRecent(EditorApp& app, std::string_view path);

        /// @brief 确认当前文件对话框动作（Open 或 SaveAs），并在必要时完成挂起流程。
        bool confirmFileAction(std::unique_ptr<Scene::Scene>& scene, std::array<float, 4>& clearColor,
                               FileIO::FileIO* fileIO);
        bool confirmFileAction(Scene::Scene& scene, std::array<float, 4>& clearColor, FileIO::FileIO* fileIO);
        bool confirmFileAction(EditorApp& app);

        bool isDirty() const noexcept
        {
            return operations_.isDirty();
        }
        bool canUndo() const noexcept
        {
            return operations_.canUndo();
        }
        bool canRedo() const noexcept
        {
            return operations_.canRedo();
        }
        bool undo(Scene::Scene& scene, std::array<float, 4>& clearColor);
        bool undo(EditorApp& app);
        bool redo(Scene::Scene& scene, std::array<float, 4>& clearColor);
        bool redo(EditorApp& app);
        std::string_view undoLabel() const noexcept
        {
            return operations_.undoLabel();
        }
        std::string_view redoLabel() const noexcept
        {
            return operations_.redoLabel();
        }
        /// @brief 跳转至指定编辑历史步骤（`0` 为最早基线），自动结算并同步相机与光源选中。
        bool jumpToHistory(Scene::Scene& scene, std::array<float, 4>& clearColor, size_t targetStepIndex);
        bool jumpToHistory(EditorApp& app, size_t targetStepIndex);

        std::string statusText() const;
        const std::string& message() const noexcept
        {
            return operations_.message();
        }
        bool messageError() const noexcept
        {
            return operations_.messageError();
        }
        std::string_view scenePath() const noexcept
        {
            return operations_.currentFile();
        }

        Scene::EntityId selected() const noexcept
        {
            return operations_.selected();
        }
        std::span<const Scene::EntityId> selectedEntities() const noexcept { return operations_.selectedEntities(); }
        void select(Scene::EntityId id);
        void select(Scene::Scene& scene, std::array<float, 4>& clearColor, Scene::EntityId id);
        void select(EditorApp& app, Scene::EntityId id);
        /// @brief 按大纲当前可见顺序处理单选、Ctrl 反选及 Shift 区间选择。
        void selectInOutliner(Scene::Scene& scene, std::array<float, 4>& clearColor, Scene::EntityId id,
                              std::span<const Scene::EntityId> visible, bool ctrl, bool shift);

        /// @brief 同步视口是否启用了局部光源辅助图标（关闭时屏蔽视口光源点选）。
        void setLightGizmoEnabled(bool enabled) noexcept
        {
            lightGizmoEnabled_ = enabled;
        }
        bool lightGizmoEnabled() const noexcept
        {
            return lightGizmoEnabled_;
        }

        GizmoMode gizmoMode() const noexcept
        {
            return gizmoMode_;
        }
        void setGizmoMode(GizmoMode mode) noexcept;
        GizmoSpace gizmoSpace() const noexcept
        {
            return gizmoSpace_;
        }
        void setGizmoSpace(GizmoSpace space) noexcept;
        void toggleGizmoSpace() noexcept;
        /// @brief 返回会话内的吸附设置，可直接用于界面展示。
        const GizmoSnapSettings& snapSettings() const noexcept { return snapSettings_; }
        /// @brief 更新吸附设置并钳制非法步长。
        void setSnapSettings(GizmoSnapSettings settings) noexcept;
        GizmoAxis hoveredGizmoAxis() const noexcept
        {
            return hoveredGizmoAxis_;
        }
        bool gizmoDragging() const noexcept
        {
            return gizmoDrag_.active;
        }
        GizmoAxis activeGizmoAxis() const noexcept
        {
            return gizmoDrag_.active ? gizmoDrag_.axis : GizmoAxis::None;
        }

        void deleteSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        void deleteSelected(EditorApp& app);

        /// @brief 按世界 AABB 将顶层选中实体一键贴合参考地面（默认 `y = 0`），折叠为单步 Undo/Redo。
        bool snapSelectedToGround(Scene::Scene& scene, const std::array<float, 4>& clearColor, float groundY = 0.0f);
        bool snapSelectedToGround(EditorApp& app, float groundY = 0.0f);
        /// @brief 将多个顶层选中实体（至少 2 个）沿指定世界轴对齐，折叠为单步 Undo/Redo。
        bool alignSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor, AlignAxis axis, AlignMode mode,
                           AlignReference reference = AlignReference::Primary);
        bool alignSelected(EditorApp& app, AlignAxis axis, AlignMode mode,
                           AlignReference reference = AlignReference::Primary);
        /// @brief 将多个顶层选中实体（至少 3 个）沿指定世界轴按包围盒中心均匀分布，折叠为单步 Undo/Redo。
        bool distributeSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor, AlignAxis axis);
        bool distributeSelected(EditorApp& app, AlignAxis axis);

        bool setVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id, bool visible);
        bool setVisible(EditorApp& app, Scene::EntityId id, bool visible);
        /// @brief 结束当前手势并统一变更全部选中实体的可见性。
        bool setSelectedVisible(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool visible);
        bool setSelectedVisible(EditorApp& app, bool visible);
        /// @brief 显示场景内全部隐藏实体并折叠为单步撤销；无隐藏实体时不入栈、不置脏。
        bool showAll(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        bool showAll(EditorApp& app);
        /// @brief 重命名指定实体并记入 1 步撤销；名称未变化时不入栈、不置脏。
        bool renameEntity(Scene::Scene& scene, const std::array<float, 4>& clearColor, Scene::EntityId id,
                          std::string name);
        bool renameEntity(EditorApp& app, Scene::EntityId id, std::string name);
        /// @brief 消费由 `F2` 等快捷键触发的行内重命名请求。
        bool consumeRenameRequested() noexcept;
        /// @brief 先结算 Gizmo 与面板事务，再设置或解除实体的父级（保留局部变换）。
        bool setParent(Scene::Scene& scene, std::array<float, 4>& clearColor, Scene::EntityId id,
                       Scene::EntityId parent);
        bool setParent(EditorApp& app, Scene::EntityId id, Scene::EntityId parent);
        /// @brief 先结算 Gizmo 与面板事务，再为选中实体切换模型准备着色模式。
        bool setEntityShading(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::ShadingMode shading);
        bool setEntityShading(EditorApp& app, Render::ShadingMode shading);
        /// @brief 为全部持有模型的选中实体批量切换着色模式并折叠为单步撤销。
        bool setSelectedShading(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::ShadingMode shading);
        bool setSelectedShading(EditorApp& app, Render::ShadingMode shading);
        /// @brief 为选中实体批量重置局部位置、旋转或缩放并折叠为单步撤销。
        bool resetSelectedTransform(Scene::Scene& scene, const std::array<float, 4>& clearColor, bool resetPosition,
                                    bool resetRotation, bool resetScale);
        bool resetSelectedTransform(EditorApp& app, bool resetPosition, bool resetRotation, bool resetScale);
        /// @brief 先结算 Gizmo 与其他面板事务，再为选中实体设置 PBR 材质槽覆盖。
        bool setMaterialOverride(Scene::Scene& scene, std::array<float, 4>& clearColor,
                                 const Scene::MaterialOverride& overrideValue);
        bool setMaterialOverride(EditorApp& app, const Scene::MaterialOverride& overrideValue);
        /// @brief 先结算 Gizmo 与面板事务，再重置选中实体指定源材质槽的覆盖。
        bool resetMaterialOverride(Scene::Scene& scene, std::array<float, 4>& clearColor, uint32_t materialSlot);
        bool resetMaterialOverride(EditorApp& app, uint32_t materialSlot);
        /// @brief 先结算 Gizmo 与面板事务，再清除选中实体全部材质槽的覆盖。
        bool resetAllMaterialOverrides(Scene::Scene& scene, std::array<float, 4>& clearColor);
        bool resetAllMaterialOverrides(EditorApp& app);
        /// @brief 先结算 Gizmo 与面板事务，再更新场景光照并记一步历史。
        bool setLighting(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::Lighting lighting);
        bool setLighting(EditorApp& app, Render::Lighting lighting);
        /// @brief 创建一个默认 Point/Spot 局部光源实体并记一步历史（最多 16 盏）。
        bool addLocalLight(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::LocalLightType type);
        bool addLocalLight(EditorApp& app, Render::LocalLightType type);
        /// @brief 移除指定实体的局部光源组件（保留实体与层级）并记一步历史。
        bool removeLightEntity(Scene::Scene& scene, std::array<float, 4>& clearColor, Scene::EntityId id);
        bool removeLightEntity(EditorApp& app, Scene::EntityId id);
        /// @brief 先结算 Gizmo 与面板事务，再更新场景显示（色调映射与曝光）设置并记一步历史。
        bool setDisplay(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::DisplaySettings display);
        bool setDisplay(EditorApp& app, Render::DisplaySettings display);
        /// @brief 先结算 Gizmo 与面板事务，再更新场景阴影设置并记一步历史。
        bool setShadows(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::ShadowSettings shadows);
        bool setShadows(EditorApp& app, Render::ShadowSettings shadows);
        /// @brief 先结算 Gizmo 与面板事务，再更新场景 PBR IBL 开关并记一步历史。
        bool setIblEnabled(Scene::Scene& scene, std::array<float, 4>& clearColor, bool enabled);
        bool setIblEnabled(EditorApp& app, bool enabled);
        /// @brief 先结算 Gizmo 与面板事务，再更新场景 FXAA 开关并记一步历史。
        bool setFxaaEnabled(Scene::Scene& scene, std::array<float, 4>& clearColor, bool enabled);
        bool setFxaaEnabled(EditorApp& app, bool enabled);
        bool setEnvironmentPath(Scene::Scene& scene, std::array<float, 4>& clearColor, std::string_view path);
        bool setEnvironmentPath(EditorApp& app, std::string_view path);

        Scene::EntityId duplicateSelected(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        Scene::EntityId duplicateSelected(EditorApp& app);

        void clear(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        void clear(EditorApp& app);

        /// @brief 开启指定面板属性通道的连续事务；若已有其他通道事务激活则先自动提交。
        bool beginPanelTransaction(Scene::Scene& scene, const std::array<float, 4>& clearColor,
                                   PanelTransactionKind kind, std::string label = {});
        bool beginPanelTransaction(EditorApp& app, PanelTransactionKind kind, std::string label = {});

        /// @brief 提交当前激活的面板属性事务（若存在）。
        void commitPanelTransactions(Scene::Scene& scene, const std::array<float, 4>& clearColor);
        void commitPanelTransactions(EditorApp& app);

        /// @brief 取消并回滚当前激活的面板属性事务（若存在）。
        void cancelPanelTransactions(Scene::Scene& scene, std::array<float, 4>& clearColor);
        void cancelPanelTransactions(EditorApp& app);

        /// @brief 若底层已无进行中事务，则同步复位面板通道标记。
        void syncPanelTransactionState() noexcept;

        PanelTransactionKind activePanelTransaction() const noexcept
        {
            return activePanelTransaction_;
        }

        void cancelInteraction(Scene::Scene& scene, std::array<float, 4>& clearColor, bool windowUnavailable,
                               bool viewportVisible);
        void cancelInteraction(EditorApp& app);

        /// @brief 返回聚焦使用的边界；多选时合并可见实体，并纳入无模型实体的位置。
        std::optional<Math::Aabb> selectionFocusBounds(const Scene::Scene& scene) const;
        bool focusSelected(Scene::Scene& scene, Render::FrameExtent extent);
        bool focusSelected(EditorApp& app, Render::FrameExtent extent);

        void input(Scene::Scene& scene, std::array<float, 4>& clearColor, Render::FrameExtent extent,
                   const App::ViewportRegion& region, Input::PointerValue windowSize, const App::UiInput& uiInput,
                   float dragThreshold = 6.0f, float dpiScale = 1.0f);
        void input(EditorApp& app, Render::FrameExtent extent, const App::UiInput& uiInput, float dragThreshold = 6.0f);

        void resetCamera(Scene::Scene& scene);
        void resetCamera(EditorApp& app);

        /// @brief 访问项目级多机位相机书签管理器（只读）。
        const CameraBookmarkManager& cameraBookmarks() const noexcept
        {
            return cameraBookmarks_;
        }
        /// @brief 将当前相机机位保存/覆盖到指定槽位（`0..8`）并尝试写入项目级配置文件。
        bool saveCameraBookmarkSlot(EditorApp& app, size_t slotIndex, std::string name = {});
        /// @brief 启动向指定槽位（`0..8`）机位的平滑飞行过渡。
        bool flyToCameraBookmarkSlot(EditorApp& app, size_t slotIndex);
        /// @brief 删除指定槽位（`0..8`）机位并尝试写入项目级配置文件。
        bool removeCameraBookmarkSlot(EditorApp& app, size_t slotIndex);
        /// @brief 每帧推进相机书签飞行过渡；无进行中动画时零开销。
        bool updateCameraFlight(EditorApp& app, double deltaSeconds);
        /// @brief 根据当前项目根与场景路径同步书签活跃键，并按需重新加载项目书签文件。
        void syncCameraBookmarkScene(FileIO::FileIO* fileIO, bool reloadFile = false);

        void handleShortcuts(Scene::Scene& scene, std::array<float, 4>& clearColor, const ShortcutInput& state);
        void handleShortcuts(EditorApp& app, const ShortcutInput& state);

        /// @brief 同步本帧性能悬浮卡片逻辑尺寸（用于方向轴罗盘自动避让）。
        void setStatsOverlaySize(std::optional<glm::vec2> size) noexcept
        {
            statsOverlaySize_ = std::move(size);
        }
        /// @brief 返回当前方向轴罗盘的屏幕布局（区域过小时返回空值）。
        std::optional<OrientationGizmoLayout> orientationGizmoLayout(const Scene::Scene& scene,
                                                                     const App::ViewportRegion& region,
                                                                     float dpiScale = 1.0f) const noexcept;
        std::optional<OrientationAxis> hoveredOrientationAxis() const noexcept
        {
            return hoveredOrientationAxis_;
        }
        /// @brief 启动向指定世界方向轴正交视角的平滑飞行过渡。
        bool flyToOrientationAxis(Scene::Scene& scene, OrientationAxis axis);
        /// @brief 消费由视口右键单击触发的上下文菜单请求。
        std::optional<ViewportContextRequest> consumeViewportContextRequest() noexcept;
        /// @brief 组装纯 C++ 视口叠加辅助线段批次（先非高亮 Gizmo 轴、最后高亮轴，以及框选矩形）。
        ViewportOverlay buildViewportOverlay(const Scene::Scene& scene, Render::FrameExtent extent,
                                             const App::ViewportRegion& region, float dpiScale = 1.0f) const;
        ViewportOverlay buildViewportOverlay(EditorApp& app) const;

        Render::FrameExtent lastExtent() const noexcept
        {
            return extent_;
        }
        /// @brief 在视口布局更新后同步有效渲染尺寸，避免切换场景或失焦恢复后按钮聚焦失效。
        void syncViewportExtent(Render::FrameExtent extent) noexcept;

        static std::vector<char> pathBuffer(std::string_view path);

    private:
        struct MarqueeDragState
        {
            glm::vec2 startCursor;
            glm::vec2 currentCursor;
            bool active = false;
            bool additive = false;
            bool toggle = false;
        };

        void executePendingAction(Scene::Scene& scene, std::array<float, 4>& clearColor);
        bool deferOpen(Scene::Scene& scene, std::array<float, 4>& clearColor, const std::string& path);
        void cancelGizmoDrag(Scene::Scene& scene, std::array<float, 4>& clearColor);
        bool settleForDirtyCheck(Scene::Scene& scene, std::array<float, 4>& clearColor);
        void updateViewportSelection(const Scene::Scene& scene, Render::FrameExtent extent,
                                     const App::ViewportRegion& region, const App::UiInput& input,
                                     bool cameraGesture, float dragThreshold);
        std::optional<OverlayRect> marqueeRect(const App::ViewportRegion& region) const;
        void applyViewportSelection(std::span<const Scene::EntityId> hits, const MarqueeDragState& drag);

        static std::string_view creationPath(bool useObj);
        static Scene::Transform initialTransform(bool useObj);

        FileAction fileAction_ = FileAction::None;
        PendingAction pendingAction_ = PendingAction::None;
        std::optional<std::string> pendingOpenPath_;
        std::optional<std::filesystem::path> pendingProjectRoot_;
        std::optional<std::string> pendingProjectScene_;
        std::optional<uint64_t> discardedOpenRevision_;
        bool pendingSaveAs_ = false;
        bool exitRequested_ = false;
        EditorOperations operations_;
        bool browseDirectory(std::string_view path, const Resource::AssetSource* source);
        std::optional<std::string> resolveScenePath(std::string_view rawPath, bool forSave,
                                                    std::string& errorMessage) const;
        void recordAndPersistRecent(std::string_view path, FileIO::FileIO* fileIO);
        std::optional<std::filesystem::path> projectRoot_;
        std::filesystem::path templateRoot_;
        std::filesystem::path defaultStudioRoot_;
        std::filesystem::path studioTemplateRoot_;
        std::filesystem::path projectsRootConfigPath_;
        bool projectsRootConfigWritable_ = false;
        std::filesystem::path configuredProjectsRoot_;
        std::function<void(EditorApp&)> beforeProjectSwitch_;
        bool newProjectOpen_ = false;
        ProjectTemplate newProjectTemplate_ = ProjectTemplate::Studio;
        std::vector<char> newProjectName_ = pathBuffer("MyProject");
        std::vector<char> newProjectParentDir_ = pathBuffer("");
        bool newProjectSetAsDefaultRoot_ = false;
        std::string recentStoragePath_;
        bool recentStorageWritable_ = true;
        bool createStudioCopyOpen_ = false;
        std::vector<char> studioCopyPath_ = pathBuffer("");
        std::optional<std::string> lastCreatedStudioScene_;
        std::string assetDirectory_;
        std::string focusedAssetPath_;
        std::vector<Resource::AssetEntry> assetEntries_;
        std::optional<std::vector<std::string>> hdriAssets_;
        std::string assetError_;
        bool useObj_ = false;
        bool saveRequested_ = false;
        bool renameRequested_ = false;
        std::vector<char> scenePath_ = pathBuffer("");
        std::vector<std::string> sceneFiles_;
        std::vector<std::string> recentScenes_;
        App::OrbitCamera orbit_;
        CameraBookmarkManager cameraBookmarks_;
        Scene::EntityId outlinerAnchor_;
        std::optional<MarqueeDragState> marqueeDrag_;
        Render::FrameExtent extent_{0, 0};
        PanelTransactionKind activePanelTransaction_ = PanelTransactionKind::None;
        bool shortcutSuspended_ = false;
        GizmoMode gizmoMode_ = GizmoMode::Translate;
        GizmoSpace gizmoSpace_ = GizmoSpace::World;
        GizmoSnapSettings snapSettings_{};
        GizmoAxis hoveredGizmoAxis_ = GizmoAxis::None;
        GizmoDragState gizmoDrag_{};
        bool lightGizmoEnabled_ = true;
        std::optional<glm::vec2> statsOverlaySize_;
        bool orientationGizmoActive_ = false;
        bool orientationGizmoDragging_ = false;
        glm::vec2 orientationGizmoStartCursor_{0.0f};
        std::optional<OrientationAxis> orientationGizmoStartAxis_;
        std::optional<OrientationAxis> hoveredOrientationAxis_;
        bool rightClickPending_ = false;
        bool rightClickDragged_ = false;
        glm::vec2 rightClickStart_{0.0f};
        std::optional<ViewportContextRequest> viewportContextRequest_;
        LaunchProcessFn externalLauncher_;
        std::optional<ExternalToolPaths> externalToolPaths_;
        FileExistsFn externalFileExists_;
        std::optional<std::filesystem::path> luaDefinitionsSourcePath_;
        uint64_t documentGeneration_ = 0;
    };
}  // namespace Incubator::Editor
