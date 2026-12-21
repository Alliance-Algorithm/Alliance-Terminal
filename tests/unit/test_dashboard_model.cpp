#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "rm_proto/codec.hpp"
#include "ui/dashboard_model.hpp"
#include "ui/message_formatter.hpp"

namespace {

namespace ui = teleop::ui;

std::span<const std::byte> bytes_of(const std::vector<std::uint8_t>& input) {
    return std::span<const std::byte>{
        reinterpret_cast<const std::byte*>(input.data()), input.size()};
}

template <typename Msg>
void feed(
    ui::TelemetryStore& store, ui::DashboardTracker& tracker, const Msg& msg, std::uint64_t seq,
    std::int64_t t_recv_ns) {
    const auto encoded = rm::proto::encode(msg);
    store.update(encoded.topic_id, seq, t_recv_ns, 0, bytes_of(encoded.bytes));
    tracker.on_channel_update(encoded.topic_id, store.channel(encoded.topic_id));
}

} // namespace

TEST(DashboardModel, BlueAndRedPerspectiveOutpostMappingAndRings) {
    ui::TelemetryStore store;
    ui::DashboardTracker tracker;
    tracker.set_client_id("103"); // Blue infantry 3

    rm::terminal::GlobalUnitStatus unit;
    unit.set_base_health(10000);
    unit.set_base_shield(2); // Ally base temporarily occupied by enemy
    unit.set_outpost_r_health(1200);
    unit.set_outpost_r_status(3); // Enemy temp
    unit.set_outpost_b_health(750);
    unit.set_outpost_b_status(2); // Ally temp
    unit.set_enemy_base_health(0); // Destroyed
    unit.set_enemy_base_shield(2); // Ally temp, but destroyed -> no breathing
    unit.set_total_damage_ally(188);
    unit.set_total_damage_enemy(600);
    unit.set_total_cp_ally(27);
    unit.set_total_cp_enemy(16);
    feed(store, tracker, unit, 1, 1'000'000'000LL);

    rm::terminal::GlobalLogisticsStatus logistics;
    logistics.set_remaining_economy(350);
    feed(store, tracker, logistics, 2, 1'000'000'000LL);

    const auto blue_snap = tracker.build(store, true);
    EXPECT_FALSE(blue_snap.is_red_perspective);
    EXPECT_EQ(blue_snap.self_robot_id, 103U);
    // Ally base: enemy color + breathing
    EXPECT_EQ(blue_snap.rings[0].health, 10000U);
    EXPECT_EQ(blue_snap.rings[0].color_side, ui::Side::Enemy);
    EXPECT_TRUE(blue_snap.rings[0].breathing);
    // Blue perspective: ally outpost = B (750), enemy outpost = R (1200)
    EXPECT_EQ(blue_snap.rings[1].health, 750U);
    EXPECT_EQ(blue_snap.rings[1].color_side, ui::Side::Ally);
    EXPECT_TRUE(blue_snap.rings[1].breathing);
    EXPECT_EQ(blue_snap.rings[2].health, 1200U);
    EXPECT_EQ(blue_snap.rings[2].color_side, ui::Side::Enemy);
    EXPECT_TRUE(blue_snap.rings[2].breathing);
    // Enemy base destroyed: no breathing
    EXPECT_EQ(blue_snap.rings[3].health, 0U);
    EXPECT_TRUE(blue_snap.rings[3].destroyed);
    EXPECT_FALSE(blue_snap.rings[3].breathing);
    EXPECT_EQ(blue_snap.ally_economy, 350U);
    EXPECT_FALSE(blue_snap.enemy_economy.has_value());
    EXPECT_EQ(blue_snap.ally_cp, 27U);
    EXPECT_EQ(blue_snap.enemy_cp, 16U);

    // Switch to Red perspective (1): ally outpost = R (1200), enemy outpost = B (750)
    tracker.set_client_id("1");
    const auto red_snap = tracker.build(store, true);
    EXPECT_TRUE(red_snap.is_red_perspective);
    EXPECT_EQ(red_snap.self_robot_id, 1U);
    EXPECT_EQ(red_snap.rings[1].health, 1200U);
    EXPECT_EQ(red_snap.rings[2].health, 750U);
}

TEST(DashboardModel, RobotCardsCapsAmmoAndBuffs) {
    ui::TelemetryStore store;
    ui::DashboardTracker tracker;
    tracker.set_client_id("103"); // Blue 3

    rm::terminal::GlobalUnitStatus unit;
    // Ally 1,3,4,7 then Enemy 1,3,4,7
    for (std::uint32_t hp : {300U, 200U, 150U, 20U, 250U, 100U, 0U, 400U}) {
        unit.add_robot_health(hp);
    }
    feed(store, tracker, unit, 1, 1'000'000'000LL);

    // Static max_health for Blue 3 (103) = 250
    rm::terminal::RobotStaticStatus stat;
    stat.set_robot_id(103);
    stat.set_max_health(250);
    feed(store, tracker, stat, 2, 1'000'000'000LL);

    // Self remaining ammo
    rm::terminal::RobotDynamicStatus dyn;
    dyn.set_remaining_ammo(88);
    feed(store, tracker, dyn, 3, 1'000'000'000LL);

    // Buffs: Blue 3 attack +200% (60s), Blue 3 cooldown +50/s (10s), Red 1 defense +25% (5s)
    rm::terminal::Buff b1;
    b1.set_robot_id(103);
    b1.set_buff_type(1);
    b1.set_buff_level(200);
    b1.set_buff_left_time(60);
    feed(store, tracker, b1, 4, 1'000'000'000LL);

    rm::terminal::Buff b2;
    b2.set_robot_id(103);
    b2.set_buff_type(3);
    b2.set_buff_level(50);
    b2.set_buff_left_time(10);
    feed(store, tracker, b2, 5, 1'500'000'000LL);

    rm::terminal::Buff b3;
    b3.set_robot_id(1);
    b3.set_buff_type(2);
    b3.set_buff_level(25);
    b3.set_buff_left_time(5);
    feed(store, tracker, b3, 6, 1'000'000'000LL);

    const auto snap = tracker.build(store, true);
    // Ally 3 is self: static max_health=250, ammo=88, 2 buffs
    EXPECT_TRUE(snap.ally_cards[1].is_self);
    EXPECT_EQ(snap.ally_cards[1].max_health, 250U);
    EXPECT_EQ(snap.ally_cards[1].remaining_ammo, 88U);
    ASSERT_EQ(snap.ally_cards[1].buffs.size(), 2U);
    EXPECT_EQ(snap.ally_cards[1].buffs[0].text, "+200%(60s)");
    EXPECT_EQ(snap.ally_cards[1].buffs[1].text, "+50/s(10s)");

    // Other cards have no ammo
    EXPECT_FALSE(snap.ally_cards[0].remaining_ammo.has_value());
    EXPECT_FALSE(snap.enemy_cards[0].remaining_ammo.has_value());

    // Ally 7 sentry: fixed cap 400, hp=20 -> lowHealth
    EXPECT_EQ(snap.ally_cards[3].max_health, 400U);
    EXPECT_TRUE(snap.ally_cards[3].low_health);

    // Enemy 1 (absolute 1) has defense buff
    ASSERT_EQ(snap.enemy_cards[0].buffs.size(), 1U);
    EXPECT_EQ(snap.enemy_cards[0].buffs[0].text, "+25%(5s)");

    // Enemy 4 destroyed
    EXPECT_TRUE(snap.enemy_cards[2].destroyed);

    // Expire buffs at t = 4.2s: b1 and b3 expire (>3s), b2 remains (2.7s)
    EXPECT_TRUE(tracker.prune_expired_buffs(4'200'000'000LL));
    const auto after = tracker.build(store, true);
    ASSERT_EQ(after.ally_cards[1].buffs.size(), 1U);
    EXPECT_EQ(after.ally_cards[1].buffs[0].buff_type, 3U);
    EXPECT_TRUE(after.enemy_cards[0].buffs.empty());

    // Data unavailable clears values to nullopt
    const auto offline = tracker.build(store, false);
    EXPECT_FALSE(offline.rings[0].health.has_value());
    EXPECT_FALSE(offline.ally_cards[1].health.has_value());
    EXPECT_FALSE(offline.ally_cards[1].remaining_ammo.has_value());
}

TEST(MessageFormatter, FormatsDownlinkPayloads) {
    rm::terminal::GameStatus status;
    status.set_current_round(2);
    status.set_current_stage(4);
    status.set_is_paused(false);
    const std::string text = ui::format_payload(rm::proto::Payload{status});
    EXPECT_NE(text.find("current_round: 2"), std::string::npos);
    EXPECT_NE(text.find("current_stage: 4"), std::string::npos);
    EXPECT_NE(text.find("is_paused: false"), std::string::npos);

    rm::terminal::Event ev;
    ev.set_event_id(5);
    ev.set_param("outpost");
    const std::string ev_text = ui::format_payload(rm::proto::Payload{ev});
    EXPECT_NE(ev_text.find("event_id: 5"), std::string::npos);
    EXPECT_NE(ev_text.find("param: \"outpost\""), std::string::npos);
}
