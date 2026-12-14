#include <gtest/gtest.h>

#include "app/editor/ui/editor_command_palette.h"
#include "app/editor/ui/editor_toasts.h"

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
}  // namespace Incubator::Test
