#include "app/editor/viewport/camera_bookmarks.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>
#include <limits>
#include <string>

#include "runtime/platform/fileio/fileio.h"

namespace
{
    namespace fs = std::filesystem;
    using namespace Incubator::Editor;

    struct BookmarkTempGuard
    {
        fs::path root;

        BookmarkTempGuard()
        {
            root = fs::temp_directory_path() /
                   ("incubator_bookmarks_cpu_" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::error_code ec;
            fs::remove_all(root, ec);
            fs::create_directories(root);
        }

        ~BookmarkTempGuard()
        {
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    };

    TEST(CameraBookmarksCpuTest, CrudValidationAndPerSceneIsolation)
    {
        CameraBookmarkManager manager;
        manager.setActiveSceneKey("scenes/main.json");
        EXPECT_EQ(manager.findFirstEmptySlot(), 0u);

        CameraBookmark valid{"Hero", {1.0f, 2.0f, 3.0f}, 0.5f, -0.3f, 8.0f, 40.0f};
        ASSERT_TRUE(manager.saveSlot(0, valid));
        ASSERT_NE(manager.slot(0), nullptr);
        EXPECT_EQ(manager.slot(0)->name, "Hero");
        EXPECT_EQ(manager.findFirstEmptySlot(), 1u);

        // 空名称自动命名为 Camera N。
        CameraBookmark unnamed{"", {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, 5.0f, 45.0f};
        ASSERT_TRUE(manager.saveSlot(3, unnamed));
        ASSERT_NE(manager.slot(3), nullptr);
        EXPECT_EQ(manager.slot(3)->name, "Camera 4");

        // 非法参数与越界槽位被拒绝。
        CameraBookmark nanTarget{"Bad", {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}, 0.0f, 0.0f, 5.0f, 45.0f};
        CameraBookmark badDist{"BadDist", {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, 0.0f, 45.0f};
        CameraBookmark badPitch{"BadPitch", {0.0f, 0.0f, 0.0f}, 0.0f, glm::half_pi<float>(), 5.0f, 45.0f};
        CameraBookmark badFov{"BadFov", {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, 5.0f, 179.0f};
        EXPECT_FALSE(manager.saveSlot(1, nanTarget));
        EXPECT_FALSE(manager.saveSlot(1, badDist));
        EXPECT_FALSE(manager.saveSlot(1, badPitch));
        EXPECT_FALSE(manager.saveSlot(1, badFov));
        EXPECT_FALSE(manager.saveSlot(9, valid));

        // 切换场景后书签相互隔离。
        manager.setActiveSceneKey("scenes/other.json");
        EXPECT_EQ(manager.slot(0), nullptr);
        manager.setActiveSceneKey("scenes/main.json");
        ASSERT_NE(manager.slot(0), nullptr);
        EXPECT_TRUE(manager.removeSlot(0));
        EXPECT_EQ(manager.slot(0), nullptr);
        EXPECT_FALSE(manager.removeSlot(0));
    }

    TEST(CameraBookmarksCpuTest, JsonRoundTripAndCorruptFileTolerance)
    {
        BookmarkTempGuard guard;
        auto fileIO = Incubator::FileIO::createPlatformFileIO();
        const fs::path path = CameraBookmarkManager::projectBookmarksPath(guard.root);

        // 文件不存在时读取应视为正常空集合。
        CameraBookmarkManager reader;
        std::string err;
        EXPECT_TRUE(reader.loadFromFile(*fileIO, path, &err));
        EXPECT_EQ(reader.slot(0), nullptr);

        // 写入并往返读取。
        CameraBookmarkManager writer;
        writer.setActiveSceneKey("scenes/studio.json");
        ASSERT_TRUE(writer.saveSlot(0, {"Front", {0.0f, 0.6f, 0.0f}, 0.2f, -0.15f, 3.2f, 35.0f}));
        ASSERT_TRUE(writer.saveSlot(2, {"CloseUp", {0.0f, 0.8f, -0.1f}, -0.8f, -0.05f, 1.4f, 40.0f}));
        ASSERT_TRUE(writer.saveToFile(*fileIO, path, &err)) << err;

        ASSERT_TRUE(reader.loadFromFile(*fileIO, path, &err)) << err;
        reader.setActiveSceneKey("scenes/studio.json");
        ASSERT_NE(reader.slot(0), nullptr);
        EXPECT_EQ(reader.slot(0)->name, "Front");
        EXPECT_NEAR(reader.slot(0)->distance, 3.2f, 1e-4f);
        EXPECT_EQ(reader.slot(1), nullptr);
        ASSERT_NE(reader.slot(2), nullptr);
        EXPECT_EQ(reader.slot(2)->name, "CloseUp");

        // 损坏 JSON 应优雅返回 false 且不崩溃。
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << "{ corrupt json";
        }
        EXPECT_FALSE(reader.loadFromFile(*fileIO, path, &err));
        EXPECT_FALSE(err.empty());
    }

    TEST(CameraBookmarksCpuTest, FlightUsesShortestYawArcCubicEaseOutAndSupportsCancel)
    {
        // 从 +170° 飞向 -170° 应沿最短弧旋转 +20°，而不是绕 -340°。
        const float startYaw = glm::radians(170.0f);
        const float endYaw = glm::radians(-170.0f);
        EXPECT_NEAR(shortestAngleDelta(startYaw, endYaw), glm::radians(20.0f), 1e-5f);

        CameraBookmarkManager manager;
        CameraBookmark from{"Start", {0.0f, 0.0f, 0.0f}, startYaw, 0.0f, 4.0f, 45.0f};
        CameraBookmark to{"End", {2.0f, 1.0f, 0.0f}, endYaw, -0.4f, 8.0f, 35.0f};
        ASSERT_TRUE(manager.startFlight(from, to, 0.25));
        EXPECT_TRUE(manager.isFlying());

        // 半程 t = 0.5 时 Cubic Ease-Out = 1 - 0.5^3 = 0.875。
        const auto mid = manager.updateFlight(0.125);
        ASSERT_TRUE(mid.has_value());
        EXPECT_TRUE(manager.isFlying());
        EXPECT_NEAR(mid->target.x, 2.0f * 0.875f, 1e-4f);
        EXPECT_NEAR(mid->yaw, startYaw + glm::radians(20.0f) * 0.875f, 1e-4f);

        // 用户打断立即停止飞行。
        manager.cancelFlight();
        EXPECT_FALSE(manager.isFlying());
        EXPECT_FALSE(manager.updateFlight(0.1).has_value());

        // 完整飞行收尾精确落到目标状态。
        ASSERT_TRUE(manager.startFlight(from, to, 0.25));
        const auto finished = manager.updateFlight(0.30);
        ASSERT_TRUE(finished.has_value());
        EXPECT_FALSE(manager.isFlying());
        EXPECT_EQ(finished->target, to.target);
        EXPECT_FLOAT_EQ(finished->distance, to.distance);
        EXPECT_FLOAT_EQ(finished->fovDegrees, to.fovDegrees);
    }
}  // namespace
