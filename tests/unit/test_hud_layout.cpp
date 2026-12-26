#include <cmath>
#include <gtest/gtest.h>
#include <limits>

#include "ui/layout/card_catalog.hpp"
#include "ui/layout/hud_layout_engine.hpp"

namespace {

using namespace terminal::ui::layout;

TEST(HudLayoutEngine, DefaultPresetIsBoundedAndValid) {
    CardCatalog catalog;
    const auto preset = catalog.default_hud_layout();
    ASSERT_EQ(preset.size(), 3U);
    for (const auto& item : preset) {
        const auto* spec = catalog.find(item.id);
        ASSERT_NE(spec, nullptr);
        EXPECT_TRUE(spec->supports(CanvasMode::Hud));
        EXPECT_GE(item.x, 0.0);
        EXPECT_GE(item.y, 0.0);
        EXPECT_LE(item.x + item.w, 1.0 + 1e-9);
        EXPECT_LE(item.y + item.h, 1.0 + 1e-9);
        EXPECT_GE(item.opacity, kHudMinOpacity);
        EXPECT_LE(item.opacity, kHudMaxOpacity);
    }
}

TEST(HudLayoutEngine, Viewport16x9MathForAllAspectRatios) {
    // 16:9 exact fit
    const auto vp169 = compute_viewport_16x9(1920.0, 1080.0);
    EXPECT_NEAR(vp169.x_px, 0.0, 1e-6);
    EXPECT_NEAR(vp169.y_px, 0.0, 1e-6);
    EXPECT_NEAR(vp169.w_px, 1920.0, 1e-6);
    EXPECT_NEAR(vp169.h_px, 1080.0, 1e-6);

    // 21:9 ultrawide -> horizontal pillarbox
    const auto vp_wide = compute_viewport_16x9(2560.0, 1080.0);
    EXPECT_NEAR(vp_wide.w_px, 1920.0, 1e-6);
    EXPECT_NEAR(vp_wide.h_px, 1080.0, 1e-6);
    EXPECT_NEAR(vp_wide.x_px, 320.0, 1e-6);
    EXPECT_NEAR(vp_wide.y_px, 0.0, 1e-6);

    // 4:3 -> vertical letterbox
    const auto vp_tall = compute_viewport_16x9(1600.0, 1200.0);
    EXPECT_NEAR(vp_tall.w_px, 1600.0, 1e-6);
    EXPECT_NEAR(vp_tall.h_px, 900.0, 1e-6);
    EXPECT_NEAR(vp_tall.x_px, 0.0, 1e-6);
    EXPECT_NEAR(vp_tall.y_px, 150.0, 1e-6);

    // Degenerate zero size
    const auto vp_zero = compute_viewport_16x9(0.0, 500.0);
    EXPECT_DOUBLE_EQ(vp_zero.w_px, 0.0);
    EXPECT_DOUBLE_EQ(vp_zero.h_px, 0.0);
}

TEST(HudLayoutEngine, MoveSnapsToCenterMarginAndSiblingEdges) {
    std::vector<HudItem> layout{
        HudItem{"match-top", 0.26, 0.02, 0.48, 0.10, 0.85},
        HudItem{"ally-robots", 0.015, 0.24, 0.15, 0.46, 0.85},
    };

    // 接近水平中线（x + w/2 ≈ 0.504）与上外边距（y ≈ 0.018）时触发磁吸。
    const auto snap_center =
        solve_hud_move(layout, "match-top", 0.264, 0.018, 0.48, 0.10, 0.85, 0.24, 0.08, true);
    EXPECT_NEAR(snap_center.item.x + snap_center.item.w * 0.5, 0.5, 1e-6);
    EXPECT_NEAR(snap_center.item.y, kHudMarginNorm, 1e-6);
    EXPECT_EQ(snap_center.guides.size(), 2U);

    // 接近邻卡左边界（x ≈ 0.020 -> 磁吸至 0.015）和底边界（y ≈ 0.695 -> 磁吸至 0.70）。
    const auto snap_sibling =
        solve_hud_move(layout, "health-summary", 0.020, 0.695, 0.20, 0.12, 0.85, 0.16, 0.10, true);
    EXPECT_NEAR(snap_sibling.item.x, 0.015, 1e-6);
    EXPECT_NEAR(snap_sibling.item.y, 0.70, 1e-6);
}

TEST(HudLayoutEngine, ResizeSnapsAndClampsOpacity) {
    std::vector<HudItem> layout{
        HudItem{"ally-robots", 0.015, 0.24, 0.15, 0.46, 0.85},
        HudItem{"tactical-ops", 0.30, 0.80, 0.30, 0.16, 0.85},
    };

    // 拖拽右边缘接近 0.50 中线时磁吸到 0.50。
    const auto resized =
        solve_hud_resize(layout, "tactical-ops", 0.30, 0.80, 0.195, 0.16, 0.85, 0.15, 0.10, true);
    EXPECT_NEAR(resized.item.x + resized.item.w, 0.50, 1e-6);
    EXPECT_GE(resized.guides.size(), 1U);

    EXPECT_DOUBLE_EQ(clamp_hud_opacity(0.05), kHudMinOpacity);
    EXPECT_DOUBLE_EQ(clamp_hud_opacity(1.50), kHudMaxOpacity);
    EXPECT_DOUBLE_EQ(clamp_hud_opacity(std::numeric_limits<double>::quiet_NaN()), 0.85);
}

} // namespace
