#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "app/editor/editing/editor_controller.h"
#include "app/editor/ui/editor_command_palette.h"
#include "app/editor/ui/editor_toasts.h"
#include "runtime/platform/fileio/fileio.h"

namespace Incubator::Test
{
    TEST(EditorCommandFeedbackCpuTest, MatchesTitlesAndCategoriesAndRechecksAvailability)
    {
        Editor::EditorCommandPalette palette;
        bool canRedo = false;
        int invocations = 0;
        const auto run = [&] { ++invocations; };
        palette.add({"File", "Save Scene As", "", 0, run, {}});
        palette.add({"File", "Save Scene", "Ctrl+S", 0, run, {}});
        palette.add({"Edit", "Redo", "Ctrl+Y", 0, run, [&] { return canRedo; }});
        palette.add({"Workspace", "Show Console", "", 0, run, {}});

        EXPECT_EQ(palette.search("SaVe ScEnE"), (std::vector<size_t>{1, 0}));
        EXPECT_EQ(palette.search("shcn"), (std::vector<size_t>{3}));
        EXPECT_EQ(palette.search("workspace console"), (std::vector<size_t>{3}));
        EXPECT_TRUE(palette.search("redo").empty());
        EXPECT_FALSE(palette.execute(2));
        canRedo = true;
        EXPECT_EQ(palette.search("REDO"), (std::vector<size_t>{2}));
        EXPECT_TRUE(palette.execute(2));
        EXPECT_FALSE(palette.execute(99));
        EXPECT_EQ(invocations, 1);
    }

    TEST(EditorCommandFeedbackCpuTest, ToastsEvictOldestFadeExpireAndAllowDismissal)
    {
        Editor::EditorToastQueue queue;
        for (int i = 0; i < 4; ++i)
            queue.push(Editor::NoticeLevel::Success, "Saved");
        const auto error = queue.push(Editor::NoticeLevel::Error, "Failed");
        ASSERT_EQ(queue.entries().size(), 4u);
        EXPECT_EQ(queue.entries().front().id, 2u);
        queue.dismiss(3);
        ASSERT_EQ(queue.entries().size(), 3u);
        queue.advance(3.25);
        EXPECT_FLOAT_EQ(queue.entries().front().opacity(), 0.5f);
        EXPECT_FLOAT_EQ(queue.entries().back().opacity(), 1.0f);
        queue.advance(0.25);
        ASSERT_EQ(queue.entries().size(), 1u);
        EXPECT_EQ(queue.entries().front().id, error);
        queue.advance(2.5);
        EXPECT_TRUE(queue.entries().empty());
    }

    TEST(EditorCommandFeedbackCpuTest, FocusViewportStateSavesRestoresAndExitsOnManualPanel)
    {
        bool objects = true;
        bool properties = false;
        bool assets = true;
        bool console = false;
        Editor::FocusViewportState state;

        state.toggle(objects, properties, assets, console);
        EXPECT_TRUE(state.active);
        EXPECT_FALSE(objects || properties || assets || console);

        state.toggle(objects, properties, assets, console);
        EXPECT_FALSE(state.active);
        EXPECT_TRUE(objects && !properties && assets && !console);

        state.enter(objects, properties, assets, console);
        EXPECT_TRUE(state.active);
        assets = true;
        state.clearOnManualPanelChange();
        EXPECT_FALSE(state.active);
        EXPECT_TRUE(assets);
    }

    TEST(EditorCommandFeedbackCpuTest, RecentProjectEntriesParseMissingAndRemove)
    {
        namespace fs = std::filesystem;
        const fs::path sandbox = fs::temp_directory_path() / "incubator_recent_cards_cpu_test";
        fs::remove_all(sandbox);
        const fs::path validScene = sandbox / "AlphaProj" / "scenes" / "main.json";
        const fs::path missingScene = sandbox / "GhostProj" / "scenes" / "gone.json";
        fs::create_directories(validScene.parent_path());
        {
            std::ofstream out(validScene);
            out << "{}";
        }

        auto io = FileIO::createPlatformFileIO();
        Editor::EditorController controller;
        controller.setRecentStoragePath((sandbox / "recent.txt").string(), true);
        controller.recordRecentScene(missingScene.generic_string());
        controller.recordRecentScene(validScene.generic_string());

        const auto entries = controller.recentProjectEntries();
        ASSERT_EQ(entries.size(), 2u);
        EXPECT_EQ(entries[0].projectName, "AlphaProj");
        EXPECT_EQ(entries[0].sceneName, "main.json");
        EXPECT_TRUE(entries[0].exists);
        EXPECT_EQ(entries[1].projectName, "GhostProj");
        EXPECT_EQ(entries[1].sceneName, "gone.json");
        EXPECT_FALSE(entries[1].exists);

        ASSERT_TRUE(controller.removeRecentScene(io.get(), missingScene.generic_string()));
        ASSERT_EQ(controller.recentProjectEntries().size(), 1u);
        EXPECT_EQ(controller.recentProjectEntries()[0].projectName, "AlphaProj");

        ASSERT_TRUE(controller.removeRecentScene(io.get(), validScene.generic_string()));
        EXPECT_TRUE(controller.recentProjectEntries().empty());

        Editor::EditorController reloaded;
        reloaded.setRecentStoragePath((sandbox / "recent.txt").string(), true);
        reloaded.loadRecentScenes(io.get());
        EXPECT_TRUE(reloaded.recentScenes().empty());
        fs::remove_all(sandbox);
    }
}  // namespace Incubator::Test
