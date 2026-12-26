#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

#include "ui/layout/card_catalog.hpp"

namespace terminal::ui::layout {

inline constexpr double kHudMarginNorm = 0.015;
inline constexpr double kHudSnapThresholdNorm = 0.012;

struct ViewportRect {
    double x_px{0.0};
    double y_px{0.0};
    double w_px{0.0};
    double h_px{0.0};
};

// 在任意窗口区域内计算严格 16:9 居中视口（非 16:9 自动四周留黑边）。
inline ViewportRect compute_viewport_16x9(double stage_w_px, double stage_h_px) noexcept {
    const double safe_w = std::max(0.0, stage_w_px);
    const double safe_h = std::max(0.0, stage_h_px);
    if (safe_w <= 0.0 || safe_h <= 0.0) {
        return ViewportRect{};
    }
    const double fit_w = std::min(safe_w, safe_h * (16.0 / 9.0));
    const double fit_h = fit_w * (9.0 / 16.0);
    return ViewportRect{
        .x_px = (safe_w - fit_w) * 0.5,
        .y_px = (safe_h - fit_h) * 0.5,
        .w_px = fit_w,
        .h_px = fit_h,
    };
}

enum class SnapOrientation : std::uint8_t {
    Vertical,
    Horizontal,
};

enum class SnapKind : std::uint8_t {
    Margin,
    Center,
    Sibling,
};

struct SnapGuide {
    SnapOrientation orientation{SnapOrientation::Vertical};
    double pos_norm{0.0};
    SnapKind kind{SnapKind::Margin};
};

struct HudSolveResult {
    HudItem item;
    std::vector<SnapGuide> guides;
};

inline double clamp_hud_opacity(double opacity) noexcept {
    if (!std::isfinite(opacity)) {
        return 0.85;
    }
    return std::clamp(opacity, kHudMinOpacity, kHudMaxOpacity);
}

inline HudItem clamp_hud_item(HudItem item, double min_w, double min_h) noexcept {
    const double eff_min_w = std::clamp(min_w, 0.04, 1.0);
    const double eff_min_h = std::clamp(min_h, 0.04, 1.0);
    if (!std::isfinite(item.w)) {
        item.w = eff_min_w;
    }
    if (!std::isfinite(item.h)) {
        item.h = eff_min_h;
    }
    item.w = std::clamp(item.w, eff_min_w, 1.0);
    item.h = std::clamp(item.h, eff_min_h, 1.0);
    if (!std::isfinite(item.x)) {
        item.x = kHudMarginNorm;
    }
    if (!std::isfinite(item.y)) {
        item.y = kHudMarginNorm;
    }
    item.x = std::clamp(item.x, 0.0, 1.0 - item.w);
    item.y = std::clamp(item.y, 0.0, 1.0 - item.h);
    item.opacity = clamp_hud_opacity(item.opacity);
    return item;
}

namespace detail {

struct AxisTarget {
    double pos_norm{0.0};
    SnapKind kind{SnapKind::Margin};
};

inline std::vector<AxisTarget> collect_hud_axis_targets(
    const std::vector<HudItem>& layout, std::string_view active_id, bool horizontal_axis) {
    std::vector<AxisTarget> targets{
        AxisTarget{kHudMarginNorm, SnapKind::Margin},
        AxisTarget{1.0 - kHudMarginNorm, SnapKind::Margin},
        AxisTarget{0.5, SnapKind::Center},
    };
    for (const auto& other : layout) {
        if (other.id == active_id) {
            continue;
        }
        const double start = horizontal_axis ? other.x : other.y;
        const double span = horizontal_axis ? other.w : other.h;
        targets.push_back(AxisTarget{start, SnapKind::Sibling});
        targets.push_back(AxisTarget{start + span * 0.5, SnapKind::Sibling});
        targets.push_back(AxisTarget{start + span, SnapKind::Sibling});
    }
    return targets;
}

inline void snap_axis_move(
    double& coord, double span, const std::vector<AxisTarget>& targets, double threshold,
    SnapOrientation orientation, std::vector<SnapGuide>& guides) {
    double best_delta = threshold + 1.0;
    double snapped_coord = coord;
    AxisTarget best_target{};
    bool matched = false;

    const std::array<double, 3> anchors{0.0, span * 0.5, span};
    for (const auto& target : targets) {
        for (const double offset : anchors) {
            const double delta = std::abs((coord + offset) - target.pos_norm);
            if (delta <= threshold && delta < best_delta) {
                const double candidate = target.pos_norm - offset;
                if (candidate >= -1e-6 && candidate + span <= 1.0 + 1e-6) {
                    best_delta = delta;
                    snapped_coord = std::clamp(candidate, 0.0, 1.0 - span);
                    best_target = target;
                    matched = true;
                }
            }
        }
    }

    if (matched) {
        coord = snapped_coord;
        guides.push_back(SnapGuide{orientation, best_target.pos_norm, best_target.kind});
    }
}

inline void snap_axis_resize_end(
    double start, double& span, double min_span, const std::vector<AxisTarget>& targets,
    double threshold, SnapOrientation orientation, std::vector<SnapGuide>& guides) {
    double best_delta = threshold + 1.0;
    double snapped_span = span;
    AxisTarget best_target{};
    bool matched = false;

    for (const auto& target : targets) {
        const double end_edge = start + span;
        const double delta = std::abs(end_edge - target.pos_norm);
        if (delta <= threshold && delta < best_delta) {
            const double candidate_span = target.pos_norm - start;
            if (candidate_span >= min_span && start + candidate_span <= 1.0 + 1e-6) {
                best_delta = delta;
                snapped_span = std::clamp(candidate_span, min_span, 1.0 - start);
                best_target = target;
                matched = true;
            }
        }
    }

    if (matched) {
        span = snapped_span;
        guides.push_back(SnapGuide{orientation, best_target.pos_norm, best_target.kind});
    }
}

} // namespace detail

inline HudSolveResult solve_hud_move(
    const std::vector<HudItem>& layout, std::string_view active_id, double raw_x, double raw_y,
    double w, double h, double opacity, double min_w, double min_h, bool snap_enabled = true,
    double snap_threshold = kHudSnapThresholdNorm) {
    HudItem item =
        clamp_hud_item(HudItem{std::string{active_id}, raw_x, raw_y, w, h, opacity}, min_w, min_h);
    std::vector<SnapGuide> guides;
    if (snap_enabled) {
        const auto x_targets = detail::collect_hud_axis_targets(layout, active_id, true);
        const auto y_targets = detail::collect_hud_axis_targets(layout, active_id, false);
        detail::snap_axis_move(
            item.x, item.w, x_targets, snap_threshold, SnapOrientation::Vertical, guides);
        detail::snap_axis_move(
            item.y, item.h, y_targets, snap_threshold, SnapOrientation::Horizontal, guides);
    }
    item = clamp_hud_item(std::move(item), min_w, min_h);
    return HudSolveResult{std::move(item), std::move(guides)};
}

inline HudSolveResult solve_hud_resize(
    const std::vector<HudItem>& layout, std::string_view active_id, double x, double y,
    double raw_w, double raw_h, double opacity, double min_w, double min_h,
    bool snap_enabled = true, double snap_threshold = kHudSnapThresholdNorm) {
    const double eff_min_w = std::clamp(min_w, 0.04, 1.0);
    const double eff_min_h = std::clamp(min_h, 0.04, 1.0);
    const double clamped_x =
        std::clamp(std::isfinite(x) ? x : kHudMarginNorm, 0.0, 1.0 - eff_min_w);
    const double clamped_y =
        std::clamp(std::isfinite(y) ? y : kHudMarginNorm, 0.0, 1.0 - eff_min_h);
    double w = std::clamp(std::isfinite(raw_w) ? raw_w : eff_min_w, eff_min_w, 1.0 - clamped_x);
    double h = std::clamp(std::isfinite(raw_h) ? raw_h : eff_min_h, eff_min_h, 1.0 - clamped_y);

    std::vector<SnapGuide> guides;
    if (snap_enabled) {
        const auto x_targets = detail::collect_hud_axis_targets(layout, active_id, true);
        const auto y_targets = detail::collect_hud_axis_targets(layout, active_id, false);
        detail::snap_axis_resize_end(
            clamped_x, w, eff_min_w, x_targets, snap_threshold, SnapOrientation::Vertical, guides);
        detail::snap_axis_resize_end(
            clamped_y, h, eff_min_h, y_targets, snap_threshold, SnapOrientation::Horizontal,
            guides);
    }

    HudItem item = clamp_hud_item(
        HudItem{std::string{active_id}, clamped_x, clamped_y, w, h, opacity}, eff_min_w, eff_min_h);
    return HudSolveResult{std::move(item), std::move(guides)};
}

} // namespace terminal::ui::layout
