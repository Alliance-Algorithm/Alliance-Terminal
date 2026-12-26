#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace terminal::ui::layout {

inline constexpr int kGridCols = 24;
inline constexpr int kGridRows = 14;
inline constexpr double kHudMinOpacity = 0.25;
inline constexpr double kHudMaxOpacity = 1.0;

enum class CardSource : std::uint8_t {
    Builtin,
    Mod,
};

inline constexpr std::uint8_t kCanvasGrid = 1U << 0U;
inline constexpr std::uint8_t kCanvasHud = 1U << 1U;
inline constexpr std::uint8_t kCanvasBoth = kCanvasGrid | kCanvasHud;

enum class CanvasMode : std::uint8_t {
    Grid,
    Hud,
};

inline constexpr std::string_view canvas_mode_name(CanvasMode mode) noexcept {
    switch (mode) {
    case CanvasMode::Grid: return "grid";
    case CanvasMode::Hud: return "hud";
    }
    return "grid";
}

inline std::optional<CanvasMode> parse_canvas_mode(std::string_view text) noexcept {
    if (text == "grid") {
        return CanvasMode::Grid;
    }
    if (text == "hud") {
        return CanvasMode::Hud;
    }
    return std::nullopt;
}

struct CardSpec {
    std::string id;
    std::string title;
    std::string description;
    CardSource source{CardSource::Builtin};
    std::uint8_t modes{kCanvasBoth};
    std::string qml_url;
    bool implemented_in_m3{false};
    int min_cols{4};
    int min_rows{2};
    int default_cols{6};
    int default_rows{4};
    double min_norm_w{0.10};
    double min_norm_h{0.08};
    double default_norm_w{0.18};
    double default_norm_h{0.24};
    double default_opacity{0.85};

    [[nodiscard]] bool supports(CanvasMode mode) const noexcept {
        const std::uint8_t bit = mode == CanvasMode::Grid ? kCanvasGrid : kCanvasHud;
        return (modes & bit) != 0U;
    }
};

struct GridRect {
    int col{0};
    int row{0};
    int col_span{1};
    int row_span{1};

    bool operator==(const GridRect&) const = default;
};

struct GridItem {
    std::string id;
    GridRect rect;

    bool operator==(const GridItem&) const = default;
};

struct HudItem {
    std::string id;
    double x{0.0};
    double y{0.0};
    double w{0.2};
    double h{0.2};
    double opacity{0.85};
};

// 内置与第三方 Mod 卡片共用同一目录注册表（M4 Mod 扫描器直接调用 register_card）。
class CardCatalog {
public:
    CardCatalog() { register_builtins(); }

    void register_card(CardSpec spec) {
        for (auto& existing : cards_) {
            if (existing.id == spec.id) {
                existing = std::move(spec);
                return;
            }
        }
        cards_.push_back(std::move(spec));
    }

    [[nodiscard]] const CardSpec* find(std::string_view id) const noexcept {
        for (const auto& card : cards_) {
            if (card.id == id) {
                return &card;
            }
        }
        return nullptr;
    }

    [[nodiscard]] const std::vector<CardSpec>& cards() const noexcept { return cards_; }

    [[nodiscard]] std::vector<GridItem> default_grid_layout() const {
        return {
            GridItem{"match-top", GridRect{0, 0, 18, 2}},
            GridItem{"health-summary", GridRect{18, 0, 6, 2}},
            GridItem{"video-feed", GridRect{0, 2, 12, 7}},
            GridItem{"tactical-map", GridRect{12, 2, 12, 7}},
            GridItem{"ally-robots", GridRect{0, 9, 6, 5}},
            GridItem{"tactical-ops", GridRect{6, 9, 12, 5}},
            GridItem{"enemy-robots", GridRect{18, 9, 6, 5}},
        };
    }

    [[nodiscard]] std::vector<HudItem> default_hud_layout() const {
        return {
            HudItem{"match-top", 0.26, 0.02, 0.48, 0.10, 0.85},
            HudItem{"ally-robots", 0.015, 0.24, 0.15, 0.46, 0.85},
            HudItem{"enemy-robots", 0.835, 0.24, 0.15, 0.46, 0.85},
        };
    }

private:
    void register_builtins() {
        cards_.clear();
        cards_.push_back(CardSpec{
            .id = "match-top",
            .title = "对局态势",
            .description = "双方基地与前哨站血量、阶段计时、经济与占领对比",
            .source = CardSource::Builtin,
            .modes = kCanvasBoth,
            .qml_url = "qrc:/cards/SkeletonCard.qml",
            .implemented_in_m3 = false,
            .min_cols = 8,
            .min_rows = 2,
            .default_cols = 18,
            .default_rows = 2,
            .min_norm_w = 0.24,
            .min_norm_h = 0.08,
            .default_norm_w = 0.48,
            .default_norm_h = 0.10,
            .default_opacity = 0.85,
        });
        cards_.push_back(CardSpec{
            .id = "health-summary",
            .title = "链路遥测",
            .description = "MQTT 延迟分布、RMCS 通道数、图传帧率与存储余量",
            .source = CardSource::Builtin,
            .modes = kCanvasBoth,
            .qml_url = "qrc:/cards/HealthSummaryCard.qml",
            .implemented_in_m3 = true,
            .min_cols = 4,
            .min_rows = 2,
            .default_cols = 6,
            .default_rows = 2,
            .min_norm_w = 0.16,
            .min_norm_h = 0.10,
            .default_norm_w = 0.22,
            .default_norm_h = 0.14,
            .default_opacity = 0.85,
        });
        cards_.push_back(CardSpec{
            .id = "video-feed",
            .title = "第一视角图传",
            .description = "16:9 低延迟 HEVC 图传与倒装画面翻转",
            .source = CardSource::Builtin,
            .modes = kCanvasGrid,
            .qml_url = "qrc:/cards/VideoFeedCard.qml",
            .implemented_in_m3 = true,
            .min_cols = 6,
            .min_rows = 4,
            .default_cols = 12,
            .default_rows = 7,
            .min_norm_w = 0.25,
            .min_norm_h = 0.25,
            .default_norm_w = 0.40,
            .default_norm_h = 0.40,
            .default_opacity = 1.0,
        });
        cards_.push_back(CardSpec{
            .id = "tactical-map",
            .title = "战场态势图",
            .description = "28×15 m 赛场底图、双方机器人坐标与哨兵路径",
            .source = CardSource::Builtin,
            .modes = kCanvasBoth,
            .qml_url = "qrc:/cards/SkeletonCard.qml",
            .implemented_in_m3 = false,
            .min_cols = 5,
            .min_rows = 4,
            .default_cols = 12,
            .default_rows = 7,
            .min_norm_w = 0.16,
            .min_norm_h = 0.20,
            .default_norm_w = 0.24,
            .default_norm_h = 0.32,
            .default_opacity = 0.85,
        });
        cards_.push_back(CardSpec{
            .id = "ally-robots",
            .title = "己方编队",
            .description = "己方 01 / 03 / 04 / 07 号血量、发弹量与增益状态",
            .source = CardSource::Builtin,
            .modes = kCanvasBoth,
            .qml_url = "qrc:/cards/SkeletonCard.qml",
            .implemented_in_m3 = false,
            .min_cols = 4,
            .min_rows = 3,
            .default_cols = 6,
            .default_rows = 5,
            .min_norm_w = 0.11,
            .min_norm_h = 0.20,
            .default_norm_w = 0.15,
            .default_norm_h = 0.46,
            .default_opacity = 0.85,
        });
        cards_.push_back(CardSpec{
            .id = "tactical-ops",
            .title = "战术指令",
            .description = "发射与底盘性能体系选择、远程补弹上行",
            .source = CardSource::Builtin,
            .modes = kCanvasBoth,
            .qml_url = "qrc:/cards/SkeletonCard.qml",
            .implemented_in_m3 = false,
            .min_cols = 6,
            .min_rows = 3,
            .default_cols = 12,
            .default_rows = 5,
            .min_norm_w = 0.20,
            .min_norm_h = 0.14,
            .default_norm_w = 0.30,
            .default_norm_h = 0.18,
            .default_opacity = 0.85,
        });
        cards_.push_back(CardSpec{
            .id = "enemy-robots",
            .title = "敌方编队",
            .description = "敌方 01 / 03 / 04 / 07 号血量与存活状态",
            .source = CardSource::Builtin,
            .modes = kCanvasBoth,
            .qml_url = "qrc:/cards/SkeletonCard.qml",
            .implemented_in_m3 = false,
            .min_cols = 4,
            .min_rows = 3,
            .default_cols = 6,
            .default_rows = 5,
            .min_norm_w = 0.11,
            .min_norm_h = 0.20,
            .default_norm_w = 0.15,
            .default_norm_h = 0.46,
            .default_opacity = 0.85,
        });
    }

    std::vector<CardSpec> cards_;
};

} // namespace terminal::ui::layout
