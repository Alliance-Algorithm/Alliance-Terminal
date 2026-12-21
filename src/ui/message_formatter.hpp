#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

#include "rm_proto/codec.hpp"

namespace teleop::ui {

namespace detail {

class FieldFormatter {
public:
    void add_u32(std::string_view name, std::uint32_t value) {
        append_key(name);
        out_ += std::to_string(value);
        out_ += '\n';
    }

    void add_u64(std::string_view name, std::uint64_t value) {
        append_key(name);
        out_ += std::to_string(value);
        out_ += '\n';
    }

    void add_i32(std::string_view name, std::int32_t value) {
        append_key(name);
        out_ += std::to_string(value);
        out_ += '\n';
    }

    void add_bool(std::string_view name, bool value) {
        append_key(name);
        out_ += value ? "true" : "false";
        out_ += '\n';
    }

    void add_float(std::string_view name, float value) {
        append_key(name);
        char buf[64];
        const int n = std::snprintf(buf, sizeof(buf), "%.3f", static_cast<double>(value));
        if (n > 0) {
            out_.append(buf, static_cast<std::size_t>(n));
        }
        out_ += '\n';
    }

    void add_string(std::string_view name, const std::string& value) {
        append_key(name);
        out_ += '"';
        for (const char ch : value) {
            if (ch == '"' || ch == '\\') {
                out_ += '\\';
                out_ += ch;
            } else if (ch == '\n') {
                out_ += "\\n";
            } else if (ch == '\r') {
                out_ += "\\r";
            } else {
                out_ += ch;
            }
        }
        out_ += "\"\n";
    }

    void add_bytes(std::string_view name, const std::string& value) {
        append_key(name);
        if (value.empty()) {
            out_ += "(0 bytes)\n";
            return;
        }
        char buf[8];
        const std::size_t limit = value.size() > 64 ? 64 : value.size();
        for (std::size_t i = 0; i < limit; ++i) {
            if (i > 0) {
                out_ += ' ';
            }
            const auto byte = static_cast<unsigned int>(static_cast<unsigned char>(value[i]));
            const int n = std::snprintf(buf, sizeof(buf), "%02x", byte);
            if (n > 0) {
                out_.append(buf, static_cast<std::size_t>(n));
            }
        }
        if (value.size() > limit) {
            out_ += " ...";
        }
        out_ += " (";
        out_ += std::to_string(value.size());
        out_ += " bytes)\n";
    }

    template <typename Repeated>
    void add_repeated_int(std::string_view name, const Repeated& values) {
        append_key(name);
        out_ += '[';
        for (int i = 0; i < values.size(); ++i) {
            if (i > 0) {
                out_ += ", ";
            }
            out_ += std::to_string(values.Get(i));
        }
        out_ += "]\n";
    }

    void add_raw_line(std::string_view name, std::string_view value) {
        append_key(name);
        out_ += value;
        out_ += '\n';
    }

    [[nodiscard]] std::string finish() {
        if (out_.empty()) {
            return "(empty message)";
        }
        if (out_.back() == '\n') {
            out_.pop_back();
        }
        return std::move(out_);
    }

private:
    void append_key(std::string_view name) {
        out_ += name;
        out_ += ": ";
    }

    std::string out_;
};

inline std::string format_message(const rm::terminal::GameStatus& m) {
    FieldFormatter f;
    if (m.has_current_round()) f.add_u32("current_round", m.current_round());
    if (m.has_total_rounds()) f.add_u32("total_rounds", m.total_rounds());
    if (m.has_red_score()) f.add_u32("red_score", m.red_score());
    if (m.has_blue_score()) f.add_u32("blue_score", m.blue_score());
    if (m.has_current_stage()) f.add_u32("current_stage", m.current_stage());
    if (m.has_stage_countdown_sec()) f.add_i32("stage_countdown_sec", m.stage_countdown_sec());
    if (m.has_stage_elapsed_sec()) f.add_i32("stage_elapsed_sec", m.stage_elapsed_sec());
    if (m.has_is_paused()) f.add_bool("is_paused", m.is_paused());
    if (m.has_game_result()) f.add_u32("game_result", m.game_result());
    if (m.has_end_reason()) f.add_u32("end_reason", m.end_reason());
    return f.finish();
}

inline std::string format_message(const rm::terminal::GlobalUnitStatus& m) {
    FieldFormatter f;
    if (m.has_base_health()) f.add_u32("base_health", m.base_health());
    if (m.has_base_status()) f.add_u32("base_status", m.base_status());
    if (m.has_base_shield()) f.add_u32("base_shield", m.base_shield());
    if (m.has_outpost_r_health()) f.add_u32("outpost_R_health", m.outpost_r_health());
    if (m.has_outpost_r_status()) f.add_u32("outpost_R_status", m.outpost_r_status());
    if (m.has_enemy_base_health()) f.add_u32("enemy_base_health", m.enemy_base_health());
    if (m.has_enemy_base_status()) f.add_u32("enemy_base_status", m.enemy_base_status());
    if (m.has_enemy_base_shield()) f.add_u32("enemy_base_shield", m.enemy_base_shield());
    if (m.has_outpost_b_health()) f.add_u32("outpost_B_health", m.outpost_b_health());
    if (m.has_outpost_b_status()) f.add_u32("outpost_B_status", m.outpost_b_status());
    f.add_repeated_int("robot_health", m.robot_health());
    f.add_repeated_int("robot_bullets", m.robot_bullets());
    if (m.has_total_damage_ally()) f.add_u32("total_damage_ally", m.total_damage_ally());
    if (m.has_total_damage_enemy()) f.add_u32("total_damage_enemy", m.total_damage_enemy());
    if (m.has_total_cp_ally()) f.add_u32("total_CP_ally", m.total_cp_ally());
    if (m.has_total_cp_enemy()) f.add_u32("total_CP_enemy", m.total_cp_enemy());
    return f.finish();
}

inline std::string format_message(const rm::terminal::GlobalLogisticsStatus& m) {
    FieldFormatter f;
    if (m.has_remaining_economy()) f.add_u32("remaining_economy", m.remaining_economy());
    if (m.has_total_economy_obtained()) {
        f.add_u64("total_economy_obtained", m.total_economy_obtained());
    }
    if (m.has_tech_level()) f.add_u32("tech_level", m.tech_level());
    if (m.has_encryption_level()) f.add_u32("encryption_level", m.encryption_level());
    return f.finish();
}

inline std::string format_message(const rm::terminal::GlobalSpecialMechanism& m) {
    FieldFormatter f;
    f.add_repeated_int("mechanism_id", m.mechanism_id());
    f.add_repeated_int("mechanism_time_sec", m.mechanism_time_sec());
    return f.finish();
}

inline std::string format_message(const rm::terminal::Event& m) {
    FieldFormatter f;
    if (m.has_event_id()) f.add_i32("event_id", m.event_id());
    if (m.has_param()) f.add_string("param", m.param());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RobotInjuryStat& m) {
    FieldFormatter f;
    if (m.has_total_damage()) f.add_u32("total_damage", m.total_damage());
    if (m.has_collision_damage()) f.add_u32("collision_damage", m.collision_damage());
    if (m.has_small_projectile_damage()) {
        f.add_u32("small_projectile_damage", m.small_projectile_damage());
    }
    if (m.has_large_projectile_damage()) {
        f.add_u32("large_projectile_damage", m.large_projectile_damage());
    }
    if (m.has_dart_splash_damage()) f.add_u32("dart_splash_damage", m.dart_splash_damage());
    if (m.has_module_offline_damage()) {
        f.add_u32("module_offline_damage", m.module_offline_damage());
    }
    if (m.has_offline_damage()) f.add_u32("offline_damage", m.offline_damage());
    if (m.has_penalty_damage()) f.add_u32("penalty_damage", m.penalty_damage());
    if (m.has_server_kill_damage()) f.add_u32("server_kill_damage", m.server_kill_damage());
    if (m.has_killer_id()) f.add_u32("killer_id", m.killer_id());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RobotRespawnStatus& m) {
    FieldFormatter f;
    if (m.has_is_pending_respawn()) f.add_bool("is_pending_respawn", m.is_pending_respawn());
    if (m.has_total_respawn_progress()) {
        f.add_u32("total_respawn_progress", m.total_respawn_progress());
    }
    if (m.has_current_respawn_progress()) {
        f.add_u32("current_respawn_progress", m.current_respawn_progress());
    }
    if (m.has_can_free_respawn()) f.add_bool("can_free_respawn", m.can_free_respawn());
    if (m.has_gold_cost_for_respawn()) {
        f.add_u32("gold_cost_for_respawn", m.gold_cost_for_respawn());
    }
    if (m.has_can_pay_for_respawn()) f.add_bool("can_pay_for_respawn", m.can_pay_for_respawn());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RobotStaticStatus& m) {
    FieldFormatter f;
    if (m.has_connection_state()) f.add_u32("connection_state", m.connection_state());
    if (m.has_field_state()) f.add_u32("field_state", m.field_state());
    if (m.has_alive_state()) f.add_u32("alive_state", m.alive_state());
    if (m.has_robot_id()) f.add_u32("robot_id", m.robot_id());
    if (m.has_robot_type()) f.add_u32("robot_type", m.robot_type());
    if (m.has_performance_system_shooter()) {
        f.add_u32("performance_system_shooter", m.performance_system_shooter());
    }
    if (m.has_performance_system_chassis()) {
        f.add_u32("performance_system_chassis", m.performance_system_chassis());
    }
    if (m.has_level()) f.add_u32("level", m.level());
    if (m.has_max_health()) f.add_u32("max_health", m.max_health());
    if (m.has_max_heat()) f.add_u32("max_heat", m.max_heat());
    if (m.has_heat_cooldown_rate()) f.add_float("heat_cooldown_rate", m.heat_cooldown_rate());
    if (m.has_max_power()) f.add_u32("max_power", m.max_power());
    if (m.has_max_buffer_energy()) f.add_u32("max_buffer_energy", m.max_buffer_energy());
    if (m.has_max_chassis_energy()) f.add_u32("max_chassis_energy", m.max_chassis_energy());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RobotDynamicStatus& m) {
    FieldFormatter f;
    if (m.has_current_health()) f.add_u32("current_health", m.current_health());
    if (m.has_current_heat()) f.add_float("current_heat", m.current_heat());
    if (m.has_last_projectile_fire_rate()) {
        f.add_float("last_projectile_fire_rate", m.last_projectile_fire_rate());
    }
    if (m.has_reserved()) f.add_u32("reserved", m.reserved());
    if (m.has_current_buffer_energy()) {
        f.add_u32("current_buffer_energy", m.current_buffer_energy());
    }
    if (m.has_current_experience()) f.add_u32("current_experience", m.current_experience());
    if (m.has_experience_for_upgrade()) {
        f.add_u32("experience_for_upgrade", m.experience_for_upgrade());
    }
    if (m.has_total_projectiles_fired()) {
        f.add_u32("total_projectiles_fired", m.total_projectiles_fired());
    }
    if (m.has_remaining_ammo()) f.add_u32("remaining_ammo", m.remaining_ammo());
    if (m.has_is_out_of_combat()) f.add_bool("is_out_of_combat", m.is_out_of_combat());
    if (m.has_out_of_combat_countdown()) {
        f.add_u32("out_of_combat_countdown", m.out_of_combat_countdown());
    }
    if (m.has_can_remote_heal()) f.add_bool("can_remote_heal", m.can_remote_heal());
    if (m.has_can_remote_ammo()) f.add_bool("can_remote_ammo", m.can_remote_ammo());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RobotModuleStatus& m) {
    FieldFormatter f;
    if (m.has_power_manager()) f.add_u32("power_manager", m.power_manager());
    if (m.has_rfid()) f.add_u32("rfid", m.rfid());
    if (m.has_light_strip()) f.add_u32("light_strip", m.light_strip());
    if (m.has_small_shooter()) f.add_u32("small_shooter", m.small_shooter());
    if (m.has_big_shooter()) f.add_u32("big_shooter", m.big_shooter());
    if (m.has_uwb()) f.add_u32("uwb", m.uwb());
    if (m.has_armor()) f.add_u32("armor", m.armor());
    if (m.has_video_transmission()) f.add_u32("video_transmission", m.video_transmission());
    if (m.has_capacitor()) f.add_u32("capacitor", m.capacitor());
    if (m.has_main_controller()) f.add_u32("main_controller", m.main_controller());
    if (m.has_modular_42mm()) f.add_u32("modular_42mm", m.modular_42mm());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RobotPosition& m) {
    FieldFormatter f;
    if (m.has_x()) f.add_float("x", m.x());
    if (m.has_y()) f.add_float("y", m.y());
    if (m.has_z()) f.add_float("z", m.z());
    if (m.has_yaw()) f.add_float("yaw", m.yaw());
    if (m.has_robot_id()) f.add_u32("robot_id", m.robot_id());
    return f.finish();
}

inline std::string format_message(const rm::terminal::Buff& m) {
    FieldFormatter f;
    if (m.has_robot_id()) f.add_u32("robot_id", m.robot_id());
    if (m.has_buff_type()) f.add_u32("buff_type", m.buff_type());
    if (m.has_buff_level()) f.add_i32("buff_level", m.buff_level());
    if (m.has_buff_max_time()) f.add_u32("buff_max_time", m.buff_max_time());
    if (m.has_buff_left_time()) f.add_u32("buff_left_time", m.buff_left_time());
    return f.finish();
}

inline std::string format_message(const rm::terminal::PenaltyInfo& m) {
    FieldFormatter f;
    if (m.has_penalty_type()) f.add_u32("penalty_type", m.penalty_type());
    if (m.has_penalty_effect_sec()) f.add_u32("penalty_effect_sec", m.penalty_effect_sec());
    if (m.has_total_penalty_num()) f.add_u32("total_penalty_num", m.total_penalty_num());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RobotPathPlanInfo& m) {
    FieldFormatter f;
    if (m.has_intention()) f.add_u32("intention", m.intention());
    if (m.has_start_pos_x()) f.add_u32("start_pos_x", m.start_pos_x());
    if (m.has_start_pos_y()) f.add_u32("start_pos_y", m.start_pos_y());
    f.add_repeated_int("offset_x", m.offset_x());
    f.add_repeated_int("offset_y", m.offset_y());
    if (m.has_sender_id()) f.add_u32("sender_id", m.sender_id());
    return f.finish();
}

inline std::string format_message(const rm::terminal::MapClickInfo& m) {
    FieldFormatter f;
    if (m.has_is_send_all()) f.add_u32("is_send_all", m.is_send_all());
    if (m.has_robot_id()) f.add_bytes("robot_id", m.robot_id());
    if (m.has_mark_type()) f.add_u32("mark_type", m.mark_type());
    if (m.has_enemy_id()) f.add_u32("enemy_id", m.enemy_id());
    if (m.has_ascii()) f.add_u32("ascii", m.ascii());
    if (m.has_mark_mode()) f.add_u32("mark_mode", m.mark_mode());
    if (m.has_map_x()) f.add_float("map_x", m.map_x());
    if (m.has_map_y()) f.add_float("map_y", m.map_y());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RadarInfoToClient& m) {
    FieldFormatter f;
    if (m.radar_single_robot_info_size() == 0) {
        f.add_raw_line("radar_single_robot_info", "[]");
        return f.finish();
    }
    for (int i = 0; i < m.radar_single_robot_info_size(); ++i) {
        const auto& item = m.radar_single_robot_info(i);
        std::string row = "{";
        bool first = true;
        auto append_item = [&](std::string_view key, std::uint32_t value) {
            if (!first) {
                row += ", ";
            }
            first = false;
            row += key;
            row += ": ";
            row += std::to_string(value);
        };
        if (item.has_target_pos_x()) append_item("target_pos_x", item.target_pos_x());
        if (item.has_target_pos_y()) append_item("target_pos_y", item.target_pos_y());
        if (item.has_is_high_light()) append_item("is_high_light", item.is_high_light());
        row += '}';
        f.add_raw_line("radar_single_robot_info[" + std::to_string(i) + "]", row);
    }
    return f.finish();
}

inline std::string format_message(const rm::terminal::CustomByteBlock& m) {
    FieldFormatter f;
    if (m.has_data()) f.add_bytes("data", m.data());
    return f.finish();
}

inline std::string format_message(const rm::terminal::TechCoreMotionStateSync& m) {
    FieldFormatter f;
    if (m.has_maximum_difficulty_level()) {
        f.add_u32("maximum_difficulty_level", m.maximum_difficulty_level());
    }
    if (m.has_basic_state()) f.add_u32("basic_state", m.basic_state());
    if (m.has_putin_state()) f.add_u32("putin_state", m.putin_state());
    if (m.has_move_state()) f.add_u32("move_state", m.move_state());
    if (m.has_rotate_state()) f.add_u32("rotate_state", m.rotate_state());
    if (m.has_enemy_core_status()) f.add_u32("enemy_core_status", m.enemy_core_status());
    if (m.has_remain_time_all()) f.add_u32("remain_time_all", m.remain_time_all());
    if (m.has_remain_time_step()) f.add_u32("remain_time_step", m.remain_time_step());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RobotPerformanceSelectionSync& m) {
    FieldFormatter f;
    if (m.has_shooter()) f.add_u32("shooter", m.shooter());
    if (m.has_chassis()) f.add_u32("chassis", m.chassis());
    if (m.has_sentry_control()) f.add_u32("sentry_control", m.sentry_control());
    return f.finish();
}

inline std::string format_message(const rm::terminal::RuneStatusSync& m) {
    FieldFormatter f;
    if (m.has_rune_status()) f.add_u32("rune_status", m.rune_status());
    if (m.has_activated_arms()) f.add_u32("activated_arms", m.activated_arms());
    if (m.has_average_rings()) f.add_float("average_rings", m.average_rings());
    return f.finish();
}

inline std::string format_message(const rm::terminal::SentryStatusSync& m) {
    FieldFormatter f;
    if (m.has_posture_id()) f.add_u32("posture_id", m.posture_id());
    if (m.has_is_weakened()) f.add_bool("is_weakened", m.is_weakened());
    if (m.has_is_powered()) f.add_bool("is_powered", m.is_powered());
    return f.finish();
}

inline std::string format_message(const rm::terminal::DartSelectTargetStatusSync& m) {
    FieldFormatter f;
    if (m.has_target_id()) f.add_u32("target_id", m.target_id());
    if (m.has_open()) f.add_u32("open", m.open());
    return f.finish();
}

inline std::string format_message(const rm::terminal::SentryCtrlResult& m) {
    FieldFormatter f;
    if (m.has_command_id()) f.add_u32("command_id", m.command_id());
    if (m.has_result_code()) f.add_u32("result_code", m.result_code());
    return f.finish();
}

template <typename Other>
inline std::string format_message(const Other&) {
    return "(unsupported message)";
}

} // namespace detail

inline std::string format_payload(const rm::proto::Payload& payload) {
    return std::visit(
        [](const auto& msg) -> std::string { return detail::format_message(msg); }, payload);
}

} // namespace teleop::ui
