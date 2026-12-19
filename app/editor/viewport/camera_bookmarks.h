#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <glm/vec3.hpp>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace Incubator::App
{
    class OrbitCamera;
}

namespace Incubator::FileIO
{
    class FileIO;
}

namespace Incubator::Scene
{
    class Camera;
}

namespace Incubator::Editor
{
    /// @brief 单个命名相机机位书签（使用轨道相机参数表达）。
    struct CameraBookmark
    {
        std::string name;
        glm::vec3 target{0.0f};
        float yaw = 0.0f;
        float pitch = 0.0f;
        float distance = 6.0f;
        float fovDegrees = 45.0f;
    };

    /// @brief 校验相机书签各字段是否有限且位于合法区间。
    bool isValidCameraBookmark(const CameraBookmark& bookmark) noexcept;

    /// @brief 将弧度角差规范到 `[-pi, pi]` 以支持最短弧旋转插值。
    float shortestAngleDelta(float fromRadians, float toRadians) noexcept;

    /// @brief 纯 CPU 项目级多机位相机书签管理器与可打断平滑飞行状态机。
    class CameraBookmarkManager
    {
    public:
        static constexpr size_t MAX_SLOTS = 9;
        static constexpr double DEFAULT_FLIGHT_DURATION = 0.25;
        static constexpr std::string_view UNSAVED_SCENE_KEY = "__unsaved__";

        /// @brief 返回项目默认书签配置文件路径（`<projectRoot>/.incubator/camera_bookmarks.json`）。
        static std::filesystem::path projectBookmarksPath(const std::filesystem::path& projectRoot);

        /// @brief 从当前轨道相机与场景相机快照构造书签。
        static CameraBookmark captureFromCamera(const App::OrbitCamera& orbit, const Scene::Camera& camera,
                                                std::string name = {});

        /// @brief 将书签参数立即应用到轨道相机与场景相机。
        static void applyToCamera(const CameraBookmark& bookmark, App::OrbitCamera& orbit, Scene::Camera& camera);

        /// @brief 切换当前激活场景键并取消进行中的飞行动画。
        void setActiveSceneKey(std::string_view sceneKey);
        const std::string& activeSceneKey() const noexcept
        {
            return activeSceneKey_;
        }

        /// @brief 查询当前场景指定槽位（`0..8`）的书签；未设置或越界返回空指针。
        const CameraBookmark* slot(size_t index) const noexcept;
        /// @brief 保存或覆盖当前场景指定槽位（`0..8`）的书签；非法参数或越界返回 false。
        bool saveSlot(size_t index, CameraBookmark bookmark);
        /// @brief 删除当前场景指定槽位（`0..8`）的书签。
        bool removeSlot(size_t index);
        /// @brief 查找当前场景第一个空槽位；全部已占用时返回 `std::nullopt`。
        std::optional<size_t> findFirstEmptySlot() const noexcept;
        /// @brief 清空全部场景书签并取消进行中的飞行过渡。
        void clearAll() noexcept;

        /// @brief 从 JSON 文件读取项目级书签；文件不存在时保持空集合并返回 true。
        bool loadFromFile(FileIO::FileIO& fileIO, const std::filesystem::path& filePath,
                          std::string* errorMessage = nullptr);
        /// @brief 将全部场景书签写入 JSON 文件；失败时不抛出异常并返回 false。
        bool saveToFile(FileIO::FileIO& fileIO, const std::filesystem::path& filePath,
                        std::string* errorMessage = nullptr) const;

        /// @brief 启动从起始机位到目标机位的平滑飞行过渡（Cubic Ease-Out + 最短弧偏航）。
        bool startFlight(const CameraBookmark& from, const CameraBookmark& to,
                         double durationSeconds = DEFAULT_FLIGHT_DURATION);
        /// @brief 立即取消当前飞行过渡。
        void cancelFlight() noexcept;
        bool isFlying() const noexcept
        {
            return flight_.active;
        }
        /// @brief 推进飞行时间并返回插值后的机位状态；未处于飞行中时返回 `std::nullopt`。
        std::optional<CameraBookmark> updateFlight(double deltaSeconds);

    private:
        using SlotArray = std::array<std::optional<CameraBookmark>, MAX_SLOTS>;

        struct FlightState
        {
            bool active = false;
            CameraBookmark start{};
            CameraBookmark target{};
            double elapsed = 0.0;
            double duration = DEFAULT_FLIGHT_DURATION;
        };

        std::string activeSceneKey_{UNSAVED_SCENE_KEY};
        std::map<std::string, SlotArray> scenes_;
        FlightState flight_{};
    };
}  // namespace Incubator::Editor
