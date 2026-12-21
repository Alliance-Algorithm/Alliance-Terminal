#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "rm/terminal.pb.h"
#include "ui/telemetry_store.hpp"

namespace teleop::ui {

inline constexpr std::uint32_t kBaseMaxHealth = 10000;
inline constexpr std::uint32_t kOutpostMaxHealth = 1500;
inline constexpr std::uint32_t kSentryMaxHealth = 400;
inline constexpr std::int64_t kBuffExpireNs = 3'000'000'000LL;

inline constexpr std::array<std::string_view, 8> kValidClientIds{
    "1", "3", "4", "6", "101", "103", "104", "106"};

inline constexpr std::array<std::uint32_t, 4> kCardRelativeIds{1, 3, 4, 7};

enum class Side : std::uint8_t {
    Ally,
    Enemy,
};

struct RingView {
    std::optional<std::uint32_t> health;
    std::uint32_t max_health{1};
    double ratio{0.0};
    Side color_side{Side::Ally};
    bool breathing{false};
    bool destroyed{false};
};

struct BuffView {
    std::uint32_t buff_type{0};
    std::int32_t buff_level{0};
    std::uint32_t buff_left_time{0};
    std::string text;
};

struct RobotCardView {
    std::uint32_t relative_id{0};
    std::uint32_t absolute_id{0};
    bool is_self{false};
    std::optional<std::uint32_t> health;
    std::uint32_t max_health{0};
    double ratio{0.0};
    bool low_health{false};
    bool destroyed{false};
    std::optional<std::uint32_t> remaining_ammo;
    std::vector<BuffView> buffs;
};

struct DashboardSnapshot {
    bool is_red_perspective{false}; // false = blue (default), true = red
    std::uint32_t self_robot_id{0};
    std::string client_id;

    // 0=ally base, 1=ally outpost, 2=enemy outpost, 3=enemy base
    std::array<RingView, 4> rings{};

    std::optional<std::uint32_t> ally_economy;
    std::optional<std::uint32_t> enemy_economy;
    std::optional<std::uint32_t> ally_damage;
    std::optional<std::uint32_t> enemy_damage;
    std::optional<std::uint32_t> ally_cp;
    std::optional<std::uint32_t> enemy_cp;

    std::array<RobotCardView, 4> ally_cards{};
    std::array<RobotCardView, 4> enemy_cards{};
};

inline std::optional<std::uint32_t> parse_valid_client_id(std::string_view text) noexcept {
    if (text == "1") return 1U;
    if (text == "3") return 3U;
    if (text == "4") return 4U;
    if (text == "6") return 6U;
    if (text == "101") return 101U;
    if (text == "103") return 103U;
    if (text == "104") return 104U;
    if (text == "106") return 106U;
    return std::nullopt;
}

inline bool is_red_client_id(std::uint32_t id) noexcept {
    return id == 1U || id == 3U || id == 4U || id == 6U;
}

inline std::string format_buff_text(
    std::uint32_t buff_type, std::int32_t buff_level, std::uint32_t left_time) {
    std::string out;
    if (buff_level > 0) {
        out += '+';
    }
    out += std::to_string(buff_level);
    if (buff_type == 1U || buff_type == 2U || buff_type == 4U || buff_type == 5U) {
        out += '%';
    } else if (buff_type == 3U) {
        out += "/s";
    }
    out += '(';
    out += std::to_string(left_time);
    out += "s)";
    return out;
}

// 非 Qt、单线程的仪表盘状态跟踪器：维护观察血量上限、静态血量上限与 Buff 聚合表。
class DashboardTracker {
public:
    static constexpr std::uint32_t kTopicGameStatus = 10;
    static constexpr std::uint32_t kTopicGlobalUnitStatus = 11;
    static constexpr std::uint32_t kTopicGlobalLogisticsStatus = 12;
    static constexpr std::uint32_t kTopicRobotStaticStatus = 17;
    static constexpr std::uint32_t kTopicRobotDynamicStatus = 18;
    static constexpr std::uint32_t kTopicBuff = 21;

    void reset() {
        observed_caps_.fill(0);
        static_max_health_.clear();
        buffs_.clear();
        last_stage_.reset();
        last_round_.reset();
    }

    void set_client_id(std::string_view client_id) {
        if (client_id == client_id_) {
            return;
        }
        const bool prev_red = is_red_;
        client_id_.assign(client_id.begin(), client_id.end());
        const auto parsed = parse_valid_client_id(client_id_);
        self_robot_id_ = parsed.value_or(0U);
        is_red_ = parsed.has_value() && is_red_client_id(*parsed);
        if (prev_red != is_red_) {
            observed_caps_.fill(0);
        }
    }

    void on_channel_update(std::uint32_t channel, const TelemetryChannel& slot) {
        if (!slot.has_data || !slot.payload.has_value()) {
            return;
        }
        if (channel == kTopicGameStatus) {
            const auto* game = std::get_if<rm::terminal::GameStatus>(&*slot.payload);
            if (game == nullptr) {
                return;
            }
            const std::optional<std::uint32_t> round =
                game->has_current_round() ? std::optional<std::uint32_t>{game->current_round()}
                                          : std::nullopt;
            const std::optional<std::uint32_t> stage =
                game->has_current_stage() ? std::optional<std::uint32_t>{game->current_stage()}
                                          : std::nullopt;
            const bool round_changed =
                round.has_value() && last_round_.has_value() && *round != *last_round_;
            const bool entered_match =
                stage.has_value() && *stage == 4U && (!last_stage_.has_value() || *last_stage_ != 4U);
            if (round_changed || entered_match) {
                observed_caps_.fill(0);
            }
            if (round.has_value()) {
                last_round_ = round;
            }
            if (stage.has_value()) {
                last_stage_ = stage;
            }
            return;
        }

        if (channel == kTopicGlobalUnitStatus) {
            const auto* unit = std::get_if<rm::terminal::GlobalUnitStatus>(&*slot.payload);
            if (unit == nullptr) {
                return;
            }
            const int count = std::min(unit->robot_health_size(), 8);
            for (int i = 0; i < count; ++i) {
                const auto hp = unit->robot_health(i);
                if (hp > observed_caps_[static_cast<std::size_t>(i)]) {
                    observed_caps_[static_cast<std::size_t>(i)] = hp;
                }
            }
            return;
        }

        if (channel == kTopicRobotStaticStatus) {
            const auto* st = std::get_if<rm::terminal::RobotStaticStatus>(&*slot.payload);
            if (st != nullptr && st->has_robot_id() && st->has_max_health()
                && st->max_health() > 0U) {
                static_max_health_[st->robot_id()] = st->max_health();
            }
            return;
        }

        if (channel == kTopicBuff) {
            const auto* buff = std::get_if<rm::terminal::Buff>(&*slot.payload);
            if (buff == nullptr || !buff->has_robot_id() || !buff->has_buff_type()) {
                return;
            }
            const BuffKey key{buff->robot_id(), buff->buff_type()};
            const std::uint32_t left = buff->has_buff_left_time() ? buff->buff_left_time() : 0U;
            if (left == 0U) {
                buffs_.erase(key);
                return;
            }
            BuffEntry entry;
            entry.buff_level = buff->has_buff_level() ? buff->buff_level() : 0;
            entry.buff_left_time = left;
            entry.t_recv_ns = slot.t_recv_ns;
            buffs_[key] = entry;
        }
    }

    // 返回是否有 Buff 因超时被清除。
    bool prune_expired_buffs(std::int64_t now_ns) {
        bool removed = false;
        for (auto it = buffs_.begin(); it != buffs_.end();) {
            if (it->second.t_recv_ns > 0 && now_ns - it->second.t_recv_ns > kBuffExpireNs) {
                it = buffs_.erase(it);
                removed = true;
            } else {
                ++it;
            }
        }
        return removed;
    }

    [[nodiscard]] DashboardSnapshot build(
        const TelemetryStore& store, bool data_available) const {
        DashboardSnapshot snap;
        snap.is_red_perspective = is_red_;
        snap.self_robot_id = self_robot_id_;
        snap.client_id = client_id_;

        snap.rings[0].max_health = kBaseMaxHealth;
        snap.rings[0].color_side = Side::Ally;
        snap.rings[1].max_health = kOutpostMaxHealth;
        snap.rings[1].color_side = Side::Ally;
        snap.rings[2].max_health = kOutpostMaxHealth;
        snap.rings[2].color_side = Side::Enemy;
        snap.rings[3].max_health = kBaseMaxHealth;
        snap.rings[3].color_side = Side::Enemy;

        for (std::size_t i = 0; i < 4; ++i) {
            const auto rel = kCardRelativeIds[i];
            snap.ally_cards[i].relative_id = rel;
            snap.ally_cards[i].absolute_id = is_red_ ? rel : (rel + 100U);
            snap.ally_cards[i].is_self =
                self_robot_id_ != 0U && snap.ally_cards[i].absolute_id == self_robot_id_;

            snap.enemy_cards[i].relative_id = rel;
            snap.enemy_cards[i].absolute_id = is_red_ ? (rel + 100U) : rel;
            snap.enemy_cards[i].is_self = false;
        }

        if (!data_available) {
            return snap;
        }

        // 1. GlobalUnitStatus
        const auto& unit_ch = store.channel(kTopicGlobalUnitStatus);
        if (unit_ch.has_data && unit_ch.payload.has_value()) {
            if (const auto* unit = std::get_if<rm::terminal::GlobalUnitStatus>(&*unit_ch.payload)) {
                // Rings
                if (unit->has_base_health()) {
                    apply_ring_health(snap.rings[0], unit->base_health());
                }
                if (unit->has_base_shield()) {
                    apply_base_status(snap.rings[0], unit->base_shield(), true);
                }

                const bool ally_has_outpost_hp =
                    is_red_ ? unit->has_outpost_r_health() : unit->has_outpost_b_health();
                if (ally_has_outpost_hp) {
                    apply_ring_health(
                        snap.rings[1],
                        is_red_ ? unit->outpost_r_health() : unit->outpost_b_health());
                }
                const bool ally_has_outpost_st =
                    is_red_ ? unit->has_outpost_r_status() : unit->has_outpost_b_status();
                if (ally_has_outpost_st) {
                    apply_outpost_status(
                        snap.rings[1],
                        is_red_ ? unit->outpost_r_status() : unit->outpost_b_status());
                }

                const bool enemy_has_outpost_hp =
                    is_red_ ? unit->has_outpost_b_health() : unit->has_outpost_r_health();
                if (enemy_has_outpost_hp) {
                    apply_ring_health(
                        snap.rings[2],
                        is_red_ ? unit->outpost_b_health() : unit->outpost_r_health());
                }
                const bool enemy_has_outpost_st =
                    is_red_ ? unit->has_outpost_b_status() : unit->has_outpost_r_status();
                if (enemy_has_outpost_st) {
                    apply_outpost_status(
                        snap.rings[2],
                        is_red_ ? unit->outpost_b_status() : unit->outpost_r_status());
                }

                if (unit->has_enemy_base_health()) {
                    apply_ring_health(snap.rings[3], unit->enemy_base_health());
                }
                if (unit->has_enemy_base_shield()) {
                    apply_base_status(snap.rings[3], unit->enemy_base_shield(), false);
                }

                // Damage & CP
                if (unit->has_total_damage_ally()) {
                    snap.ally_damage = unit->total_damage_ally();
                }
                if (unit->has_total_damage_enemy()) {
                    snap.enemy_damage = unit->total_damage_enemy();
                }
                if (unit->has_total_cp_ally()) {
                    snap.ally_cp = unit->total_cp_ally();
                }
                if (unit->has_total_cp_enemy()) {
                    snap.enemy_cp = unit->total_cp_enemy();
                }

                // Robot healths: 0..3 ally (1,3,4,7), 4..7 enemy (1,3,4,7)
                for (int i = 0; i < std::min(unit->robot_health_size(), 8); ++i) {
                    const auto hp = unit->robot_health(i);
                    const auto idx = static_cast<std::size_t>(i);
                    RobotCardView& card = i < 4 ? snap.ally_cards[idx] : snap.enemy_cards[idx - 4];
                    const std::uint32_t cap = resolve_robot_cap(card, idx);
                    card.health = hp;
                    card.max_health = cap;
                    if (hp == 0U) {
                        card.ratio = 0.0;
                        card.destroyed = true;
                        card.low_health = false;
                    } else if (cap > 0U) {
                        card.ratio = std::clamp(
                            static_cast<double>(hp) / static_cast<double>(cap), 0.0, 1.0);
                        card.destroyed = false;
                        card.low_health = (hp * 4U <= cap);
                    }
                }
            }
        }

        // 2. GlobalLogisticsStatus
        const auto& log_ch = store.channel(kTopicGlobalLogisticsStatus);
        if (log_ch.has_data && log_ch.payload.has_value()) {
            if (const auto* log =
                    std::get_if<rm::terminal::GlobalLogisticsStatus>(&*log_ch.payload)) {
                if (log->has_remaining_economy()) {
                    snap.ally_economy = log->remaining_economy();
                }
            }
        }

        // 3. RobotDynamicStatus (self remaining_ammo only)
        const auto& dyn_ch = store.channel(kTopicRobotDynamicStatus);
        if (dyn_ch.has_data && dyn_ch.payload.has_value()) {
            if (const auto* dyn =
                    std::get_if<rm::terminal::RobotDynamicStatus>(&*dyn_ch.payload)) {
                if (dyn->has_remaining_ammo()) {
                    for (auto& card : snap.ally_cards) {
                        if (card.is_self) {
                            card.remaining_ammo = dyn->remaining_ammo();
                        }
                    }
                }
            }
        }

        // 4. Buffs
        auto attach_buffs = [&](RobotCardView& card) {
            for (const auto& [key, entry] : buffs_) {
                if (key.robot_id == card.absolute_id) {
                    BuffView view;
                    view.buff_type = key.buff_type;
                    view.buff_level = entry.buff_level;
                    view.buff_left_time = entry.buff_left_time;
                    view.text = format_buff_text(
                        key.buff_type, entry.buff_level, entry.buff_left_time);
                    card.buffs.push_back(std::move(view));
                }
            }
        };
        for (auto& card : snap.ally_cards) {
            attach_buffs(card);
        }
        for (auto& card : snap.enemy_cards) {
            attach_buffs(card);
        }

        return snap;
    }

private:
    struct BuffKey {
        std::uint32_t robot_id{0};
        std::uint32_t buff_type{0};

        bool operator<(const BuffKey& other) const noexcept {
            if (robot_id != other.robot_id) {
                return robot_id < other.robot_id;
            }
            return buff_type < other.buff_type;
        }
    };

    struct BuffEntry {
        std::int32_t buff_level{0};
        std::uint32_t buff_left_time{0};
        std::int64_t t_recv_ns{0};
    };

    static void apply_ring_health(RingView& ring, std::uint32_t hp) noexcept {
        ring.health = hp;
        if (hp == 0U) {
            ring.ratio = 0.0;
            ring.destroyed = true;
            ring.breathing = false;
        } else {
            ring.destroyed = false;
            ring.ratio = std::clamp(
                static_cast<double>(hp) / static_cast<double>(ring.max_health), 0.0, 1.0);
        }
    }

    static void apply_outpost_status(RingView& ring, std::uint32_t status) noexcept {
        switch (status) {
        case 1U:
            ring.color_side = Side::Ally;
            ring.breathing = false;
            break;
        case 2U:
            ring.color_side = Side::Ally;
            ring.breathing = !ring.destroyed;
            break;
        case 3U:
            ring.color_side = Side::Enemy;
            ring.breathing = !ring.destroyed;
            break;
        case 4U:
            ring.color_side = Side::Enemy;
            ring.breathing = false;
            break;
        default:
            break;
        }
    }

    static void apply_base_status(RingView& ring, std::uint32_t shield, bool is_ally_base) noexcept {
        if (is_ally_base) {
            if (shield == 1U) {
                ring.color_side = Side::Ally;
                ring.breathing = false;
            } else if (shield == 2U) {
                ring.color_side = Side::Enemy;
                ring.breathing = !ring.destroyed;
            }
        } else {
            if (shield == 1U) {
                ring.color_side = Side::Enemy;
                ring.breathing = false;
            } else if (shield == 2U) {
                ring.color_side = Side::Ally;
                ring.breathing = !ring.destroyed;
            }
        }
    }

    [[nodiscard]] std::uint32_t resolve_robot_cap(
        const RobotCardView& card, std::size_t slot_index) const noexcept {
        if (card.relative_id == 7U) {
            return kSentryMaxHealth;
        }
        if (const auto it = static_max_health_.find(card.absolute_id);
            it != static_max_health_.end() && it->second > 0U) {
            return it->second;
        }
        return observed_caps_[slot_index];
    }

    std::string client_id_;
    std::uint32_t self_robot_id_{0};
    bool is_red_{false};
    std::array<std::uint32_t, 8> observed_caps_{};
    std::map<std::uint32_t, std::uint32_t> static_max_health_;
    std::map<BuffKey, BuffEntry> buffs_;
    std::optional<std::uint32_t> last_stage_;
    std::optional<std::uint32_t> last_round_;
};

} // namespace teleop::ui
