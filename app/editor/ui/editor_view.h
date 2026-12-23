#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "app/editor/editor_app.h"
#include "app/editor/assets/editor_asset_browser.h"
#include "app/editor/ui/editor_command_palette.h"
#include "app/editor/editing/editor_controller.h"
#include "app/editor/ui/editor_log_buffer.h"
#include "app/editor/viewport/viewport_debug_lines.h"
#include "app/editor/ui/workspace.h"
#include "runtime/game/game_session.h"

namespace Incubator::Editor
{
    /// @brief 编辑器视图会话启动上下文（用于传入初始场景、项目根与 Studio 恢复提示状态）。
    struct EditorLaunchConfig
    {
        std::string startupScene;
        std::optional<std::filesystem::path> projectRoot;
        bool openScenePrompt = false;
        std::filesystem::path defaultStudioRoot;
        std::filesystem::path studioTemplateRoot;
        bool offerStudioRestorePrompt = false;
        std::string startupNotice;
        bool startupNoticeError = false;
    };

    /// @brief 实现 Editor 中的模型场景 ImGui 视图与交互转发。
    /// @note 业务逻辑与状态机由 EditorController 持有，实体与相机数据由 Runtime Scene 持有。
    class EditorView
    {
    public:
        using ExternalModelPicker = std::function<std::optional<std::filesystem::path>(EditorApp&)>;
        using ScreenshotPathPicker = std::function<std::optional<std::filesystem::path>(EditorApp&)>;
        using DirectoryPicker = std::function<std::optional<std::filesystem::path>(EditorApp&, std::string_view)>;
        /// @brief 构造场景视图，默认使用 EditorApp 的系统文件/目录选择框。
        explicit EditorView(ExternalModelPicker picker = &EditorApp::pickExternalModelFile,
                            ScreenshotPathPicker screenshotPicker = &EditorApp::pickScreenshotSavePath,
                            DirectoryPicker directoryPicker = &EditorApp::pickDirectory);

        EditorController& controller() noexcept
        {
            return controller_;
        }
        const EditorController& controller() const noexcept
        {
            return controller_;
        }

        void initialize(Editor::EditorApp& app, std::string_view path);
        void initialize(Editor::EditorApp& app, const EditorLaunchConfig& launch);

        /// @brief 在帧边界处理工具栏请求，返回本帧运行会话或空指针。
        Game::GameSession* beginFrame(EditorApp& app);
        /// @brief 窗口关闭请求先结束运行，再按编辑文档的未保存策略处理。
        void requestClose(EditorApp& app);
        /// @brief 失焦时只取消编辑模式的交互，运行暂停由 AppSession 处理。
        void cancelInteraction(EditorApp& app);

        void layout(Editor::EditorApp& app);
        void restoreLayout();

        void input(Editor::EditorApp& app, Render::FrameExtent extent, const App::UiInput& input);

        /// @brief 访问当前会话的 3D 调试辅助线显示开关（不进入场景持久化）。
        ViewportDebugOptions& debugOptions() noexcept
        {
            return debugOptions_;
        }
        const ViewportDebugOptions& debugOptions() const noexcept
        {
            return debugOptions_;
        }

        /// @brief 返回当前会话视口右上角性能悬浮卡片开关状态（不进入场景持久化）。
        bool statsOverlayVisible() const noexcept
        {
            return showStatsOverlay_;
        }
        /// @brief 切换一键最大化视口/专注预览模式（不污染 `layout.ini`）。
        void toggleFocusViewport() noexcept;

        bool focusViewportActive() const noexcept
        {
            return focusViewport_.active;
        }
        void openProjectsDialog() noexcept
        {
            if (!game_)
                projectsModalRequested_ = true;
        }

        /// @brief 同步回读最近一帧离屏视口图像并导出为 PNG 文件；无可用视口或写入失败返回 false。
        bool exportScreenshot(Editor::EditorApp& app, const std::filesystem::path& path);
        /// @brief 通过文件保存框选取路径并导出视口 PNG 截图。
        bool requestExportScreenshot(Editor::EditorApp& app);

        void ui(Editor::EditorApp& app);

    private:
        enum class PlayAction { None, Play, Pause, Resume, Stop };
        bool canPlay() const;
        void playLayout(EditorApp& app);
        void stopGame();

        enum class DocumentDialog { None, Unsaved, Open, SaveAs };

        void handleShortcuts(Editor::EditorApp& app);
        void registerCommands(EditorApp& app);
        void commandPalette(EditorApp& app);
        DocumentDialog requestedDocumentDialog() const;
        void documentDialogs(EditorApp& app);
        void createStudioCopyDialog(EditorApp& app);
        void newProjectDialog(EditorApp& app);
        void newScriptDialog(EditorApp& app);
        void resetNewScriptDialog() noexcept;
        void luaDefinitionsOverwriteDialog(EditorApp& app);
        void requestGenerateLuaDefinitions(EditorApp& app);
        void resetLuaDefinitionsDialog() noexcept;
        void projectsDialog(EditorApp& app);
        void saveCameraBookmarkDialog(EditorApp& app);
        void openProjectWithPicker(EditorApp& app);
        void aboutDialog(EditorApp& app);
        void drawToasts(EditorApp& app);

        void drawSelectionOverlay(Editor::EditorApp& app) const;
        void drawOrientationGizmo(Editor::EditorApp& app) const;
        /// @brief 打开资产面板并显示已定位的资产。
        void revealLocatedAsset() noexcept;
        /// @brief 清除最近一次脚本检查或 Play 失败的顶部导航信息。
        void clearScriptDiagnostic() noexcept;
        /// @brief 对指定脚本执行手动语法检查并同步 Console 导航条。
        void runScriptSyntaxCheck(EditorApp& app, std::string_view virtualPath);
        void syncScriptDiagnosticDocument() noexcept;
        void viewportContextMenu(Editor::EditorApp& app);
        void updateSmoothedFrameStats(double deltaSeconds) noexcept;
        void drawStatsOverlay(Editor::EditorApp& app);

        void assets(Editor::EditorApp& app);
        bool importModel(Editor::EditorApp& app);
        void viewportAssetTarget(EditorApp& app);

        void menu(Editor::EditorApp& app);

        void toolbar(Editor::EditorApp& app);

        void viewportToolbar(Editor::EditorApp& app);

        void snapStepControls();

        void statusBar(Editor::EditorApp& app);

        void objects(Editor::EditorApp& app);

        void properties(Editor::EditorApp& app);

        void objectProperties(Editor::EditorApp& app);
        void sceneProperties(Editor::EditorApp& app);
        void materialSection(Editor::EditorApp& app, const Scene::EntityView& entity, float labelWidth, float controlWidth);
        void clearMaterialPreviews(Editor::EditorApp& app);
        void drawMaterialPreviews(Editor::EditorApp& app, const Scene::EntityView& entity, size_t slot);

        bool selectionSummary(Editor::EditorApp& app);

        void consolePanel(EditorApp& app);

        EditorController controller_;
        std::optional<Game::GameSession> game_;
        PlayAction playAction_ = PlayAction::None;
        bool assetsGrid_ = false;
        AssetType assetFilter_ = AssetType::All;
        std::array<char, 128> assetSearch_{};
        bool viewportAssetDropped_ = false;
        EditorLogBuffer logBuffer_{512};
        ExternalModelPicker pickExternalModel_;
        ScreenshotPathPicker pickScreenshotPath_;
        DirectoryPicker pickDirectory_;
        ViewportDebugOptions debugOptions_{};
        bool showStatsOverlay_ = false;
        std::optional<ViewportContextRequest> activeViewportContext_;
        double statsAccumSeconds_ = 0.0;
        uint32_t statsAccumFrames_ = 0;
        double displayedCpuMs_ = 0.0;
        double displayedFps_ = 0.0;
        Workspace workspace_;
        std::unordered_set<uint64_t> collapsedEntities_;
        bool viewportOpen_ = true;
        bool objectsOpen_ = true;
        bool propertiesOpen_ = true;
        bool focusObjectName_ = false;
        bool assetsOpen_ = true;
        bool revealLocatedAsset_ = false;
        bool consoleOpen_ = true;
        bool consoleAutoScroll_ = true;
        ConsoleFilter consoleLevels_;
        uint64_t lastConsoleSequence_ = 0;
        uint64_t expandedConsoleEntry_ = 0;
        struct ScriptDiagnosticBanner
        {
            std::string source;
            std::string virtualPath;
            std::optional<uint32_t> line;
            std::string error;
            std::optional<std::filesystem::path> projectRoot;
            bool fileExists = false;
            double lastFileCheckTime = -1.0;
        };
        std::optional<ScriptDiagnosticBanner> lastScriptDiagnostic_;
        uint64_t lastObservedDocumentGeneration_ = 0;
        std::array<char, 128> consoleFilter_{};
        enum class InspectorPage { None, Object, Scene };
        InspectorPage inspectorPage_ = InspectorPage::None;
        size_t selectedMaterialSlot_ = 0;
        size_t previewMaterialSlot_ = 0;
        std::weak_ptr<const Model::PreparedModel> previewModel_;
        std::array<uint64_t, 4> materialPreviews_{};
        Scene::EntityId lastObjectEntity_;
        Scene::EntityId lastMaterialEntity_;
        Scene::EntityId rotationDraftEntity_;
        glm::quat rotationDraftQuat_{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 rotationDraftDegrees_{0.0f};
        std::array<char, 128> outlineFilter_{};
        Scene::EntityId inlineRenameEntity_;
        std::array<char, 128> inlineRenameBuffer_{};
        bool inlineRenameFocusPending_ = false;
        bool inlineRenameWasActive_ = false;
        DocumentDialog documentDialog_ = DocumentDialog::None;
        bool studioCopyModalOpen_ = false;
        bool newProjectModalOpen_ = false;
        bool newScriptModalRequested_ = false;
        bool newScriptModalOpen_ = false;
        bool revealCreatedScript_ = false;
        std::array<char, 128> newScriptName_{};
        std::string newScriptError_;
        std::optional<std::filesystem::path> newScriptProjectRoot_;
        bool luaDefsConfirmRequested_ = false;
        bool luaDefsConfirmOpen_ = false;
        std::string luaDefsConfirmTargetPath_;
        std::optional<std::filesystem::path> luaDefsConfirmProjectRoot_;
        bool projectsModalRequested_ = false;
        FocusViewportState focusViewport_{};
        bool saveCameraBookmarkRequested_ = false;
        std::array<char, 64> cameraBookmarkName_{};
        size_t cameraBookmarkTargetSlot_ = 0;
        EditorCommandPalette commands_;
        EditorToastQueue toasts_;
        std::array<char, 128> commandSearch_{};
        size_t commandSelection_ = 0;
        bool paletteRequested_ = false;
        bool aboutRequested_ = false;
        std::optional<uint64_t> aboutIconId_;
        const char* requestedPanelFocus_ = nullptr;
    };

    Editor::Callbacks makeCallbacks(std::string startupScene);
    Editor::Callbacks makeCallbacks(EditorLaunchConfig launch);
}  // namespace Incubator::Editor
