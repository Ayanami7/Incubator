#include <gtest/gtest.h>

#include "app/editor/assets/editor_asset_browser.h"
#include "app/editor/ui/editor_log_buffer.h"

namespace Incubator::Test
{
    TEST(EditorAssetBrowserCpuTest, FiltersNamesAndSeparatesTexturesHdriAndScenes)
    {
        using enum Editor::AssetType;
        using Resource::AssetEntry;
        using Resource::AssetKind;
        const AssetEntry folder{"Models", "models", AssetKind::Directory};
        const AssetEntry model{"Helmet.GLB", "models/helmet.glb", AssetKind::Model};
        const AssetEntry texture{"Albedo.png", "models/albedo.png", AssetKind::Texture};
        const AssetEntry environment{"Studio.HDR", "studio.hdr", AssetKind::Texture};
        const AssetEntry scene{"Showcase.JSON", "scenes/showcase.json", AssetKind::File};
        EXPECT_TRUE(Editor::matchesAssetFilter(folder, Hdri, "mod"));
        EXPECT_TRUE(Editor::matchesAssetFilter(model, Model, "HELM"));
        EXPECT_FALSE(Editor::matchesAssetFilter(model, Model, "textures"));
        EXPECT_TRUE(Editor::matchesAssetFilter(texture, Texture, "ALBEDO"));
        EXPECT_FALSE(Editor::matchesAssetFilter(environment, Texture, ""));
        EXPECT_TRUE(Editor::matchesAssetFilter(environment, Hdri, "Stu"));
        EXPECT_TRUE(Editor::matchesAssetFilter(scene, Scene, "case"));
        EXPECT_TRUE(Editor::matchesAssetFilter(scene, All, ""));
    }

    TEST(EditorAssetBrowserCpuTest, ModelDropMapsLogicalViewportToGroundAndUsesCameraFallback)
    {
        const App::ViewportRegion region{{100.0, 75.0}, {400.0, 300.0}};
        const Render::FrameExtent extent{800, 600};
        const Input::PointerValue center{300.0, 225.0};
        const auto rotation = glm::quatLookAtRH(glm::normalize(glm::vec3(0, -3, -5)), {0, 1, 0});
        const Scene::Camera lookingDown({0, 3, 5}, rotation);
        auto drop = Editor::modelDropPosition(lookingDown, extent, region, center);
        ASSERT_TRUE(drop);
        EXPECT_NEAR(glm::length(*drop), 0.0f, 1e-4f);
        drop = Editor::modelDropPosition(lookingDown, extent, region, {410.0, 225.0});
        ASSERT_TRUE(drop);
        EXPECT_GT(drop->x, 0.5f);
        EXPECT_FLOAT_EQ(drop->y, 0.0f);

        const Scene::Camera parallel({0, 3, 10});
        EXPECT_EQ(Editor::modelDropPosition(parallel, extent, region, center), glm::vec3(0, 3, 5));
        const Scene::Camera tooFar({0, 90, 5}, rotation, {glm::radians(45.0f), 0.1f, 1000.0f});
        EXPECT_EQ(Editor::modelDropPosition(tooFar, extent, region, center),
                  tooFar.position() + rotation * glm::vec3(0, 0, -5));
        EXPECT_FALSE(Editor::modelDropPosition(parallel, extent, region, {99.0, 225.0}));
        EXPECT_FALSE(Editor::modelDropPosition(parallel, {}, region, center));
    }

    TEST(EditorAssetBrowserCpuTest, ConsoleFiltersGroupsAndSearchesModuleOrMessage)
    {
        using enum Log::Level;
        Editor::ConsoleFilter filter;
        const Editor::LogEntry info{1, INFO, "Asset.Import", "Loaded mesh"};
        const Editor::LogEntry warn{2, WARN, "Render.Vulkan", "Device budget"};
        const Editor::LogEntry critical{3, CRITICAL, "Editor", "Cannot replace file"};
        const Editor::LogEntry verbose{4, TRACE, "Editor", "Frame trace"};
        EXPECT_TRUE(filter.matches(info, "IMPORT"));
        EXPECT_TRUE(filter.matches(warn, "budget"));
        EXPECT_TRUE(filter.matches(critical, "FILE"));
        EXPECT_FALSE(filter.matches(info, "missing"));
        EXPECT_FALSE(filter.matches(verbose, ""));
        filter.enabled[static_cast<size_t>(Editor::ConsoleLevel::Error)] = false;
        filter.enabled[static_cast<size_t>(Editor::ConsoleLevel::Verbose)] = true;
        EXPECT_FALSE(filter.matches(critical, ""));
        EXPECT_TRUE(filter.matches(verbose, "TRACE"));

        // Script 开关默认关闭，开启后仅匹配 logger 名为 "Script" 且与级别、关键词取交集。
        Editor::ConsoleFilter scriptFilter;
        EXPECT_FALSE(scriptFilter.scriptOnly);
        const Editor::LogEntry scriptPrint{5, INFO, "Script", "[scripts/player.lua | Player#1] hello world"};
        const Editor::LogEntry scriptErr{6, ERROR, "Script", "Syntax check failed: scripts/bad.lua"};
        const Editor::LogEntry otherLog{7, ERROR, "Editor", "Script mention in editor logger"};
        EXPECT_TRUE(scriptFilter.matches(otherLog, ""));

        scriptFilter.scriptOnly = true;
        EXPECT_TRUE(scriptFilter.matches(scriptPrint, "hello"));
        EXPECT_FALSE(scriptFilter.matches(scriptPrint, "missing"));
        EXPECT_TRUE(scriptFilter.matches(scriptErr, "syntax"));
        EXPECT_FALSE(scriptFilter.matches(otherLog, "Script"));

        scriptFilter.enabled[static_cast<size_t>(Editor::ConsoleLevel::Info)] = false;
        EXPECT_FALSE(scriptFilter.matches(scriptPrint, ""));
        EXPECT_TRUE(scriptFilter.matches(scriptErr, ""));

        scriptFilter.scriptOnly = false;
        EXPECT_TRUE(scriptFilter.matches(otherLog, ""));
    }
}  // namespace Incubator::Test
