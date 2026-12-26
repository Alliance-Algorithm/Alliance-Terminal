#include <algorithm>
#include <gtest/gtest.h>

#include "ui/layout/card_catalog.hpp"
#include "ui/layout/grid_layout_engine.hpp"

namespace {

using namespace terminal::ui::layout;

const GridItem* find_item(const std::vector<GridItem>& items, std::string_view id) {
    for (const auto& item : items) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

TEST(GridLayoutEngine, DefaultPresetIsCleanAndCoversFull24x14) {
    CardCatalog catalog;
    const auto preset = catalog.default_grid_layout();
    ASSERT_EQ(preset.size(), 7U);
    EXPECT_TRUE(grid_layout_is_clean(preset, catalog));

    int covered_cells = 0;
    for (const auto& item : preset) {
        covered_cells += item.rect.col_span * item.rect.row_span;
    }
    EXPECT_EQ(covered_cells, kGridCols * kGridRows);
}

TEST(GridLayoutEngine, BlockModeAllowsFreeSpaceAndRejectsOverlap) {
    CardCatalog catalog;
    std::vector<GridItem> layout{
        GridItem{"video-feed", GridRect{0, 0, 12, 7}},
        GridItem{"tactical-map", GridRect{12, 0, 12, 7}},
    };

    const auto ok_move = solve_grid_collision(
        CollisionMode::Block, layout, "video-feed", GridRect{0, 0, 12, 7}, GridRect{0, 7, 12, 7},
        DragKind::Move, std::nullopt, catalog);
    EXPECT_TRUE(ok_move.ok);
    EXPECT_EQ(find_item(ok_move.layout, "video-feed")->rect, (GridRect{0, 7, 12, 7}));

    const auto bad_move = solve_grid_collision(
        CollisionMode::Block, layout, "video-feed", GridRect{0, 0, 12, 7}, GridRect{6, 0, 12, 7},
        DragKind::Move, std::nullopt, catalog);
    EXPECT_FALSE(bad_move.ok);
    EXPECT_FALSE(bad_move.reason.empty());
}

TEST(GridLayoutEngine, SwapPreservesSizesFirstThenFallsBackToFullSlotSwap) {
    CardCatalog catalog;
    const auto preset = catalog.default_grid_layout();

    // 1. 顶部 18×2 (match-top) 与 6×2 (health-summary) 互换：保各自尺寸换位。
    const auto top_swap = solve_grid_collision(
        CollisionMode::Swap, preset, "match-top", GridRect{0, 0, 18, 2}, GridRect{6, 0, 18, 2},
        DragKind::Move, GridPoint{20, 1}, catalog);
    ASSERT_TRUE(top_swap.ok);
    EXPECT_TRUE(grid_layout_is_clean(top_swap.layout, catalog));
    EXPECT_EQ(find_item(top_swap.layout, "match-top")->rect, (GridRect{6, 0, 18, 2}));
    EXPECT_EQ(find_item(top_swap.layout, "health-summary")->rect, (GridRect{0, 0, 6, 2}));

    // 2. 底部 tactical-ops (12×5, min 6×3) 与 ally-robots (6×5, min
    // 4×3)：保尺寸或全槽位互换皆合法。
    const auto bottom_swap = solve_grid_collision(
        CollisionMode::Swap, preset, "tactical-ops", GridRect{6, 9, 12, 5}, GridRect{0, 9, 12, 5},
        DragKind::Move, GridPoint{2, 11}, catalog);
    ASSERT_TRUE(bottom_swap.ok);
    EXPECT_TRUE(grid_layout_is_clean(bottom_swap.layout, catalog));
    EXPECT_EQ(find_item(bottom_swap.layout, "tactical-ops")->rect, (GridRect{0, 9, 12, 5}));
    EXPECT_EQ(find_item(bottom_swap.layout, "ally-robots")->rect, (GridRect{12, 9, 6, 5}));

    // 3. 指针位置优先于重叠面积：tactical-map (12×7) 覆盖多个卡时按指针命中目标。
    const auto video_map_swap = solve_grid_collision(
        CollisionMode::Swap, preset, "video-feed", GridRect{0, 2, 12, 7}, GridRect{12, 2, 12, 7},
        DragKind::Move, GridPoint{18, 5}, catalog);
    ASSERT_TRUE(video_map_swap.ok);
    EXPECT_EQ(find_item(video_map_swap.layout, "video-feed")->rect, (GridRect{12, 2, 12, 7}));
    EXPECT_EQ(find_item(video_map_swap.layout, "tactical-map")->rect, (GridRect{0, 2, 12, 7}));

    // 4. 小卡片拖到宽卡片中部（health-summary 6×2 拖到 match-top 18×2 中间 col=10）：
    //    swap 模式与满屏 push 模式都应自动贴边完成顺滑互换，而不是大面积标红拒绝。
    const auto small_over_wide_swap = solve_grid_collision(
        CollisionMode::Swap, preset, "health-summary", GridRect{18, 0, 6, 2}, GridRect{10, 0, 6, 2},
        DragKind::Move, GridPoint{12, 1}, catalog);
    ASSERT_TRUE(small_over_wide_swap.ok);
    EXPECT_TRUE(grid_layout_is_clean(small_over_wide_swap.layout, catalog));
    EXPECT_EQ(
        find_item(small_over_wide_swap.layout, "health-summary")->rect, (GridRect{0, 0, 6, 2}));
    EXPECT_EQ(find_item(small_over_wide_swap.layout, "match-top")->rect, (GridRect{6, 0, 18, 2}));

    const auto small_over_wide_push = solve_grid_collision(
        CollisionMode::Push, preset, "health-summary", GridRect{18, 0, 6, 2}, GridRect{10, 0, 6, 2},
        DragKind::Move, GridPoint{12, 1}, catalog);
    ASSERT_TRUE(small_over_wide_push.ok);
    EXPECT_TRUE(grid_layout_is_clean(small_over_wide_push.layout, catalog));
    EXPECT_EQ(
        find_item(small_over_wide_push.layout, "health-summary")->rect, (GridRect{0, 0, 6, 2}));
    EXPECT_EQ(find_item(small_over_wide_push.layout, "match-top")->rect, (GridRect{6, 0, 18, 2}));
}

TEST(GridLayoutEngine, PushDisplacesNeighborsAndSqueezesOnPackedResize) {
    CardCatalog catalog;

    // 1. 留空画板连锁挤开。
    std::vector<GridItem> partial{
        GridItem{"ally-robots", GridRect{0, 0, 6, 4}},
        GridItem{"enemy-robots", GridRect{6, 0, 6, 4}},
    };
    const auto pushed = solve_grid_collision(
        CollisionMode::Push, partial, "ally-robots", GridRect{0, 0, 6, 4}, GridRect{4, 0, 6, 4},
        DragKind::Move, std::nullopt, catalog);
    ASSERT_TRUE(pushed.ok);
    EXPECT_TRUE(grid_layout_is_clean(pushed.layout, catalog));
    EXPECT_EQ(find_item(pushed.layout, "ally-robots")->rect, (GridRect{4, 0, 6, 4}));
    EXPECT_NE(find_item(pushed.layout, "enemy-robots")->rect, (GridRect{6, 0, 6, 4}));
    EXPECT_EQ(pushed.displaced_ids.size(), 1U);

    // 2. 满屏默认布局下放大 video-feed（12×7 -> 15×7）：自动挤压右侧 tactical-map（12×7 -> 9×7）。
    const auto preset = catalog.default_grid_layout();
    const auto squeezed = solve_grid_collision(
        CollisionMode::Push, preset, "video-feed", GridRect{0, 2, 12, 7}, GridRect{0, 2, 15, 7},
        DragKind::Resize, std::nullopt, catalog);
    ASSERT_TRUE(squeezed.ok);
    EXPECT_TRUE(grid_layout_is_clean(squeezed.layout, catalog));
    EXPECT_EQ(find_item(squeezed.layout, "video-feed")->rect, (GridRect{0, 2, 15, 7}));
    EXPECT_EQ(find_item(squeezed.layout, "tactical-map")->rect, (GridRect{15, 2, 9, 7}));

    // 3. 挤压超过 tactical-map 最小宽度（min_cols = 5，要求留 >=5 列，即 video-feed 最大 19
    // 列）：20 列应拒绝。
    const auto over_squeezed = solve_grid_collision(
        CollisionMode::Push, preset, "video-feed", GridRect{0, 2, 12, 7}, GridRect{0, 2, 20, 7},
        DragKind::Resize, std::nullopt, catalog);
    EXPECT_FALSE(over_squeezed.ok);
}

TEST(GridLayoutEngine, FindFreeSpotHandlesPackedAndPartialGrids) {
    CardCatalog catalog;
    const auto full = catalog.default_grid_layout();
    EXPECT_FALSE(find_free_grid_spot(full, 6, 4, 4, 2).has_value());

    // 移除 health-summary（18,0 6×2）后，应能在该区域为 6×2 或降级至 min 4×2 找到空槽。
    std::vector<GridItem> without_health;
    for (const auto& item : full) {
        if (item.id != "health-summary") {
            without_health.push_back(item);
        }
    }
    const auto spot = find_free_grid_spot(without_health, 12, 5, 4, 2);
    ASSERT_TRUE(spot.has_value());
    EXPECT_EQ(spot->col, 18);
    EXPECT_EQ(spot->row, 0);
    EXPECT_EQ(spot->col_span, 4);
    EXPECT_EQ(spot->row_span, 2);
}

} // namespace
