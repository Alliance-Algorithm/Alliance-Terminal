#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <signal.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/error.hpp"
#include "core/log.hpp"
#include "core/record_sink.hpp"
#include "ipc/ipc_client.hpp"
#include "mqtt/mqtt_client.hpp"
#include "mqtt/upstream_queue.hpp"
#include "rm/terminal.pb.h"
#include "rm_proto/topics.hpp"
#include "uilink/ui_server.hpp"
#include "video/protocol.hpp"

#ifndef TERMINAL_NODE_VERSION
# define TERMINAL_NODE_VERSION "1.0.0"
#endif

namespace terminal::node {

using core::kLogConfig;
using core::kLogIpc;
using core::kLogMqtt;
using core::kLogNode;
using core::kLogRec;
using core::kLogUds;
using core::kLogUi;
using core::kLogVideo;
using core::log_debug;
using core::log_error;
using core::log_info;
using core::log_warn;
using core::NodeConfig;
using core::record_mode_name;
using core::RecordMode;

inline constexpr std::string_view kNodeVersion{TERMINAL_NODE_VERSION};
inline constexpr std::string_view kProtocolRev{"2027-V1.0.0"};
inline constexpr std::uint32_t kCustomControlTopicId = rm::proto::kCustomControlTopicId;
inline constexpr std::uint32_t kGameStatusTopicId = rm::proto::kFirstDownlinkTopicId;
inline constexpr std::uint32_t kCustomByteBlockTopicId = rm::proto::kCustomByteBlockTopicId;

inline constexpr std::string_view ipc_state_name(ipc::IpClient::State state) {
    switch (state) {
    case ipc::IpClient::State::Disconnected: return "disconnected";
    case ipc::IpClient::State::Handshaking: return "handshaking";
    case ipc::IpClient::State::Active: return "active";
    case ipc::IpClient::State::Fatal: return "fatal";
    }
    return "unknown";
}

// 通信守护进程核心：IPC ↔ MQTT ↔ UI 展示/控制 + 配置热更新 + M2 录制/图传扩展钩子。
class Node final
    : public mqtt::DownlinkSink
    , public ui::CommandSink {
public:
    using VideoPortCallback = std::function<bool(std::uint32_t)>;
    using VideoHealthCallback = std::function<video::VideoHealthStats()>;

    Node(
        NodeConfig config, int duration_s, std::string home_dir = {},
        core::RecordSink* record_sink = nullptr, VideoPortCallback video_port_cb = {},
        VideoHealthCallback video_health_cb = {});
    ~Node() override;

    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;
    Node(Node&&) = delete;
    Node& operator=(Node&&) = delete;

    void on_mqtt_message(
        std::uint32_t topic_id, std::span<const std::byte> payload,
        std::int64_t t_recv_ns) override;

    ui::CommandReply on_publish(
        std::uint32_t channel, std::span<const std::byte> payload, std::int64_t now_ns) override;
    ui::CommandReply on_start_record(std::int64_t now_ns) override;
    ui::CommandReply on_stop_record(std::int64_t now_ns) override;
    ui::CommandReply on_update_config(const ui::ConfigPatch& patch, std::int64_t now_ns) override;

    int run();

private:
    static mqtt::TopicNames build_topic_names();
    static std::vector<mqtt::Subscription> build_subscriptions();
    static ipc::Config make_ipc_config(const NodeConfig& config);
    static mqtt::ClientConfig make_mqtt_config(const NodeConfig& config);
    static ui::ServerConfig make_ui_config(const NodeConfig& config);
    static ui::ConfigSnapshot make_config_snapshot(const NodeConfig& config);

    void handle_ipc_ups();
    void handle_upstream(std::int64_t now_ns);
    void handle_states(std::int64_t now_ns);
    void update_ui_record_state(const core::RecordSnapshot& snapshot);
    void update_ui_health(std::int64_t now_ns, bool force);
    void record_latency(std::int64_t t_src_ns, std::int64_t t_done_ns);
    [[nodiscard]] std::uint32_t latency_percentile_us(double percentile) const;
    void sync_ipc_fd();
    void log_summary(std::int64_t now_ns);

    NodeConfig config_;
    std::string home_dir_;
    mqtt::TopicNames topic_names_;
    std::vector<mqtt::Subscription> subscriptions_;
    VideoPortCallback video_port_cb_;
    VideoHealthCallback video_health_cb_;

    core::NullRecordSink default_record_sink_;
    core::RecordSink* record_sink_{&default_record_sink_};
    ipc::IpClient ipc_;
    ui::UiServer ui_;
    mqtt::UpstreamQueue upstream_;

    int duration_s_{0};
    int epoll_fd_{-1};
    int signalfd_{-1};
    int ipc_fd_{-1};
    bool stop_{false};
    ipc::IpClient::State last_ipc_state_{ipc::IpClient::State::Disconnected};
    bool last_mqtt_connected_{false};
    core::RecordState last_record_state_{core::RecordState::Inactive};
    core::RecordErrorCode last_record_error_{core::RecordErrorCode::None};
    bool last_disk_warning_{false};
    std::string last_session_dir_;
    std::int64_t last_summary_ns_{0};
    std::int64_t next_health_ns_{0};
    std::int64_t max_publish_block_ns_{0};

    static constexpr std::size_t kLatencySamples = 1024;
    std::array<std::uint32_t, kLatencySamples> latency_us_{};
    std::size_t latency_count_{0};
    std::size_t latency_pos_{0};

    std::atomic<std::uint64_t> up_published_{0};
    std::atomic<std::uint64_t> up_publish_failures_{0};
    std::atomic<std::uint64_t> down_messages_{0};
    std::atomic<std::uint64_t> ui_commands_sent_{0};
    std::atomic<std::uint64_t> ui_command_failures_{0};
    std::atomic<std::int32_t> latest_game_stage_{-1};
    std::atomic<std::uint64_t> game_stage_seq_{0};
    std::uint64_t handled_game_stage_seq_{0};

    // 声明顺序决定析构顺序：mqtt_ 必须位于最后一个成员以最先析构，
    // 防止 Paho 回调线程触碰已销毁的 down_messages_/record_sink_/ipc_/ui_。
    mqtt::MqttClient mqtt_;
};

inline Node::Node(
    NodeConfig config, int duration_s, std::string home_dir, core::RecordSink* record_sink,
    VideoPortCallback video_port_cb, VideoHealthCallback video_health_cb)
    : config_{std::move(config)}
    , home_dir_{home_dir.empty() ? core::default_paths().home : std::move(home_dir)}
    , topic_names_{build_topic_names()}
    , subscriptions_{build_subscriptions()}
    , video_port_cb_{std::move(video_port_cb)}
    , video_health_cb_{std::move(video_health_cb)}
    , default_record_sink_{}
    , record_sink_{record_sink != nullptr ? record_sink : &default_record_sink_}
    , ipc_{make_ipc_config(config_)}
    , ui_{make_ui_config(config_)}
    , upstream_{}
    , duration_s_{duration_s}
    , mqtt_{make_mqtt_config(config_), topic_names_, subscriptions_, *this} {
    ui_.set_command_sink(this);
}

inline Node::~Node() {
    ui_.close();
    if (signalfd_ >= 0) {
        ::close(signalfd_);
        signalfd_ = -1;
    }
    if (epoll_fd_ >= 0) {
        ::close(epoll_fd_);
        epoll_fd_ = -1;
    }
}

inline mqtt::TopicNames Node::build_topic_names() {
    mqtt::TopicNames names{};
    for (const auto& topic : rm::proto::topics()) {
        names[topic.id] = std::string{topic.name};
    }
    return names;
}

inline std::vector<mqtt::Subscription> Node::build_subscriptions() {
    std::vector<mqtt::Subscription> subscriptions;
    for (const auto& topic : rm::proto::topics()) {
        if (topic.direction == rm::proto::Direction::Down) {
            subscriptions.push_back(mqtt::Subscription{topic.id, topic.qos});
        }
    }
    return subscriptions;
}

inline ipc::Config Node::make_ipc_config(const NodeConfig& config) {
    ipc::Config out{};
    out.socket_path = config.ipc.socket_path;
    out.client_version = "terminal-node/" + std::string{kNodeVersion};
    out.allowed_peer_uid = config.ipc.allowed_peer_uid;
    out.down_hz = static_cast<std::uint32_t>(config.ipc.down_hz);
    out.health_timeout_ns = static_cast<std::int64_t>(config.ipc.health_timeout_ms) * 1'000'000;
    return out;
}

inline mqtt::ClientConfig Node::make_mqtt_config(const NodeConfig& config) {
    mqtt::ClientConfig out{};
    out.broker = config.mqtt.broker;
    out.client_id = config.mqtt.client_id;
    out.keep_alive_s = config.mqtt.keep_alive_s;
    out.connect_timeout_s = config.mqtt.connect_timeout_s;
    out.max_buffered_messages = config.mqtt.max_buffered_messages;
    return out;
}

inline ui::ConfigSnapshot Node::make_config_snapshot(const NodeConfig& config) {
    ui::ConfigSnapshot out{};
    out.mqtt_broker = config.mqtt.broker;
    out.client_id = config.mqtt.client_id;
    out.video_udp_port = config.video.udp_port;
    out.ipc_socket_path = config.ipc.socket_path;
    return out;
}

inline ui::ServerConfig Node::make_ui_config(const NodeConfig& config) {
    ui::ServerConfig out{};
    out.socket_path = config.ui.socket_path;
    out.protocol_rev = std::string{kProtocolRev};
    out.config_state = make_config_snapshot(config);
    out.allowed_peer_uid = config.ui.allowed_peer_uid;
    out.health_hz = config.ui.health_hz;
    out.record_control = config.record.mode != RecordMode::Off;
    out.channels.reserve(rm::proto::kTopicCount);
    for (const auto& topic : rm::proto::topics()) {
        out.channels.push_back(ui::ChannelInfo{
            topic.id, std::string{topic.name}, topic.qos, topic.source == rm::proto::Source::Ui,
            topic.direction == rm::proto::Direction::Down});
    }
    return out;
}

inline void Node::on_mqtt_message(
    std::uint32_t topic_id, std::span<const std::byte> payload, std::int64_t t_recv_ns) {
    ++down_messages_;
    record_sink_->on_down(topic_id, t_recv_ns, payload);
    if (topic_id == kGameStatusTopicId && !payload.empty() && payload.size() <= 4096) {
        rm::terminal::GameStatus status;
        if (status.ParseFromArray(payload.data(), static_cast<int>(payload.size()))
            && status.has_current_stage()) {
            latest_game_stage_.store(
                static_cast<std::int32_t>(status.current_stage()), std::memory_order_release);
            game_stage_seq_.fetch_add(1, std::memory_order_acq_rel);
        }
    }
    if (topic_id == kCustomByteBlockTopicId) {
        (void)ipc_.queue_down(payload, t_recv_ns);
    }
    ui_.publish_downlink(topic_id, payload, t_recv_ns);
}

inline void Node::handle_ipc_ups() {
    ipc::UpFrame up;
    while (ipc_.try_take_up(up)) {
        const auto payload = std::span<const std::byte>{up.payload.data(), up.size};
        const auto t_begin_ns = core::now_ns();
        const bool published = mqtt_.publish(kCustomControlTopicId, payload, 0);
        const auto t_done_ns = core::now_ns();
        max_publish_block_ns_ = std::max(max_publish_block_ns_, t_done_ns - t_begin_ns);
        if (!published) {
            ++up_publish_failures_;
            continue;
        }
        ++up_published_;
        const auto t_mono_ns = up.t_src_ns != 0 ? up.t_src_ns : up.t_recv_ns;
        if (up.t_src_ns != 0) {
            record_latency(up.t_src_ns, t_done_ns);
        }
        record_sink_->on_up(kCustomControlTopicId, t_mono_ns, payload);
    }
}

inline void Node::handle_upstream(std::int64_t /*now_ns*/) {
    upstream_.set_connected(mqtt_.connected());
    mqtt::Command command;
    for (;;) {
        const auto t_take_ns = core::now_ns();
        if (!upstream_.try_take(command, t_take_ns)) {
            break;
        }
        const auto payload = std::span<const std::byte>{command.payload.data(), command.size};
        const auto t_begin_ns = core::now_ns();
        const bool published = mqtt_.publish(command.topic_id, payload, 1);
        const auto t_done_ns = core::now_ns();
        max_publish_block_ns_ = std::max(max_publish_block_ns_, t_done_ns - t_begin_ns);
        if (!published) {
            ++ui_command_failures_;
            continue;
        }
        ++ui_commands_sent_;
        record_sink_->on_up(command.topic_id, t_take_ns, payload);
    }
}

inline void Node::record_latency(std::int64_t t_src_ns, std::int64_t t_done_ns) {
    if (t_src_ns <= 0 || t_done_ns < t_src_ns) {
        return;
    }
    const auto delta_ns = t_done_ns - t_src_ns;
    if (delta_ns > 60'000'000'000LL) {
        return;
    }
    const auto micros = static_cast<std::uint64_t>(delta_ns / 1'000);
    latency_us_[latency_pos_] = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(micros, std::numeric_limits<std::uint32_t>::max()));
    latency_pos_ = (latency_pos_ + 1) % kLatencySamples;
    latency_count_ = std::min(kLatencySamples, latency_count_ + 1);
}

inline std::uint32_t Node::latency_percentile_us(double percentile) const {
    if (latency_count_ == 0) {
        return 0;
    }
    std::array<std::uint32_t, kLatencySamples> sorted{};
    std::copy_n(latency_us_.begin(), latency_count_, sorted.begin());
    const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(latency_count_);
    std::sort(sorted.begin(), middle);
    const auto clamped = std::clamp(percentile, 0.0, 1.0);
    const auto index = static_cast<std::size_t>(clamped * static_cast<double>(latency_count_ - 1));
    return sorted[index];
}

inline void Node::handle_states(std::int64_t now_ns) {
    const bool mqtt_connected = mqtt_.connected();
    if (mqtt_connected != last_mqtt_connected_) {
        if (mqtt_connected) {
            log_info(
                kLogMqtt, "connected broker={} client_id={}", config_.mqtt.broker,
                config_.mqtt.client_id);
            record_sink_->on_marker(core::RecordMarker::MqttConnected, now_ns);
        } else {
            log_warn(kLogMqtt, "disconnected retry=1");
            record_sink_->on_marker(core::RecordMarker::MqttDisconnected, now_ns);
        }
        upstream_.set_connected(mqtt_connected);
        last_mqtt_connected_ = mqtt_connected;
    }

    const auto ipc_state = ipc_.state();
    if (ipc_state != last_ipc_state_) {
        const bool was_active = last_ipc_state_ == ipc::IpClient::State::Active;
        const bool now_active = ipc_state == ipc::IpClient::State::Active;
        if (now_active) {
            log_info(
                kLogUds, "active peer_uid={} protocol={}", ipc_.peer_uid(), ipc_.protocol_rev());
            if (!ipc_.protocol_rev().empty()) {
                ui_.set_protocol_rev(ipc_.protocol_rev());
            }
            record_sink_->on_marker(core::RecordMarker::IpcConnected, now_ns);
        } else if (ipc_state == ipc::IpClient::State::Fatal) {
            const auto err = ipc_.stats().last_error;
            log_error(
                kLogUds, "fatal reason={} context={}", core::error_code_name(err.code),
                err.context);
            if (was_active) {
                record_sink_->on_marker(core::RecordMarker::IpcDisconnected, now_ns);
            }
        } else if (was_active) {
            log_warn(
                kLogUds, "disconnected reason={}",
                core::error_code_name(ipc_.stats().last_error.code));
            record_sink_->on_marker(core::RecordMarker::IpcDisconnected, now_ns);
        }
        last_ipc_state_ = ipc_state;
    }

    const auto stage_seq = game_stage_seq_.load(std::memory_order_acquire);
    if (stage_seq != handled_game_stage_seq_) {
        handled_game_stage_seq_ = stage_seq;
        const auto stage = latest_game_stage_.load(std::memory_order_acquire);
        if (stage >= 0) {
            record_sink_->on_game_stage(static_cast<std::uint32_t>(stage), now_ns);
        }
    }
    record_sink_->poll(now_ns);

    const auto snapshot = record_sink_->snapshot();
    const bool record_changed =
        snapshot.state != last_record_state_ || snapshot.error_code != last_record_error_
        || snapshot.disk_warning != last_disk_warning_ || snapshot.session_dir != last_session_dir_;
    if (record_changed) {
        last_record_state_ = snapshot.state;
        last_record_error_ = snapshot.error_code;
        last_disk_warning_ = snapshot.disk_warning;
        last_session_dir_ = snapshot.session_dir;
        update_ui_record_state(snapshot);
    }
}

inline void Node::update_ui_record_state(const core::RecordSnapshot& snapshot) {
    ::terminal::ui::UiRecordState state;
    state.set_active(
        snapshot.state == core::RecordState::Active || snapshot.state == core::RecordState::Starting
        || snapshot.state == core::RecordState::Stopping);
    state.set_session_dir(snapshot.session_dir);
    state.set_error(static_cast<std::uint32_t>(snapshot.error_code));
    state.set_disk_warning(snapshot.disk_warning);
    ui_.set_record_state(state);
}

inline void Node::update_ui_health(std::int64_t now_ns, bool force) {
    const auto interval_ns =
        std::max<std::int64_t>(1, 1'000'000'000 / std::max(1, config_.ui.health_hz));
    if (!force && now_ns < next_health_ns_) {
        return;
    }
    next_health_ns_ = now_ns + interval_ns;

    const auto ipc_stats = ipc_.stats();
    const auto mqtt_stats = mqtt_.stats();
    const auto rec_stats = record_sink_->stats();
    const auto upstream_stats = upstream_.stats();
    const auto ui_stats = ui_.stats();

    const std::uint64_t record_dropped =
        rec_stats.up_dropped + rec_stats.down_dropped + rec_stats.record_dropped;
    const std::uint64_t dropped_total =
        ipc_stats.up_overwritten + ipc_stats.tx_down_dropped + ipc_stats.tx_down_rejected
        + ipc_stats.tx_down_queue_overflow + ipc_stats.tx_down_cleared + up_publish_failures_.load()
        + ui_command_failures_.load() + upstream_stats.dropped_full + upstream_stats.dropped_rate
        + upstream_stats.dropped_disconnected + upstream_stats.cleared + upstream_stats.invalid
        + ui_stats.tx_dropped + ui_stats.oversize + record_dropped;

    ::terminal::ui::UiHealth health;
    health.set_ipc_connected(ipc_stats.state == ipc::IpClient::State::Active);
    health.set_mqtt_connected(mqtt_stats.connected);
    health.set_ui_queue_depth(static_cast<std::uint32_t>(ui_.queue_depth()));
    health.set_dropped_total(dropped_total);
    health.set_mqtt_blocked_ms(static_cast<std::uint32_t>(
        std::min<std::int64_t>(max_publish_block_ns_ / 1'000'000, 4'000'000'000LL)));
    health.set_latency_p50_us(latency_percentile_us(0.50));
    health.set_latency_p99_us(latency_percentile_us(0.99));
    const auto last_data_ns = ui_.last_data_ns();
    const auto age_ns = last_data_ns > 0 ? std::max<std::int64_t>(0, now_ns - last_data_ns) : 0;
    health.set_last_data_age_ms(static_cast<std::uint64_t>(age_ns / 1'000'000));
    health.set_client_id(config_.mqtt.client_id);
    health.set_mqtt_reconnects(static_cast<std::uint32_t>(
        std::min<std::uint64_t>(mqtt_stats.reconnects, std::numeric_limits<std::uint32_t>::max())));
    health.set_ipc_rx_gaps(ipc_stats.rx_gaps);
    health.set_ipc_reconnects(static_cast<std::uint32_t>(
        std::min<std::uint64_t>(ipc_stats.reconnects, std::numeric_limits<std::uint32_t>::max())));
    health.set_record_queue_depth(static_cast<std::uint32_t>(
        std::min<std::size_t>(rec_stats.queue_depth, std::numeric_limits<std::uint32_t>::max())));
    health.set_record_dropped(record_dropped);
    health.set_ui_tx_dropped(ui_stats.tx_dropped);

    const auto video_stats = video_health_cb_ ? video_health_cb_() : video::VideoHealthStats{};
    health.set_video_fps_x10(video_stats.fps_x10);
    health.set_video_bitrate_kbps(video_stats.bitrate_kbps);
    health.set_video_frames_dropped(video_stats.frames_dropped);
    health.set_video_latency_p50_us(video_stats.latency_p50_us);
    health.set_video_latency_p99_us(video_stats.latency_p99_us);
    health.set_disk_free_mib(rec_stats.disk_free_mib);
    health.set_disk_warn(rec_stats.disk_warn);
    health.set_disk_stopped(rec_stats.disk_stopped);

    ui_.set_health(health);
    max_publish_block_ns_ = 0;
}

inline ui::CommandReply Node::on_publish(
    std::uint32_t channel, std::span<const std::byte> payload, std::int64_t now_ns) {
    if (mqtt_.busy()) {
        return ui::reply(ui::CommandResult::Busy);
    }
    if (channel < ui::kFirstCommandChannel || channel > ui::kLastCommandChannel) {
        return ui::reply(ui::CommandResult::NotSendable);
    }
    if (payload.empty() || payload.size() > mqtt::kMaxCommandPayloadBytes) {
        return ui::reply(ui::CommandResult::BadRequest);
    }

    upstream_.set_connected(mqtt_.connected());
    if (!mqtt_.connected()) {
        return ui::reply(ui::CommandResult::MqttDown);
    }
    switch (upstream_.enqueue(channel, payload, now_ns)) {
    case mqtt::EnqueueStatus::Ok: return ui::reply(ui::CommandResult::Ok);
    case mqtt::EnqueueStatus::QueueFull: return ui::reply(ui::CommandResult::QueueFull);
    case mqtt::EnqueueStatus::RateLimited: return ui::reply(ui::CommandResult::RateLimited);
    case mqtt::EnqueueStatus::Disconnected: return ui::reply(ui::CommandResult::MqttDown);
    case mqtt::EnqueueStatus::Invalid: return ui::reply(ui::CommandResult::BadRequest);
    }
    return ui::reply(ui::CommandResult::Internal);
}

inline ui::CommandReply Node::on_start_record(std::int64_t now_ns) {
    if (config_.record.mode == RecordMode::Off) {
        return ui::reply(ui::CommandResult::RecordError);
    }
    const auto stage_seq = game_stage_seq_.load(std::memory_order_acquire);
    if (stage_seq != handled_game_stage_seq_) {
        handled_game_stage_seq_ = stage_seq;
        const auto stage = latest_game_stage_.load(std::memory_order_acquire);
        if (stage >= 0) {
            record_sink_->on_game_stage(static_cast<std::uint32_t>(stage), now_ns);
        }
    }
    record_sink_->poll(now_ns);

    const auto snapshot = record_sink_->snapshot();
    if (snapshot.state == core::RecordState::Active
        || snapshot.state == core::RecordState::Starting) {
        return ui::reply(ui::CommandResult::Ok);
    }
    return record_sink_->start_manual(now_ns) ? ui::reply(ui::CommandResult::Ok)
                                              : ui::reply(ui::CommandResult::RecordError);
}

inline ui::CommandReply Node::on_stop_record(std::int64_t /*now_ns*/) {
    record_sink_->stop_manual();
    return ui::reply(ui::CommandResult::Ok);
}

inline ui::CommandReply Node::on_update_config(const ui::ConfigPatch& patch, std::int64_t now_ns) {
    if (patch.empty()) {
        return ui::reply(ui::CommandResult::BadRequest);
    }

    NodeConfig next = config_;
    if (patch.mqtt_broker.has_value()) {
        next.mqtt.broker = *patch.mqtt_broker;
    }
    if (patch.client_id.has_value()) {
        next.mqtt.client_id = *patch.client_id;
    }
    if (patch.video_udp_port.has_value()) {
        next.video.udp_port = *patch.video_udp_port;
    }
    if (patch.ipc_socket_path.has_value()) {
        next.ipc.socket_path = core::expand_home(*patch.ipc_socket_path, home_dir_);
    }

    std::string detail;
    if (!core::validate_config(next, &detail)) {
        log_warn(kLogConfig, "hot update rejected reason={}", detail);
        return ui::reply(ui::CommandResult::InvalidConfig);
    }

    const bool broker_changed = next.mqtt.broker != config_.mqtt.broker;
    const bool client_id_changed = next.mqtt.client_id != config_.mqtt.client_id;
    const bool mqtt_changed = broker_changed || client_id_changed;
    const bool ipc_changed = next.ipc.socket_path != config_.ipc.socket_path;
    const bool video_port_changed = next.video.udp_port != config_.video.udp_port;
    if (!mqtt_changed && !ipc_changed && !video_port_changed) {
        return ui::reply(ui::CommandResult::Ok);
    }

    if (mqtt_changed && mqtt_.busy()) {
        log_warn(kLogConfig, "hot update busy reason=mqtt_retiring");
        return ui::reply(ui::CommandResult::Busy);
    }
    if (config_.config_file.empty()) {
        log_error(kLogConfig, "hot update failed reason=config_file_empty");
        return ui::reply(ui::CommandResult::Internal);
    }

    auto backup = core::snapshot_text_file(config_.config_file);
    if (!backup) {
        log_error(
            kLogConfig, "config snapshot failed path={} reason={}", config_.config_file,
            core::error_code_name(backup.error().code));
        return ui::reply(ui::CommandResult::Internal);
    }

    auto saved = core::save_config_atomic(config_.config_file, next, &detail);
    if (!saved) {
        log_error(
            kLogConfig, "config save failed path={} reason={} detail={}", config_.config_file,
            core::error_code_name(saved.error().code), detail);
        return ui::reply(ui::CommandResult::Internal);
    }

    auto rollback_file = [&]() {
        auto restored = core::restore_text_file(config_.config_file, *backup);
        if (!restored) {
            log_error(
                kLogConfig, "config restore failed path={} reason={}", config_.config_file,
                core::error_code_name(restored.error().code));
        }
    };

    if (video_port_changed && video_port_cb_) {
        if (!video_port_cb_(next.video.udp_port)) {
            log_error(kLogVideo, "video port rebind failed port={}", next.video.udp_port);
            rollback_file();
            return ui::reply(ui::CommandResult::Internal);
        }
    }

    if (ipc_changed) {
        if (auto result = ipc_.reconfigure(next.ipc.socket_path, now_ns); !result) {
            log_error(
                kLogUds, "ipc reconfigure failed path={} reason={}", next.ipc.socket_path,
                core::error_code_name(result.error().code));
            if (video_port_changed && video_port_cb_ && !video_port_cb_(config_.video.udp_port)) {
                log_error(kLogVideo, "video port rollback failed port={}", config_.video.udp_port);
            }
            rollback_file();
            return ui::reply(ui::CommandResult::Internal);
        }
        sync_ipc_fd();
    }

    if (mqtt_changed) {
        if (auto result = mqtt_.reconfigure(next.mqtt.broker, next.mqtt.client_id, now_ns);
            !result) {
            log_error(
                kLogMqtt, "mqtt reconfigure failed reason={}",
                core::error_code_name(result.error().code));
            if (ipc_changed) {
                if (auto rb = ipc_.reconfigure(config_.ipc.socket_path, now_ns); !rb) {
                    log_error(
                        kLogUds, "ipc rollback failed path={} reason={}", config_.ipc.socket_path,
                        core::error_code_name(rb.error().code));
                }
                sync_ipc_fd();
            }
            if (video_port_changed && video_port_cb_ && !video_port_cb_(config_.video.udp_port)) {
                log_error(kLogVideo, "video port rollback failed port={}", config_.video.udp_port);
            }
            rollback_file();
            return ui::reply(
                result.error().code == core::ErrorCode::WouldBlock ? ui::CommandResult::Busy
                                                                   : ui::CommandResult::Internal);
        }
        upstream_.set_connected(false);
    }

    config_ = std::move(next);

    // 关键约束：修改配置与 ClientID 绝不中断正在进行的录制，仅写入 Marker。
    if (client_id_changed) {
        record_sink_->set_client_id(config_.mqtt.client_id);
        const auto payload = std::span<const std::byte>{
            reinterpret_cast<const std::byte*>(config_.mqtt.client_id.data()),
            config_.mqtt.client_id.size()};
        record_sink_->on_marker(core::RecordMarker::ClientIdChanged, now_ns, payload);
    }
    record_sink_->on_marker(core::RecordMarker::ConfigUpdated, now_ns);

    ui_.set_config_state(make_config_snapshot(config_));
    next_health_ns_ = 0;

    log_info(
        kLogConfig, "hot update applied broker={} client_id={} video_port={} ipc_socket={}",
        config_.mqtt.broker, config_.mqtt.client_id, config_.video.udp_port,
        config_.ipc.socket_path);
    return ui::reply(ui::CommandResult::Ok);
}

inline void Node::sync_ipc_fd() {
    const int fd = ipc_.fd();
    if (fd == ipc_fd_) {
        return;
    }
    if (ipc_fd_ >= 0 && epoll_fd_ >= 0) {
        (void)::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, ipc_fd_, nullptr);
        ipc_fd_ = -1;
    }
    if (fd >= 0 && epoll_fd_ >= 0) {
        epoll_event event{};
        event.events = EPOLLIN;
        event.data.fd = fd;
        if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &event) != 0) {
            log_warn(kLogIpc, "epoll add failed errno={}", errno);
        } else {
            ipc_fd_ = fd;
        }
    }
}

inline void Node::log_summary(std::int64_t now_ns) {
    const auto ipc_stats = ipc_.stats();
    const auto mqtt_stats = mqtt_.stats();
    const auto rec_stats = record_sink_->stats();
    log_info(
        kLogIpc,
        "state={} rx_up={} tx_down={} gaps={} up_tx={} up_fail={} down_rx={} rec_up={} "
        "rec_down={} rec_drop={} queue={}",
        ipc_state_name(ipc_stats.state), ipc_stats.rx_up_frames, ipc_stats.tx_down_frames,
        ipc_stats.rx_gaps, up_published_.load(), up_publish_failures_.load(), down_messages_.load(),
        rec_stats.up_records, rec_stats.down_records,
        rec_stats.up_dropped + rec_stats.down_dropped + rec_stats.record_dropped,
        rec_stats.queue_depth);
    log_info(
        kLogMqtt, "state={} connects={} reconnects={} fail={} messages={} publishes={} pub_fail={}",
        mqtt_.connected() ? "connected" : "disconnected", mqtt_stats.connects,
        mqtt_stats.reconnects, mqtt_stats.connect_failures, mqtt_stats.messages,
        mqtt_stats.publishes, mqtt_stats.publish_failures);
    const auto ui_stats = ui_.stats();
    const auto upstream_stats = upstream_.stats();
    log_info(
        kLogUi, "client_id={} ui_tx={} ui_drop={} cmds={} cmd_fail={} rejected={} depth={}",
        config_.mqtt.client_id, ui_stats.tx_data, ui_stats.tx_dropped, ui_commands_sent_.load(),
        ui_command_failures_.load(), ui_stats.rejected_connections, ui_.queue_depth());
    log_info(
        kLogMqtt, "ui_cmd enqueued={} sent={} depth={} dropped_full={} dropped_rate={}",
        upstream_stats.enqueued, upstream_stats.sent, upstream_stats.depth,
        upstream_stats.dropped_full, upstream_stats.dropped_rate);
    if (video_health_cb_) {
        const auto vs = video_health_cb_();
        log_info(
            kLogVideo,
            "udp_port={} fps_x10={} kbps={} pkts={} assembled={} dropped={} p50_us={} p99_us={} "
            "clients={}",
            vs.udp_port, vs.fps_x10, vs.bitrate_kbps, vs.packets_received, vs.frames_assembled,
            vs.frames_dropped, vs.latency_p50_us, vs.latency_p99_us, vs.active_clients);
    }
    last_summary_ns_ = now_ns;
}

inline int Node::run() {
    epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd_ < 0) {
        log_error(kLogNode, "fatal reason=epoll_create errno={}", errno);
        return 1;
    }

    sigset_t signal_mask{};
    ::sigemptyset(&signal_mask);
    ::sigaddset(&signal_mask, SIGINT);
    ::sigaddset(&signal_mask, SIGTERM);
    signalfd_ = ::signalfd(-1, &signal_mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (signalfd_ < 0) {
        log_error(kLogNode, "fatal reason=signalfd errno={}", errno);
        return 1;
    }
    epoll_event signal_event{};
    signal_event.events = EPOLLIN;
    signal_event.data.fd = signalfd_;
    if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, signalfd_, &signal_event) != 0) {
        log_error(kLogNode, "fatal reason=epoll_ctl errno={}", errno);
        return 1;
    }

    log_info(
        kLogNode,
        "start version={} socket={} broker={} client_id={} video_port={} record_root={} mode={}",
        kNodeVersion, config_.ipc.socket_path, config_.mqtt.broker, config_.mqtt.client_id,
        config_.video.udp_port, config_.record.session_root, record_mode_name(config_.record.mode));
    log_info(kLogIpc, "state={} socket={}", ipc_state_name(ipc_.state()), config_.ipc.socket_path);

    update_ui_record_state(record_sink_->snapshot());
    if (!ui_.open()) {
        log_warn(kLogUi, "ui link disabled path={}", config_.ui.socket_path);
    }

    const auto start_ns = core::now_ns();
    update_ui_health(start_ns, true);
    const auto deadline_ns = duration_s_ > 0
                               ? start_ns + static_cast<std::int64_t>(duration_s_) * 1'000'000'000
                               : std::numeric_limits<std::int64_t>::max();
    last_summary_ns_ = start_ns;
    last_ipc_state_ = ipc_.state();
    last_mqtt_connected_ = mqtt_.connected();
    int exit_code = 0;

    while (!stop_) {
        const auto now_ns = core::now_ns();
        ipc_.poll(now_ns);
        sync_ipc_fd();
        mqtt_.poll(now_ns);
        // 显式优先级：RMCS 上行 → UI 7 路指令 → UI 下行展示与健康度。
        handle_ipc_ups();
        handle_upstream(now_ns);
        handle_states(now_ns);
        ui_.poll(now_ns);
        update_ui_health(now_ns, false);

        if (now_ns >= deadline_ns) {
            log_info(kLogNode, "stopping reason=duration");
            break;
        }
        if (now_ns - last_summary_ns_ >= 10'000'000'000) {
            log_summary(now_ns);
        }

        epoll_event events[8]{};
        const int ready = ::epoll_wait(epoll_fd_, events, 8, 4);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            log_error(kLogNode, "epoll_wait failed errno={}", errno);
            exit_code = 1;
            break;
        }
        for (int i = 0; i < ready; ++i) {
            if (events[i].data.fd != signalfd_) {
                continue;
            }
            signalfd_siginfo info{};
            const auto bytes_read = ::read(signalfd_, &info, sizeof info);
            if (bytes_read == static_cast<ssize_t>(sizeof info)) {
                log_info(kLogNode, "stopping reason=signal signo={}", info.ssi_signo);
                stop_ = true;
            }
        }
    }

    log_summary(core::now_ns());
    log_info(
        kLogNode, "stop up_tx={} up_fail={} down_rx={}", up_published_.load(),
        up_publish_failures_.load(), down_messages_.load());
    return exit_code;
}

} // namespace terminal::node
