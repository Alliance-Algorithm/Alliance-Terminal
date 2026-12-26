#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ui/layout/card_catalog.hpp"

namespace terminal::ui::layout {

inline constexpr double kGridGapPx = 8.0;
inline constexpr double kGridPadPx = 8.0;

enum class CollisionMode : std::uint8_t {
    Push,
    Swap,
    Block,
};

inline constexpr std::string_view collision_mode_name(CollisionMode mode) noexcept {
    switch (mode) {
    case CollisionMode::Push: return "push";
    case CollisionMode::Swap: return "swap";
    case CollisionMode::Block: return "block";
    }
    return "push";
}

inline std::optional<CollisionMode> parse_collision_mode(std::string_view text) noexcept {
    if (text == "push") {
        return CollisionMode::Push;
    }
    if (text == "swap") {
        return CollisionMode::Swap;
    }
    if (text == "block") {
        return CollisionMode::Block;
    }
    return std::nullopt;
}

enum class DragKind : std::uint8_t {
    Move,
    Resize,
};

struct GridSize {
    int cols{2};
    int rows{2};
};

struct GridPoint {
    int col{0};
    int row{0};
};

struct PixelRect {
    double x_px{0.0};
    double y_px{0.0};
    double w_px{0.0};
    double h_px{0.0};
};

struct GridMetrics {
    double cell_w_px{0.0};
    double cell_h_px{0.0};
    double step_x_px{0.0};
    double step_y_px{0.0};
};

struct GridSolveResult {
    bool ok{false};
    std::vector<GridItem> layout;
    GridRect active_rect{};
    std::vector<std::string> displaced_ids;
    std::string summary;
    std::string reason;

    static GridSolveResult fail(std::string msg = {}, GridRect rect = {}) {
        GridSolveResult r{};
        r.ok = false;
        r.active_rect = rect;
        r.reason = std::move(msg);
        return r;
    }

    static GridSolveResult success(
        std::vector<GridItem> next_layout, GridRect rect, std::vector<std::string> displaced = {},
        std::string msg = {}) {
        GridSolveResult r{};
        r.ok = true;
        r.layout = std::move(next_layout);
        r.active_rect = rect;
        r.displaced_ids = std::move(displaced);
        r.summary = std::move(msg);
        return r;
    }
};

inline GridMetrics compute_grid_metrics(
    double stage_w_px, double stage_h_px, int cols = kGridCols, int rows = kGridRows,
    double pad_px = kGridPadPx, double gap_px = kGridGapPx) noexcept {
    const double inner_w = std::max(120.0, stage_w_px - pad_px * 2.0);
    const double inner_h = std::max(120.0, stage_h_px - pad_px * 2.0);
    const double cell_w =
        (inner_w - gap_px * static_cast<double>(cols - 1)) / static_cast<double>(cols);
    const double cell_h =
        (inner_h - gap_px * static_cast<double>(rows - 1)) / static_cast<double>(rows);
    return GridMetrics{cell_w, cell_h, cell_w + gap_px, cell_h + gap_px};
}

inline PixelRect grid_rect_to_pixels(
    const GridRect& rect, const GridMetrics& metrics, double pad_px = kGridPadPx,
    double gap_px = kGridGapPx) noexcept {
    return PixelRect{
        .x_px = pad_px + static_cast<double>(rect.col) * metrics.step_x_px,
        .y_px = pad_px + static_cast<double>(rect.row) * metrics.step_y_px,
        .w_px = static_cast<double>(rect.col_span) * metrics.cell_w_px
              + static_cast<double>(rect.col_span - 1) * gap_px,
        .h_px = static_cast<double>(rect.row_span) * metrics.cell_h_px
              + static_cast<double>(rect.row_span - 1) * gap_px,
    };
}

inline bool grid_overlaps(const GridRect& a, const GridRect& b) noexcept {
    return !(
        a.col + a.col_span <= b.col || b.col + b.col_span <= a.col || a.row + a.row_span <= b.row
        || b.row + b.row_span <= a.row);
}

inline int grid_overlap_area(const GridRect& a, const GridRect& b) noexcept {
    const int x1 = std::max(a.col, b.col);
    const int y1 = std::max(a.row, b.row);
    const int x2 = std::min(a.col + a.col_span, b.col + b.col_span);
    const int y2 = std::min(a.row + a.row_span, b.row + b.row_span);
    return (x2 > x1 && y2 > y1) ? (x2 - x1) * (y2 - y1) : 0;
}

inline bool
    grid_in_bounds(const GridRect& rect, int cols = kGridCols, int rows = kGridRows) noexcept {
    return rect.col >= 0 && rect.row >= 0 && rect.col_span >= 1 && rect.row_span >= 1
        && rect.col + rect.col_span <= cols && rect.row + rect.row_span <= rows;
}

inline GridRect clamp_grid_rect(
    int col, int row, int col_span, int row_span, int cols = kGridCols,
    int rows = kGridRows) noexcept {
    const int w = std::clamp(col_span, 1, cols);
    const int h = std::clamp(row_span, 1, rows);
    const int c = std::clamp(col, 0, cols - w);
    const int r = std::clamp(row, 0, rows - h);
    return GridRect{c, r, w, h};
}

inline GridSize card_min_grid_size(const CardCatalog& catalog, std::string_view card_id) noexcept {
    const auto* spec = catalog.find(card_id);
    if (spec == nullptr) {
        return GridSize{2, 2};
    }
    return GridSize{spec->min_cols, spec->min_rows};
}

inline bool grid_layout_is_clean(
    const std::vector<GridItem>& layout, const CardCatalog& catalog, int cols = kGridCols,
    int rows = kGridRows) noexcept {
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const auto& a = layout[i];
        const auto min_a = card_min_grid_size(catalog, a.id);
        if (!grid_in_bounds(a.rect, cols, rows) || a.rect.col_span < min_a.cols
            || a.rect.row_span < min_a.rows) {
            return false;
        }
        for (std::size_t j = i + 1; j < layout.size(); ++j) {
            if (grid_overlaps(a.rect, layout[j].rect)) {
                return false;
            }
        }
    }
    return true;
}

inline std::optional<GridRect> find_free_grid_spot(
    const std::vector<GridItem>& layout, int default_cols, int default_rows, int min_cols,
    int min_rows, int cols = kGridCols, int rows = kGridRows) noexcept {
    auto fits = [&](int w, int h) -> std::optional<GridRect> {
        if (w <= 0 || h <= 0 || w > cols || h > rows) {
            return std::nullopt;
        }
        for (int r = 0; r <= rows - h; ++r) {
            for (int c = 0; c <= cols - w; ++c) {
                const GridRect cand{c, r, w, h};
                bool hit = false;
                for (const auto& item : layout) {
                    if (grid_overlaps(cand, item.rect)) {
                        hit = true;
                        break;
                    }
                }
                if (!hit) {
                    return cand;
                }
            }
        }
        return std::nullopt;
    };

    if (auto spot = fits(default_cols, default_rows); spot.has_value()) {
        return spot;
    }
    return fits(std::min(default_cols, min_cols), std::min(default_rows, min_rows));
}

namespace detail {

inline GridItem* find_grid_item(std::vector<GridItem>& layout, std::string_view id) noexcept {
    for (auto& item : layout) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

inline const GridItem*
    find_grid_item(const std::vector<GridItem>& layout, std::string_view id) noexcept {
    for (const auto& item : layout) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

inline std::vector<std::string> collect_displaced_ids(
    const std::vector<GridItem>& orig_layout, const std::vector<GridItem>& next_layout,
    std::string_view active_id) {
    std::vector<std::string> moved;
    for (const auto& next_item : next_layout) {
        if (next_item.id == active_id) {
            continue;
        }
        const auto* orig_item = find_grid_item(orig_layout, next_item.id);
        if (orig_item != nullptr && orig_item->rect != next_item.rect) {
            moved.push_back(next_item.id);
        }
    }
    return moved;
}

} // namespace detail

inline GridSolveResult solve_grid_block(
    const std::vector<GridItem>& orig_layout, std::string_view active_id, const GridRect& cand_rect,
    const CardCatalog& catalog, int cols = kGridCols, int rows = kGridRows) {
    auto working = orig_layout;
    auto* active = detail::find_grid_item(working, active_id);
    if (active == nullptr) {
        return GridSolveResult::fail("未找到目标卡片", cand_rect);
    }
    active->rect = cand_rect;
    if (grid_layout_is_clean(working, catalog, cols, rows)) {
        return GridSolveResult::success(std::move(working), cand_rect);
    }
    return GridSolveResult::fail("目标区域与其他卡片重叠，已回到原位", cand_rect);
}

inline GridSolveResult solve_grid_swap(
    const std::vector<GridItem>& orig_layout, std::string_view active_id, const GridRect& orig_rect,
    const GridRect& cand_rect, DragKind kind, std::optional<GridPoint> pointer_grid,
    const CardCatalog& catalog, int cols = kGridCols, int rows = kGridRows) {
    if (kind != DragKind::Move) {
        return solve_grid_block(orig_layout, active_id, cand_rect, catalog, cols, rows);
    }

    auto direct = solve_grid_block(orig_layout, active_id, cand_rect, catalog, cols, rows);
    if (direct.ok) {
        return direct;
    }

    std::vector<const GridItem*> colliding;
    for (const auto& item : orig_layout) {
        if (item.id != active_id && grid_overlaps(cand_rect, item.rect)) {
            colliding.push_back(&item);
        }
    }
    if (colliding.empty()) {
        return direct;
    }

    // 优先选指针所在卡片，其次选重叠面积最大者。
    const GridItem* target = nullptr;
    if (pointer_grid.has_value()) {
        for (const auto* item : colliding) {
            if (pointer_grid->col >= item->rect.col
                && pointer_grid->col < item->rect.col + item->rect.col_span
                && pointer_grid->row >= item->rect.row
                && pointer_grid->row < item->rect.row + item->rect.row_span) {
                target = item;
                break;
            }
        }
    }
    if (target == nullptr) {
        target = *std::max_element(
            colliding.begin(), colliding.end(), [&](const GridItem* a, const GridItem* b) {
                return grid_overlap_area(cand_rect, a->rect)
                     < grid_overlap_area(cand_rect, b->rect);
            });
    }

    const auto* target_spec = catalog.find(target->id);
    const std::string target_title = target_spec != nullptr ? target_spec->title : target->id;

    // 方案 1：仅碰撞单张卡时，优先保留两张卡各自原尺寸互换位置。
    // 不仅尝试将活动卡放在 cand_rect，还尝试贴合 target 四角（支持小卡拖到宽卡中部也能顺滑互换）。
    if (colliding.size() == 1) {
        const std::array<GridPoint, 5> a_spots{{
            {cand_rect.col, cand_rect.row},
            {target->rect.col, target->rect.row},
            {target->rect.col + target->rect.col_span - orig_rect.col_span, target->rect.row},
            {target->rect.col, target->rect.row + target->rect.row_span - orig_rect.row_span},
            {target->rect.col + target->rect.col_span - orig_rect.col_span,
             target->rect.row + target->rect.row_span - orig_rect.row_span},
        }};
        const std::array<GridPoint, 6> b_spots{{
            {orig_rect.col, orig_rect.row},
            {orig_rect.col + orig_rect.col_span - target->rect.col_span, orig_rect.row},
            {orig_rect.col, orig_rect.row + orig_rect.row_span - target->rect.row_span},
            {orig_rect.col + orig_rect.col_span - target->rect.col_span,
             orig_rect.row + orig_rect.row_span - target->rect.row_span},
            {target->rect.col + orig_rect.col_span, target->rect.row},
            {target->rect.col, target->rect.row + orig_rect.row_span},
        }};
        for (const auto& a_pos : a_spots) {
            const GridRect a_rect{a_pos.col, a_pos.row, orig_rect.col_span, orig_rect.row_span};
            if (!grid_in_bounds(a_rect, cols, rows)) {
                continue;
            }
            for (const auto& b_pos : b_spots) {
                auto working = orig_layout;
                auto* a = detail::find_grid_item(working, active_id);
                auto* b = detail::find_grid_item(working, target->id);
                a->rect = a_rect;
                b->rect.col = b_pos.col;
                b->rect.row = b_pos.row;
                if (grid_layout_is_clean(working, catalog, cols, rows)) {
                    auto displaced = detail::collect_displaced_ids(orig_layout, working, active_id);
                    return GridSolveResult::success(
                        std::move(working), a_rect, std::move(displaced),
                        "已与「" + target_title + "」互换位置");
                }
            }
        }
    }

    // 方案 2：完整槽位互换（需双向满足最小尺寸约束）。
    const auto min_a = card_min_grid_size(catalog, active_id);
    const auto min_b = card_min_grid_size(catalog, target->id);
    if (target->rect.col_span >= min_a.cols && target->rect.row_span >= min_a.rows
        && orig_rect.col_span >= min_b.cols && orig_rect.row_span >= min_b.rows) {
        auto working = orig_layout;
        auto* a = detail::find_grid_item(working, active_id);
        auto* b = detail::find_grid_item(working, target->id);
        a->rect = target->rect;
        b->rect = orig_rect;
        if (grid_layout_is_clean(working, catalog, cols, rows)) {
            const GridRect new_active = a->rect;
            auto displaced = detail::collect_displaced_ids(orig_layout, working, active_id);
            return GridSolveResult::success(
                std::move(working), new_active, std::move(displaced),
                "已与「" + target_title + "」互换槽位");
        }
    }

    return GridSolveResult::fail("「" + target_title + "」尺寸不兼容最小要求，无法互换", cand_rect);
}

inline GridSolveResult solve_grid_push_pure(
    const std::vector<GridItem>& orig_layout, std::string_view active_id, const GridRect& orig_rect,
    const GridRect& cand_rect, DragKind kind, const CardCatalog& catalog, int cols = kGridCols,
    int rows = kGridRows) {
    auto working = orig_layout;
    auto* active = detail::find_grid_item(working, active_id);
    if (active == nullptr) {
        return GridSolveResult::fail();
    }
    active->rect = cand_rect;
    if (grid_layout_is_clean(working, catalog, cols, rows)) {
        return GridSolveResult::success(std::move(working), cand_rect);
    }

    std::unordered_set<std::string> locked;
    locked.emplace(active_id);
    std::deque<std::string> queue;
    queue.emplace_back(active_id);

    int guard = 0;
    while (!queue.empty() && guard++ < 64) {
        const std::string pusher_id = std::move(queue.front());
        queue.pop_front();
        const auto* pusher = detail::find_grid_item(working, pusher_id);
        if (pusher == nullptr) {
            continue;
        }
        const GridRect p = pusher->rect;

        for (const auto& item : working) {
            if (item.id != pusher_id && locked.contains(item.id) && grid_overlaps(p, item.rect)) {
                return GridSolveResult::fail();
            }
        }

        std::vector<std::string> victim_ids;
        for (const auto& item : working) {
            if (!locked.contains(item.id) && grid_overlaps(p, item.rect)) {
                victim_ids.push_back(item.id);
            }
        }

        for (const auto& victim_id : victim_ids) {
            auto* b = detail::find_grid_item(working, victim_id);
            if (b == nullptr) {
                continue;
            }
            const auto* orig_b = detail::find_grid_item(orig_layout, victim_id);
            const GridRect ref_b = orig_b != nullptr ? orig_b->rect : b->rect;

            std::vector<GridRect> candidates{
                GridRect{p.col + p.col_span, b->rect.row, b->rect.col_span, b->rect.row_span},
                GridRect{p.col - b->rect.col_span, b->rect.row, b->rect.col_span, b->rect.row_span},
                GridRect{b->rect.col, p.row + p.row_span, b->rect.col_span, b->rect.row_span},
                GridRect{b->rect.col, p.row - b->rect.row_span, b->rect.col_span, b->rect.row_span},
            };

            if (kind == DragKind::Move) {
                candidates.push_back(
                    GridRect{orig_rect.col, orig_rect.row, b->rect.col_span, b->rect.row_span});
                candidates.push_back(GridRect{
                    orig_rect.col + orig_rect.col_span - b->rect.col_span, orig_rect.row,
                    b->rect.col_span, b->rect.row_span});
                candidates.push_back(GridRect{
                    orig_rect.col, orig_rect.row + orig_rect.row_span - b->rect.row_span,
                    b->rect.col_span, b->rect.row_span});
                candidates.push_back(GridRect{
                    orig_rect.col + orig_rect.col_span - b->rect.col_span,
                    orig_rect.row + orig_rect.row_span - b->rect.row_span, b->rect.col_span,
                    b->rect.row_span});
            }

            auto hits_locked = [&](const GridRect& spot) {
                for (const auto& item : working) {
                    if (locked.contains(item.id) && grid_overlaps(spot, item.rect)) {
                        return true;
                    }
                }
                return false;
            };

            std::vector<GridRect> valid_cands;
            for (const auto& cand : candidates) {
                if (grid_in_bounds(cand, cols, rows) && !hits_locked(cand)) {
                    valid_cands.push_back(cand);
                }
            }

            if (valid_cands.empty()) {
                for (int r = 0; r <= rows - b->rect.row_span; ++r) {
                    for (int c = 0; c <= cols - b->rect.col_span; ++c) {
                        const GridRect spot{c, r, b->rect.col_span, b->rect.row_span};
                        if (!hits_locked(spot)) {
                            valid_cands.push_back(spot);
                        }
                    }
                }
            }

            if (valid_cands.empty()) {
                return GridSolveResult::fail();
            }

            auto unlocked_overlaps = [&](const GridRect& spot) {
                int count = 0;
                for (const auto& item : working) {
                    if (item.id != victim_id && !locked.contains(item.id)
                        && grid_overlaps(spot, item.rect)) {
                        ++count;
                    }
                }
                return count;
            };

            std::stable_sort(
                valid_cands.begin(), valid_cands.end(),
                [&](const GridRect& c1, const GridRect& c2) {
                    const int o1 = unlocked_overlaps(c1);
                    const int o2 = unlocked_overlaps(c2);
                    if (o1 != o2) {
                        return o1 < o2;
                    }
                    const int d1 = std::abs(c1.col - ref_b.col) + std::abs(c1.row - ref_b.row);
                    const int d2 = std::abs(c2.col - ref_b.col) + std::abs(c2.row - ref_b.row);
                    return d1 < d2;
                });

            b->rect.col = valid_cands.front().col;
            b->rect.row = valid_cands.front().row;
            locked.insert(victim_id);
            queue.push_back(victim_id);
        }
    }

    if (!grid_layout_is_clean(working, catalog, cols, rows)) {
        return GridSolveResult::fail();
    }

    auto displaced = detail::collect_displaced_ids(orig_layout, working, active_id);
    std::string summary;
    if (!displaced.empty()) {
        summary = "已挤开 " + std::to_string(displaced.size()) + " 张卡片";
    }
    return GridSolveResult::success(
        std::move(working), cand_rect, std::move(displaced), std::move(summary));
}

inline GridSolveResult solve_grid_resize_squeeze(
    const std::vector<GridItem>& orig_layout, std::string_view active_id, const GridRect& orig_rect,
    const GridRect& cand_rect, const CardCatalog& catalog, int cols = kGridCols,
    int rows = kGridRows) {
    auto working = orig_layout;
    auto* active = detail::find_grid_item(working, active_id);
    if (active == nullptr) {
        return GridSolveResult::fail();
    }
    active->rect = cand_rect;

    std::size_t squeezed = 0;
    for (auto& b : working) {
        if (b.id == active_id || !grid_overlaps(cand_rect, b.rect)) {
            continue;
        }
        const auto* orig_b = detail::find_grid_item(orig_layout, b.id);
        if (orig_b == nullptr) {
            return GridSolveResult::fail();
        }
        const auto min_b = card_min_grid_size(catalog, b.id);

        const int push_right = (cand_rect.col + cand_rect.col_span) - b.rect.col;
        const bool can_trim_x = push_right > 0 && (b.rect.col_span - push_right) >= min_b.cols;

        const int push_down = (cand_rect.row + cand_rect.row_span) - b.rect.row;
        const bool can_trim_y = push_down > 0 && (b.rect.row_span - push_down) >= min_b.rows;

        const bool was_right = orig_b->rect.col >= orig_rect.col + orig_rect.col_span;
        const bool was_below = orig_b->rect.row >= orig_rect.row + orig_rect.row_span;

        if (was_right && can_trim_x) {
            b.rect.col += push_right;
            b.rect.col_span -= push_right;
            ++squeezed;
        } else if (was_below && can_trim_y) {
            b.rect.row += push_down;
            b.rect.row_span -= push_down;
            ++squeezed;
        } else if (
            can_trim_x
            && (!can_trim_y || push_right * b.rect.row_span <= push_down * b.rect.col_span)) {
            b.rect.col += push_right;
            b.rect.col_span -= push_right;
            ++squeezed;
        } else if (can_trim_y) {
            b.rect.row += push_down;
            b.rect.row_span -= push_down;
            ++squeezed;
        } else {
            return GridSolveResult::fail();
        }
    }

    if (!grid_layout_is_clean(working, catalog, cols, rows)) {
        return GridSolveResult::fail();
    }

    auto displaced = detail::collect_displaced_ids(orig_layout, working, active_id);
    std::string summary;
    if (squeezed > 0) {
        summary = "已自动挤压 " + std::to_string(squeezed) + " 张相邻卡片让出空间";
    }
    return GridSolveResult::success(
        std::move(working), cand_rect, std::move(displaced), std::move(summary));
}

inline GridSolveResult solve_grid_push(
    const std::vector<GridItem>& orig_layout, std::string_view active_id, const GridRect& orig_rect,
    const GridRect& cand_rect, DragKind kind, std::optional<GridPoint> pointer_grid,
    const CardCatalog& catalog, int cols = kGridCols, int rows = kGridRows) {
    auto pure = solve_grid_push_pure(
        orig_layout, active_id, orig_rect, cand_rect, kind, catalog, cols, rows);
    if (pure.ok) {
        return pure;
    }
    if (kind == DragKind::Resize) {
        auto squeezed = solve_grid_resize_squeeze(
            orig_layout, active_id, orig_rect, cand_rect, catalog, cols, rows);
        if (squeezed.ok) {
            return squeezed;
        }
        return GridSolveResult::fail("相邻卡片已达最小尺寸，无法继续挤压", cand_rect);
    }
    // 满屏布局下移动卡片若纯挤开空间不足，自动退化为互换让位，避免拖在邻卡中部大面积标红。
    auto swapped = solve_grid_swap(
        orig_layout, active_id, orig_rect, cand_rect, kind, pointer_grid, catalog, cols, rows);
    if (swapped.ok) {
        return swapped;
    }
    return GridSolveResult::fail("画板空间不足，无法完整挤开所有重合卡片", cand_rect);
}

inline GridSolveResult solve_grid_collision(
    CollisionMode mode, const std::vector<GridItem>& orig_layout, std::string_view active_id,
    const GridRect& orig_rect, const GridRect& cand_rect, DragKind kind,
    std::optional<GridPoint> pointer_grid, const CardCatalog& catalog, int cols = kGridCols,
    int rows = kGridRows) {
    switch (mode) {
    case CollisionMode::Block:
        return solve_grid_block(orig_layout, active_id, cand_rect, catalog, cols, rows);
    case CollisionMode::Swap:
        return solve_grid_swap(
            orig_layout, active_id, orig_rect, cand_rect, kind, pointer_grid, catalog, cols, rows);
    case CollisionMode::Push:
        return solve_grid_push(
            orig_layout, active_id, orig_rect, cand_rect, kind, pointer_grid, catalog, cols, rows);
    }
    return solve_grid_block(orig_layout, active_id, cand_rect, catalog, cols, rows);
}

} // namespace terminal::ui::layout
