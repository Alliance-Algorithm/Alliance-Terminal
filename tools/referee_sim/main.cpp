// 假裁判系统：MQTT 客户端，按官方频率发 23 路下行，订阅 8 路上行并校验。
// 图传 UDP 3334 仿真由 M2 的 video-sim 独立承担。
// 用 MQTTAsync：同步 API 的 QoS1 publish 在 Paho 1.3.13 上约 90 ms/条，
// 会直接拖垮 50 Hz 的下行节拍。

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <MQTTAsync.h>

#include "rm/terminal.pb.h"
#include "rm_proto/codec.hpp"
#include "rm_proto/topics.hpp"

namespace {

namespace rmmsg = rm::terminal;

volatile std::sig_atomic_t g_stop = 0;
std::int64_t g_start_ns = 0;
std::mutex g_log_mutex;

std::int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void on_signal(int) { g_stop = 1; }

void log_line(const char* level, const char* module, const char* format, ...) {
    const auto now = now_ns();
    const auto elapsed_s = now >= g_start_ns ? (now - g_start_ns) / 1'000'000'000 : 0;

    std::lock_guard<std::mutex> lock{g_log_mutex};
    std::printf("[%04lld][%s][%s] ", static_cast<long long>(elapsed_s), level, module);
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::putchar('\n');
    std::fflush(stdout);
}

struct Options {
    std::string broker = "tcp://127.0.0.1:1883";
    std::string client_id = "referee-sim";
    double duration_s = 0.0;
    unsigned stats_hz = 1;
    bool check_rates = false;
};

void print_usage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "\n"
        "  --broker URI           broker address (default tcp://127.0.0.1:1883)\n"
        "  --client-id STR        MQTT client id (default referee-sim)\n"
        "  --duration SEC         run time, 0 = until SIGINT/SIGTERM (default 0)\n"
        "  --stats-hz HZ          periodic status line, 0 disables (default 1)\n"
        "  --check-rates          exit 3 if CustomControl average rate is outside 75+-10%%\n"
        "  --help                 show this help\n"
        "\n"
        "Publishes 23 downlink topics (50/10/5/1 Hz) and subscribes 8 uplink topics.\n"
        "KeyboardMouseControl is not subscribed: v1 does not implement it.\n",
        argv0);
}

bool parse_double(const char* text, double& out) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(text, &end);
    if (errno != 0 || end == text || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    out = value;
    return true;
}

bool parse_unsigned(const char* text, unsigned& out) {
    if (text == nullptr || *text == '\0' || *text == '-') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value > 1'000'000UL) {
        return false;
    }
    out = static_cast<unsigned>(value);
    return true;
}

std::int64_t seconds_to_ns(double seconds) {
    return static_cast<std::int64_t>(seconds * 1'000'000'000.0);
}

std::int64_t period_for(std::uint32_t id) {
    switch (id) {
    case 26: return 20'000'000;    // CustomByteBlock 50 Hz
    case 18: return 100'000'000;   // RobotDynamicStatus 10 Hz
    case 10: return 200'000'000;   // GameStatus 5 Hz
    default: return 1'000'000'000; // 其余 1 Hz
    }
}

rm::proto::Payload make_down(std::uint32_t id, std::uint64_t seq) {
    switch (id) {
    case 10: {
        rmmsg::GameStatus message;
        message.set_current_round(1);
        message.set_total_rounds(3);
        message.set_red_score(static_cast<std::uint32_t>((seq / 5) % 200));
        message.set_blue_score(static_cast<std::uint32_t>((seq / 7) % 200));
        message.set_current_stage(1);
        message.set_stage_countdown_sec(300 - static_cast<int>(seq % 300));
        message.set_stage_elapsed_sec(static_cast<int>(seq % 300));
        message.set_is_paused(false);
        message.set_game_result(0);
        message.set_end_reason(0);
        return message;
    }
    case 11: {
        rmmsg::GlobalUnitStatus message;
        message.set_base_health(5000);
        message.set_base_status(1);
        message.set_base_shield(0);
        message.set_outpost_r_health(1500);
        message.set_outpost_r_status(1);
        message.set_enemy_base_health(4200);
        message.set_enemy_base_status(1);
        message.set_enemy_base_shield(0);
        message.set_outpost_b_health(1500);
        message.set_outpost_b_status(1);
        for (int i = 0; i < 16; ++i) {
            message.add_robot_health(static_cast<std::uint32_t>(200 + i));
            message.add_robot_bullets(i * 10);
        }
        message.set_total_damage_ally(static_cast<std::uint32_t>(seq * 3));
        message.set_total_damage_enemy(static_cast<std::uint32_t>(seq * 2));
        message.set_total_cp_ally(static_cast<std::uint32_t>(seq));
        message.set_total_cp_enemy(static_cast<std::uint32_t>(seq / 2));
        return message;
    }
    case 12: {
        rmmsg::GlobalLogisticsStatus message;
        message.set_remaining_economy(static_cast<std::uint32_t>(1000 + seq));
        message.set_total_economy_obtained(static_cast<std::uint64_t>(5000 + seq));
        message.set_tech_level(static_cast<std::uint32_t>(seq % 5));
        message.set_encryption_level(static_cast<std::uint32_t>(seq % 3));
        return message;
    }
    case 13: {
        rmmsg::GlobalSpecialMechanism message;
        message.add_mechanism_id(1);
        message.add_mechanism_time_sec(60);
        return message;
    }
    case 14: {
        rmmsg::Event message;
        message.set_event_id(static_cast<int>(seq % 8));
        message.set_param("sim");
        return message;
    }
    case 15: {
        rmmsg::RobotInjuryStat message;
        message.set_total_damage(static_cast<std::uint32_t>(seq * 5));
        message.set_collision_damage(static_cast<std::uint32_t>(seq));
        message.set_small_projectile_damage(static_cast<std::uint32_t>(seq * 2));
        message.set_large_projectile_damage(static_cast<std::uint32_t>(seq / 2));
        message.set_dart_splash_damage(0);
        message.set_module_offline_damage(0);
        message.set_offline_damage(0);
        message.set_penalty_damage(0);
        message.set_server_kill_damage(0);
        message.set_killer_id(1);
        return message;
    }
    case 16: {
        rmmsg::RobotRespawnStatus message;
        message.set_is_pending_respawn(false);
        message.set_total_respawn_progress(0);
        message.set_current_respawn_progress(0);
        message.set_can_free_respawn(false);
        message.set_gold_cost_for_respawn(0);
        message.set_can_pay_for_respawn(false);
        return message;
    }
    case 17: {
        rmmsg::RobotStaticStatus message;
        message.set_connection_state(1);
        message.set_field_state(1);
        message.set_alive_state(1);
        message.set_robot_id(1);
        message.set_robot_type(1);
        message.set_performance_system_shooter(1);
        message.set_performance_system_chassis(1);
        message.set_level(1);
        message.set_max_health(200);
        message.set_max_heat(100);
        message.set_heat_cooldown_rate(10.0F);
        message.set_max_power(80);
        message.set_max_buffer_energy(60);
        message.set_max_chassis_energy(100);
        return message;
    }
    case 18: {
        rmmsg::RobotDynamicStatus message;
        message.set_current_health(static_cast<std::uint32_t>(200 - (seq % 20)));
        message.set_current_heat(static_cast<float>(seq % 100));
        message.set_last_projectile_fire_rate(1.0F);
        message.set_reserved(0);
        message.set_current_buffer_energy(static_cast<std::uint32_t>(seq % 60));
        message.set_current_experience(static_cast<std::uint32_t>(seq % 500));
        message.set_experience_for_upgrade(500);
        message.set_total_projectiles_fired(static_cast<std::uint32_t>(seq * 2));
        message.set_remaining_ammo(static_cast<std::uint32_t>(100 - (seq % 50)));
        message.set_is_out_of_combat(false);
        message.set_out_of_combat_countdown(0);
        message.set_can_remote_heal(true);
        message.set_can_remote_ammo(true);
        return message;
    }
    case 19: {
        rmmsg::RobotModuleStatus message;
        message.set_power_manager(1);
        message.set_rfid(1);
        message.set_light_strip(1);
        message.set_small_shooter(1);
        message.set_big_shooter(1);
        message.set_uwb(1);
        message.set_armor(1);
        message.set_video_transmission(1);
        message.set_capacitor(1);
        message.set_main_controller(1);
        message.set_modular_42mm(1);
        return message;
    }
    case 20: {
        rmmsg::RobotPosition message;
        const double phase = static_cast<double>(seq % 360) * 3.14159265358979323846 / 180.0;
        message.set_x(static_cast<float>(10.0 + 2.0 * std::cos(phase)));
        message.set_y(static_cast<float>(5.0 + 2.0 * std::sin(phase)));
        message.set_z(0.0F);
        message.set_yaw(static_cast<float>(seq % 360));
        message.set_robot_id(1);
        return message;
    }
    case 21: {
        rmmsg::Buff message;
        message.set_robot_id(1);
        message.set_buff_type(1);
        message.set_buff_level(1);
        message.set_buff_max_time(30);
        message.set_buff_left_time(static_cast<std::uint32_t>(30 - (seq % 30)));
        return message;
    }
    case 22: {
        rmmsg::PenaltyInfo message;
        message.set_penalty_type(1);
        message.set_penalty_effect_sec(10);
        message.set_total_penalty_num(static_cast<std::uint32_t>(seq % 3));
        return message;
    }
    case 23: {
        rmmsg::RobotPathPlanInfo message;
        message.set_intention(1);
        message.set_start_pos_x(static_cast<std::uint32_t>(seq % 28));
        message.set_start_pos_y(static_cast<std::uint32_t>(seq % 15));
        message.add_offset_x(1);
        message.add_offset_x(2);
        message.add_offset_x(3);
        message.add_offset_y(0);
        message.add_offset_y(1);
        message.add_offset_y(2);
        message.set_sender_id(1);
        return message;
    }
    case 24: {
        rmmsg::MapClickInfo message;
        message.set_is_send_all(0);
        message.set_robot_id(std::string(7, '\x01'));
        message.set_mark_type(1);
        message.set_enemy_id(1);
        message.set_ascii(65);
        message.set_mark_mode(1);
        message.set_map_x(1.5F);
        message.set_map_y(2.5F);
        return message;
    }
    case 25: {
        rmmsg::RadarInfoToClient message;
        for (int i = 0; i < 3; ++i) {
            auto* robot = message.add_radar_single_robot_info();
            robot->set_target_pos_x(
                static_cast<std::uint32_t>(i) * 10U + static_cast<std::uint32_t>(seq % 10));
            robot->set_target_pos_y(static_cast<std::uint32_t>(i) * 5U);
            robot->set_is_high_light(0);
        }
        return message;
    }
    case 26: {
        rmmsg::CustomByteBlock message;
        std::string data(300, '\0');
        for (std::size_t i = 0; i < data.size(); ++i) {
            data[i] = static_cast<char>((seq + i) & 0xFFU);
        }
        for (int i = 0; i < 4; ++i) {
            data[static_cast<std::size_t>(i)] = static_cast<char>((seq >> ((3 - i) * 8)) & 0xFFU);
        }
        message.set_data(data);
        return message;
    }
    case 27: {
        rmmsg::TechCoreMotionStateSync message;
        message.set_maximum_difficulty_level(3);
        message.set_basic_state(1);
        message.set_putin_state(0);
        message.set_move_state(1);
        message.set_rotate_state(0);
        message.set_enemy_core_status(1);
        message.set_remain_time_all(static_cast<std::uint32_t>(300 - seq % 300));
        message.set_remain_time_step(static_cast<std::uint32_t>(seq % 10));
        return message;
    }
    case 28: {
        rmmsg::RobotPerformanceSelectionSync message;
        message.set_shooter(1);
        message.set_chassis(1);
        message.set_sentry_control(0);
        return message;
    }
    case 29: {
        rmmsg::RuneStatusSync message;
        message.set_rune_status(1);
        message.set_activated_arms(static_cast<std::uint32_t>(seq % 5));
        message.set_average_rings(static_cast<float>(seq % 10));
        return message;
    }
    case 30: {
        rmmsg::SentryStatusSync message;
        message.set_posture_id(1);
        message.set_is_weakened(false);
        message.set_is_powered(true);
        return message;
    }
    case 31: {
        rmmsg::DartSelectTargetStatusSync message;
        message.set_target_id(1);
        message.set_open(0);
        return message;
    }
    case 32: {
        rmmsg::SentryCtrlResult message;
        message.set_command_id(1);
        message.set_result_code(0);
        return message;
    }
    default: return rmmsg::CustomByteBlock{};
    }
}

struct DownTopic {
    std::string name;
    std::uint32_t id = 0;
    int qos = 0;
    std::int64_t period_ns = 0;
    std::int64_t next_ns = 0;
    std::uint64_t seq = 0;
    // Paho 异步 publish 不复制 payload；每路留 8 个槽，1 Hz 的回绕周期远大于本地投递时间。
    std::array<std::vector<std::uint8_t>, 8> buffers{};
    std::size_t buffer_index = 0;
};

struct Stats {
    std::uint64_t down_tx = 0;
    std::uint64_t up_rx = 0;
    std::uint64_t up_bad = 0;
    std::uint64_t up_unexpected = 0;
    std::uint64_t connect_ok = 0;
    std::uint64_t connect_failures = 0;
    std::uint64_t reconnects = 0;
    std::uint64_t pub_errors = 0;
    std::array<std::uint64_t, rm::proto::kTopicCount + 1> up_by_id{};
    std::array<bool, rm::proto::kTopicCount + 1> up_seen{};
};

class RefereeSim {
public:
    RefereeSim(
        const Options& options, MQTTAsync client, std::vector<DownTopic> down,
        std::vector<std::string> up_names)
        : options_{options}
        , client_{client}
        , down_{std::move(down)}
        , up_names_{std::move(up_names)} {}

    static void on_connect(void* context, MQTTAsync_successData* response) {
        auto* self = static_cast<RefereeSim*>(context);
        (void)response;
        self->connected_ = true;
        self->connect_in_progress_ = false;
        bool first = false;
        {
            std::lock_guard<std::mutex> lock{self->stats_mutex_};
            first = self->stats_.connect_ok == 0;
            ++self->stats_.connect_ok;
            if (!first) {
                ++self->stats_.reconnects;
            }
        }
        if (first) {
            std::int64_t expected = 0;
            self->first_connect_ns_.compare_exchange_strong(
                expected, now_ns(), std::memory_order_acq_rel);
        }
        log_line(
            "INFO", "MQTT", "connected broker=%s%s", self->options_.broker.c_str(),
            first ? "" : " (reconnect)");
        self->subscribe();
    }

    static void on_subscribe_success(void* context, MQTTAsync_successData* response) {
        auto* self = static_cast<RefereeSim*>(context);
        (void)response;
        self->subscribed_.store(true, std::memory_order_release);
        log_line("INFO", "MQTT", "subscribed topics=%zu", self->up_names_.size());
    }

    static void on_subscribe_failure(void* context, MQTTAsync_failureData* response) {
        auto* self = static_cast<RefereeSim*>(context);
        self->subscribed_.store(false, std::memory_order_release);
        log_line(
            "ERROR", "MQTT", "subscribe ack failed code=%d message=%s",
            response == nullptr ? 0 : response->code,
            response == nullptr || response->message == nullptr ? "-" : response->message);
    }

    static void on_disconnect_done(void* context, MQTTAsync_successData* response) {
        auto* self = static_cast<RefereeSim*>(context);
        (void)response;
        self->disconnect_done_.store(true, std::memory_order_release);
    }

    static void on_disconnect_failure(void* context, MQTTAsync_failureData* response) {
        auto* self = static_cast<RefereeSim*>(context);
        (void)response;
        self->disconnect_done_.store(true, std::memory_order_release);
    }

    static void on_connect_failure(void* context, MQTTAsync_failureData* response) {
        auto* self = static_cast<RefereeSim*>(context);
        self->connected_ = false;
        self->connect_in_progress_ = false;
        bool first = false;
        {
            std::lock_guard<std::mutex> lock{self->stats_mutex_};
            first = self->stats_.connect_failures == 0;
            ++self->stats_.connect_failures;
        }
        if (first) {
            log_line(
                "WARN", "MQTT", "connect failed code=%d message=%s",
                response == nullptr ? 0 : response->code,
                response == nullptr || response->message == nullptr ? "-" : response->message);
        }
    }

    static void on_connection_lost(void* context, char* cause) {
        auto* self = static_cast<RefereeSim*>(context);
        self->connected_ = false;
        self->subscribed_.store(false, std::memory_order_release);
        log_line("WARN", "MQTT", "connection lost cause=%s", cause == nullptr ? "-" : cause);
    }

    static int on_message(void* context, char* topic, int topic_len, MQTTAsync_message* message) {
        auto* self = static_cast<RefereeSim*>(context);
        self->handle_message(topic, topic_len, message);
        return 1;
    }

    void run() {
        const std::int64_t start = now_ns();
        run_start_ns_ = start;
        const std::int64_t end =
            options_.duration_s > 0.0 ? start + seconds_to_ns(options_.duration_s) : 0;
        std::int64_t next_stats =
            options_.stats_hz == 0 ? 0 : start + 1'000'000'000 / options_.stats_hz;

        while (g_stop == 0 && (end == 0 || now_ns() < end)) {
            if (!connected_) {
                maybe_connect(now_ns());
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }

            publish_due();

            const std::int64_t now = now_ns();
            if (next_stats != 0 && now >= next_stats) {
                print_stats();
                next_stats += 1'000'000'000 / options_.stats_hz;
                if (next_stats <= now) {
                    next_stats = now + 1'000'000'000 / options_.stats_hz;
                }
            }

            const std::int64_t wait_ns = compute_wait_ns(now, end, next_stats);
            const std::int64_t sleep_ms =
                std::clamp<std::int64_t>((wait_ns + 999'999) / 1'000'000, 0, 10);
            if (sleep_ms > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
            }
        }
        run_end_ns_ = now_ns();
    }

    void disconnect_and_wait() {
        if (!connected_.load(std::memory_order_acquire)) {
            return;
        }
        disconnect_done_.store(false, std::memory_order_release);
        MQTTAsync_disconnectOptions disconnect_options = MQTTAsync_disconnectOptions_initializer;
        disconnect_options.timeout = 1000;
        disconnect_options.onSuccess = &RefereeSim::on_disconnect_done;
        disconnect_options.onFailure = &RefereeSim::on_disconnect_failure;
        disconnect_options.context = this;
        if (MQTTAsync_disconnect(client_, &disconnect_options) != MQTTASYNC_SUCCESS) {
            return;
        }
        const auto deadline = now_ns() + 1'200'000'000;
        while (!disconnect_done_.load(std::memory_order_acquire) && now_ns() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    int finish_report() {
        print_summary();
        if (options_.check_rates) {
            return check_rates() ? 0 : 3;
        }
        return 0;
    }

private:
    void maybe_connect(std::int64_t now) {
        if (connect_in_progress_ || connected_) {
            return;
        }
        if (last_connect_attempt_ns_ != 0 && now - last_connect_attempt_ns_ < 500'000'000) {
            return;
        }
        last_connect_attempt_ns_ = now;
        connect_in_progress_ = true;

        MQTTAsync_connectOptions connect_options = MQTTAsync_connectOptions_initializer;
        connect_options.keepAliveInterval = 10;
        connect_options.cleansession = 1;
        connect_options.onSuccess = &RefereeSim::on_connect;
        connect_options.onFailure = &RefereeSim::on_connect_failure;
        connect_options.context = this;

        const int rc = MQTTAsync_connect(client_, &connect_options);
        if (rc != MQTTASYNC_SUCCESS) {
            connect_in_progress_ = false;
            bool first = false;
            {
                std::lock_guard<std::mutex> lock{stats_mutex_};
                first = stats_.connect_failures == 0;
                ++stats_.connect_failures;
            }
            if (first) {
                log_line("WARN", "MQTT", "connect call failed rc=%d retry_ms=500", rc);
            }
        }
    }

    bool subscribe() {
        std::vector<char*> topics;
        std::vector<int> qos;
        topics.reserve(up_names_.size());
        qos.reserve(up_names_.size());
        for (auto& name : up_names_) {
            topics.push_back(name.data());
            qos.push_back(1);
        }
        MQTTAsync_responseOptions response = MQTTAsync_responseOptions_initializer;
        response.onSuccess = &RefereeSim::on_subscribe_success;
        response.onFailure = &RefereeSim::on_subscribe_failure;
        response.context = this;
        const int rc = MQTTAsync_subscribeMany(
            client_, static_cast<int>(topics.size()), topics.data(), qos.data(), &response);
        if (rc != MQTTASYNC_SUCCESS) {
            log_line("ERROR", "MQTT", "subscribe failed rc=%d", rc);
            return false;
        }
        return true;
    }

    void publish_due() {
        const std::int64_t now = now_ns();
        for (auto& topic : down_) {
            if (now < topic.next_ns) {
                continue;
            }
            if (!publish_one(topic)) {
                if (!connected_.load(std::memory_order_acquire)) {
                    return;
                }
                topic.next_ns = now + topic.period_ns;
                continue;
            }
            topic.next_ns += topic.period_ns;
            if (topic.next_ns <= now) {
                topic.next_ns = now + topic.period_ns;
            }
        }
    }

    bool publish_one(DownTopic& topic) {
        if (!connected_) {
            return false;
        }
        const auto payload = make_down(topic.id, topic.seq);
        const auto encoded = rm::proto::encode(payload);
        if (encoded.bytes.empty()) {
            std::lock_guard<std::mutex> lock{stats_mutex_};
            ++stats_.pub_errors;
            return false;
        }

        auto& buffer = topic.buffers[topic.buffer_index];
        buffer.assign(encoded.bytes.begin(), encoded.bytes.end());
        topic.buffer_index = (topic.buffer_index + 1) % topic.buffers.size();

        MQTTAsync_message message = MQTTAsync_message_initializer;
        message.payload = buffer.data();
        message.payloadlen = static_cast<int>(buffer.size());
        message.qos = topic.qos;
        message.retained = 0;

        const int rc = MQTTAsync_sendMessage(client_, topic.name.c_str(), &message, nullptr);
        if (rc != MQTTASYNC_SUCCESS) {
            {
                std::lock_guard<std::mutex> lock{stats_mutex_};
                ++stats_.pub_errors;
            }
            if (rc == MQTTASYNC_DISCONNECTED) {
                connected_ = false;
            }
            return false;
        }
        {
            std::lock_guard<std::mutex> lock{stats_mutex_};
            ++stats_.down_tx;
        }
        ++topic.seq;
        return true;
    }

    void handle_message(char* topic, int topic_len, MQTTAsync_message* message) {
        const std::size_t length =
            topic_len > 0 ? static_cast<std::size_t>(topic_len) : std::strlen(topic);
        const std::string_view name{topic, length};
        const auto* definition = rm::proto::find(name);

        std::span<const std::uint8_t> bytes{};
        if (message->payloadlen > 0) {
            bytes = std::span<const std::uint8_t>{
                static_cast<const std::uint8_t*>(message->payload),
                static_cast<std::size_t>(message->payloadlen)};
        }

        bool first = false;
        {
            std::lock_guard<std::mutex> lock{stats_mutex_};
            if (definition == nullptr || definition->direction != rm::proto::Direction::Up
                || definition->id == 1) {
                ++stats_.up_unexpected;
            } else {
                bool valid = false;
                const auto decoded = rm::proto::decode(definition->id, bytes);
                if (!decoded) {
                    ++stats_.up_bad;
                } else if (definition->id == 2) {
                    const auto* control = std::get_if<rmmsg::CustomControl>(&*decoded);
                    if (control == nullptr || control->data().size() > 60) {
                        ++stats_.up_bad;
                    } else {
                        valid = true;
                    }
                } else {
                    valid = true;
                }
                if (valid) {
                    ++stats_.up_rx;
                    ++stats_.up_by_id[definition->id];
                    if (!stats_.up_seen[definition->id]) {
                        stats_.up_seen[definition->id] = true;
                        first = true;
                    }
                }
            }
        }

        if (first) {
            log_line(
                "INFO", "MQTT", "rx topic=%.*s bytes=%d", static_cast<int>(name.size()),
                name.data(), message->payloadlen);
        }

        MQTTAsync_freeMessage(&message);
        MQTTAsync_free(topic);
    }

    bool check_rates() {
        std::uint64_t samples = 0;
        {
            std::lock_guard<std::mutex> lock{stats_mutex_};
            samples = stats_.up_by_id[2];
        }
        if (samples < 2) {
            log_line("ERROR", "MQTT", "custom_control rate: too few samples");
            return false;
        }
        const std::int64_t base_ns = first_connect_ns_.load(std::memory_order_acquire) != 0
                                       ? first_connect_ns_.load(std::memory_order_acquire)
                                       : run_start_ns_;
        const std::int64_t elapsed_ns =
            run_end_ns_ > base_ns ? (run_end_ns_ - base_ns) : seconds_to_ns(options_.duration_s);
        const double seconds = std::max(0.1, static_cast<double>(elapsed_ns) / 1'000'000'000.0);
        const double hz = static_cast<double>(samples) / seconds;
        if (hz < 67.5 || hz > 82.5) {
            log_line("ERROR", "MQTT", "custom_control_hz=%.1f expected=75", hz);
            return false;
        }
        log_line("INFO", "MQTT", "custom_control_hz=%.1f", hz);
        return true;
    }

    std::int64_t
        compute_wait_ns(std::int64_t now, std::int64_t end, std::int64_t next_stats) const {
        std::int64_t deadline = 0;
        const auto consider = [&deadline](std::int64_t value) {
            if (value != 0 && (deadline == 0 || value < deadline)) {
                deadline = value;
            }
        };
        consider(end);
        consider(next_stats);
        for (const auto& topic : down_) {
            consider(topic.next_ns);
        }
        if (deadline == 0) {
            return 10'000'000;
        }
        return std::max<std::int64_t>(0, deadline - now);
    }

    void print_stats() {
        std::uint64_t down_tx = 0;
        std::uint64_t up_rx = 0;
        std::uint64_t up_bad = 0;
        std::uint64_t reconnects = 0;
        {
            std::lock_guard<std::mutex> lock{stats_mutex_};
            down_tx = stats_.down_tx;
            up_rx = stats_.up_rx;
            up_bad = stats_.up_bad;
            reconnects = stats_.reconnects;
        }
        log_line(
            "INFO", "MQTT", "down_tx=%llu up_rx=%llu up_bad=%llu reconnects=%llu",
            static_cast<unsigned long long>(down_tx), static_cast<unsigned long long>(up_rx),
            static_cast<unsigned long long>(up_bad), static_cast<unsigned long long>(reconnects));
    }

    void print_summary() {
        std::uint64_t down_tx = 0;
        std::uint64_t up_rx = 0;
        std::uint64_t up_bad = 0;
        std::uint64_t up_unexpected = 0;
        std::uint64_t connect_failures = 0;
        std::uint64_t reconnects = 0;
        std::uint64_t pub_errors = 0;
        {
            std::lock_guard<std::mutex> lock{stats_mutex_};
            down_tx = stats_.down_tx;
            up_rx = stats_.up_rx;
            up_bad = stats_.up_bad;
            up_unexpected = stats_.up_unexpected;
            connect_failures = stats_.connect_failures;
            reconnects = stats_.reconnects;
            pub_errors = stats_.pub_errors;
        }
        std::printf(
            "SUMMARY referee_sim down_tx=%llu up_rx=%llu up_bad=%llu up_unexpected=%llu "
            "connect_failures=%llu reconnects=%llu pub_errors=%llu\n",
            static_cast<unsigned long long>(down_tx), static_cast<unsigned long long>(up_rx),
            static_cast<unsigned long long>(up_bad), static_cast<unsigned long long>(up_unexpected),
            static_cast<unsigned long long>(connect_failures),
            static_cast<unsigned long long>(reconnects),
            static_cast<unsigned long long>(pub_errors));
        std::fflush(stdout);
    }

    Options options_;
    MQTTAsync client_ = nullptr;
    std::vector<DownTopic> down_;
    std::vector<std::string> up_names_;
    std::atomic<bool> connected_{false};
    std::atomic<bool> subscribed_{false};
    std::atomic<bool> connect_in_progress_{false};
    std::atomic<bool> disconnect_done_{false};
    std::atomic<std::int64_t> first_connect_ns_{0};
    std::int64_t run_start_ns_ = 0;
    std::int64_t run_end_ns_ = 0;
    std::int64_t last_connect_attempt_ns_ = 0;
    mutable std::mutex stats_mutex_;
    Stats stats_;
};

} // namespace

int main(int argc, char** argv) {
    Options options;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        const auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", name);
                std::exit(2);
            }
            return argv[++i];
        };

        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--broker") {
            options.broker = next("--broker");
        } else if (arg == "--client-id") {
            options.client_id = next("--client-id");
        } else if (arg == "--duration") {
            if (!parse_double(next("--duration"), options.duration_s) || options.duration_s < 0.0
                || options.duration_s > 86400.0) {
                std::fprintf(stderr, "invalid --duration\n");
                return 2;
            }
        } else if (arg == "--stats-hz") {
            if (!parse_unsigned(next("--stats-hz"), options.stats_hz) || options.stats_hz > 100) {
                std::fprintf(stderr, "invalid --stats-hz (0..100)\n");
                return 2;
            }
        } else if (arg == "--check-rates") {
            options.check_rates = true;
        } else {
            std::fprintf(stderr, "unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    if (options.broker.empty() || options.client_id.empty()) {
        std::fprintf(stderr, "broker/client-id must not be empty\n");
        return 2;
    }
    if (options.check_rates && options.duration_s <= 0.0) {
        std::fprintf(stderr, "--check-rates requires --duration > 0\n");
        return 2;
    }

    g_start_ns = now_ns();
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);

    std::vector<DownTopic> down;
    std::vector<std::string> up_names;
    for (const auto& definition : rm::proto::topics()) {
        if (definition.direction == rm::proto::Direction::Down) {
            down.push_back(DownTopic{
                std::string{definition.name}, definition.id, definition.qos,
                period_for(definition.id), g_start_ns, 0});
        } else if (definition.id != 1) {
            up_names.emplace_back(definition.name);
        }
    }
    if (down.size() != 23 || up_names.size() != 8) {
        std::fprintf(
            stderr, "unexpected topic table: down=%zu up=%zu\n", down.size(), up_names.size());
        return 2;
    }

    MQTTAsync client = nullptr;
    const int create_rc = MQTTAsync_create(
        &client, options.broker.c_str(), options.client_id.c_str(), MQTTCLIENT_PERSISTENCE_NONE,
        nullptr);
    if (create_rc != MQTTASYNC_SUCCESS) {
        std::fprintf(stderr, "MQTTAsync_create failed rc=%d\n", create_rc);
        return 2;
    }

    log_line(
        "INFO", "MQTT", "start broker=%s client_id=%s down_topics=%zu up_topics=%zu",
        options.broker.c_str(), options.client_id.c_str(), down.size(), up_names.size());

    RefereeSim sim{options, client, std::move(down), std::move(up_names)};
    const int callback_rc = MQTTAsync_setCallbacks(
        client, &sim, &RefereeSim::on_connection_lost, &RefereeSim::on_message, nullptr);
    if (callback_rc != MQTTASYNC_SUCCESS) {
        std::fprintf(stderr, "MQTTAsync_setCallbacks failed rc=%d\n", callback_rc);
        MQTTAsync_destroy(&client);
        return 2;
    }

    sim.run();
    sim.disconnect_and_wait();
    MQTTAsync_destroy(&client);
    return sim.finish_report();
}
