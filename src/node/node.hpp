#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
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
#include "ipc/ipc_client.hpp"
#include "mqtt/mqtt_client.hpp"
#include "mqtt/upstream_queue.hpp"
#include "record/recorder.hpp"
#include "rm_proto/topics.hpp"
#include "uilink/ui_server.hpp"

#ifndef TELEOP_NODE_VERSION
# define TELEOP_NODE_VERSION "0.1.0"
#endif

namespace teleop::node {

using core::kLogConfig;
using core::kLogIpc;
using core::kLogMqtt;
using core::kLogNode;
using core::kLogRec;
using core::kLogUds;
using core::kLogUi;
using core::log_debug;
using core::log_error;
using core::log_info;
using core::log_warn;
using core::NodeConfig;
using core::record_mode_name;
using core::RecordMode;

inline constexpr std::string_view kNodeVersion{TELEOP_NODE_VERSION};
inline constexpr std::string_view kProtocolRev{"2027-V1.0.0"};
inline constexpr std::uint32_t kCustomControlTopicId = 2;
inline constexpr std::uint32_t kCustomByteBlockTopicId = 26;

inline constexpr std::string_view ipc_state_name(ipc::IpClient::State state) {
    switch (state) {
    case ipc::IpClient::State::Disconnected: return "disconnected";
    case ipc::IpClient::State::Handshaking: return "handshaking";
    case ipc::IpClient::State::Active: return "active";
    case ipc::IpClient::State::Fatal: return "fatal";
    }
    return "unknown";
}

// B4b：IPC ↔ MQTT ↔ 录制 + 单 UI 展示/控制链路。
class Node final
    : public mqtt::DownlinkSink
    , public ui::CommandSink {
public:
    Node(NodeConfig config, int duration_s);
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
    ui::CommandReply on_set_client_id(std::string_view client_id, std::int64_t now_ns) override;

    int run();

private:
    enum class ClientIdSwitch : std::uint8_t {
        Idle,
        StoppingRecord,
        WaitingRetire,
    };

    static mqtt::TopicNames build_topic_names();
    static std::vector<mqtt::Subscription> build_subscriptions();
    static std::vector<record::TopicEntry> build_record_topics();
    static ipc::Config make_ipc_config(const NodeConfig& config);
    static mqtt::ClientConfig make_mqtt_config(const NodeConfig& config);
    static ui::ServerConfig make_ui_config(const NodeConfig& config);

    bool begin_recording();
    void start_recording();
    void shutdown_recording();
    void handle_ipc_ups();
    void handle_upstream(std::int64_t now_ns);
    void handle_states(std::int64_t now_ns);
    void handle_client_id_switch(std::int64_t now_ns);
    void update_ui_record_state(const record::RecorderSnapshot& snapshot);
    void update_ui_health(std::int64_t now_ns, bool force);
    bool apply_client_id(const std::string& client_id, std::int64_t now_ns);
    void revert_persisted_client_id();
    void finish_client_id_switch(ui::CommandResult result);
    void record_latency(std::int64_t t_src_ns, std::int64_t t_done_ns);
    [[nodiscard]] std::uint32_t latency_percentile_us(double percentile) const;
    void sync_ipc_fd();
    void log_summary(std::int64_t now_ns);
    [[nodiscard]] std::string record_protocol_rev() const;

    NodeConfig config_;
    mqtt::TopicNames topic_names_;
    std::vector<mqtt::Subscription> subscriptions_;
    std::vector<record::TopicEntry> record_topics_;

    // 声明顺序决定析构顺序：mqtt_ 必须最先析构，避免回调触碰已销毁的
    // recorder_/ipc_/ui_。mqtt_ 的回调会写 ui_ 的单槽。
    record::Recorder recorder_;
    ipc::IpClient ipc_;
    ui::UiServer ui_;
    mqtt::UpstreamQueue upstream_;
    mqtt::MqttClient mqtt_;

    int duration_s_{0};
    int epoll_fd_{-1};
    int signalfd_{-1};
    int ipc_fd_{-1};
    bool stop_{false};
    bool last_ipc_active_{false};
    bool last_mqtt_connected_{false};
    record::RecorderState last_recorder_state_{record::RecorderState::Inactive};
    record::RecorderErrorCode last_record_error_{record::RecorderErrorCode::None};
    std::int64_t last_summary_ns_{0};
    std::int64_t next_health_ns_{0};
    std::int64_t max_publish_block_ns_{0};

    static constexpr std::size_t kLatencySamples = 1024;
    std::array<std::uint32_t, kLatencySamples> latency_us_{};
    std::size_t latency_count_{0};
    std::size_t latency_pos_{0};

    ClientIdSwitch client_id_switch_{ClientIdSwitch::Idle};
    std::string pending_client_id_;
    std::int64_t client_id_switch_deadline_ns_{0};
    std::uint64_t retire_generation_{0};
    std::optional<core::TextFileSnapshot> persisted_backup_;

    std::atomic<std::uint64_t> up_published_{0};
    std::atomic<std::uint64_t> up_publish_failures_{0};
    std::atomic<std::uint64_t> down_messages_{0};
    std::atomic<std::uint64_t> ui_commands_sent_{0};
    std::atomic<std::uint64_t> ui_command_failures_{0};
};

inline Node::Node(NodeConfig config, int duration_s)
    : config_{std::move(config)}
    , topic_names_{build_topic_names()}
    , subscriptions_{build_subscriptions()}
    , record_topics_{build_record_topics()}
    , recorder_{}
    , ipc_{make_ipc_config(config_)}
    , ui_{make_ui_config(config_)}
    , upstream_{}
    , mqtt_{make_mqtt_config(config_), topic_names_, subscriptions_, *this}
    , duration_s_{duration_s} {
    ui_.set_command_sink(this);
}

inline Node::~Node() {
    shutdown_recording();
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

inline std::vector<record::TopicEntry> Node::build_record_topics() {
    std::vector<record::TopicEntry> topics;
    topics.reserve(rm::proto::kTopicCount);
    for (const auto& topic : rm::proto::topics()) {
        topics.push_back(record::TopicEntry{
            topic.id, std::string{topic.name},
            topic.direction == rm::proto::Direction::Up ? "up" : "down", topic.qos});
    }
    return topics;
}

inline ipc::Config Node::make_ipc_config(const NodeConfig& config) {
    ipc::Config out{};
    out.socket_path = config.ipc.socket_path;
    out.client_version = "teleop-node/" + std::string{kNodeVersion};
    out.allowed_peer_uid = config.ipc.allowed_peer_uid;
    out.down_hz = config.ipc.down_hz;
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

inline ui::ServerConfig Node::make_ui_config(const NodeConfig& config) {
    ui::ServerConfig out{};
    out.socket_path = config.ui.socket_path;
    out.protocol_rev = std::string{kProtocolRev};
    out.client_id = config.mqtt.client_id;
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

inline std::string Node::record_protocol_rev() const {
    const auto revision = ipc_.protocol_rev();
    return revision.empty() ? std::string{kProtocolRev} : std::string{revision};
}

inline void Node::on_mqtt_message(
    std::uint32_t topic_id, std::span<const std::byte> payload, std::int64_t t_recv_ns) {
    ++down_messages_;
    recorder_.enqueue(record::DIRECTION_DOWN, topic_id, t_recv_ns, payload);
    if (topic_id == kCustomByteBlockTopicId) {
        (void)ipc_.queue_down(payload, t_recv_ns);
    }
    ui_.publish_downlink(topic_id, payload, t_recv_ns);
}

inline bool Node::begin_recording() {
    if (config_.record.mode == RecordMode::Off) {
        return false;
    }

    record::RecorderStartConfig start{};
    start.session_root = config_.record.session_root;
    start.node_version = std::string{kNodeVersion};
    start.client_id = config_.mqtt.client_id;
    start.protocol_rev = record_protocol_rev();
    start.topics = record_topics_;
    start.now_mono_ns = core::now_ns();
    start.now_realtime_ns = core::realtime_ns();
    start.flush_interval_ms = config_.record.flush_interval_ms;
    start.manifest_interval_ms = 5000;
    start.queue_capacity = static_cast<std::size_t>(config_.record.queue_capacity);

    if (!recorder_.start(std::move(start))) {
        log_warn(kLogRec, "record start rejected state=active_or_starting");
        return false;
    }
    log_info(kLogRec, "record starting root={}", config_.record.session_root);
    return true;
}

inline void Node::start_recording() {
    if (config_.record.mode == RecordMode::Off) {
        log_info(kLogRec, "recording disabled mode=off");
        return;
    }
    if (config_.record.mode == RecordMode::Ui) {
        log_info(kLogRec, "recording waits for ui mode=ui");
        return;
    }
    (void)begin_recording();
}

inline void Node::shutdown_recording() {
    if (recorder_.snapshot().state == record::RecorderState::Error) {
        return;
    }
    recorder_.stop();
    if (!recorder_.wait_for(record::RecorderState::Inactive, 5000)
        && !recorder_.wait_for(record::RecorderState::Error, 100)) {
        log_warn(kLogRec, "record stop timeout");
    }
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
        recorder_.enqueue(record::DIRECTION_UP, kCustomControlTopicId, t_mono_ns, payload);
    }
}

inline void Node::handle_upstream(std::int64_t now_ns) {
    (void)now_ns;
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
        recorder_.enqueue(record::DIRECTION_UP, command.topic_id, t_take_ns, payload);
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
    const auto index = static_cast<std::size_t>(
        std::min<double>(percentile, 1.0) * static_cast<double>(latency_count_ - 1));
    return sorted[index];
}

inline void Node::handle_states(std::int64_t now_ns) {
    const bool mqtt_connected = mqtt_.connected();
    if (mqtt_connected != last_mqtt_connected_) {
        if (mqtt_connected) {
            log_info(kLogMqtt, "connected broker={}", config_.mqtt.broker);
            recorder_.marker(record::MARKER_MQTT_CONNECTED, now_ns);
        } else {
            log_warn(kLogMqtt, "disconnected retry=1");
            recorder_.marker(record::MARKER_MQTT_DISCONNECTED, now_ns);
        }
        upstream_.set_connected(mqtt_connected);
        last_mqtt_connected_ = mqtt_connected;
    }

    const bool ipc_active = ipc_.state() == ipc::IpClient::State::Active;
    if (ipc_active != last_ipc_active_) {
        if (ipc_active) {
            log_info(
                kLogUds, "active peer_uid={} protocol={}", ipc_.peer_uid(), ipc_.protocol_rev());
            if (!ipc_.protocol_rev().empty()) {
                ui_.set_protocol_rev(ipc_.protocol_rev());
            }
            recorder_.marker(record::MARKER_IPC_CONNECTED, now_ns);
        } else {
            log_warn(
                kLogUds, "disconnected reason={}",
                core::error_code_name(ipc_.stats().last_error.code));
            recorder_.marker(record::MARKER_IPC_DISCONNECTED, now_ns);
        }
        last_ipc_active_ = ipc_active;
    }

    const auto snapshot = recorder_.snapshot();
    const bool recorder_state_changed = snapshot.state != last_recorder_state_;
    if (recorder_state_changed) {
        switch (snapshot.state) {
        case record::RecorderState::Active:
            log_info(kLogRec, "session start dir={}", snapshot.session_dir);
            break;
        case record::RecorderState::Error:
            log_error(kLogRec, "session error reason={}", snapshot.last_error);
            break;
        case record::RecorderState::Inactive:
            log_info(kLogRec, "session stop dir={}", snapshot.session_dir);
            break;
        case record::RecorderState::Starting:
        case record::RecorderState::Stopping:
            log_debug(kLogRec, "state={}", static_cast<int>(snapshot.state));
            break;
        }
        last_recorder_state_ = snapshot.state;
    }
    if (recorder_state_changed || snapshot.error_code != last_record_error_) {
        last_record_error_ = snapshot.error_code;
        update_ui_record_state(snapshot);
    }
}

inline void Node::update_ui_record_state(const record::RecorderSnapshot& snapshot) {
    ::teleop::ui::UiRecordState state;
    // starting/stopping 也显示为 active：UI 看到 STOP 后不会在 finalize 完成前
    // 立刻重发 START，从而避免 begin_recording() 拒绝。
    state.set_active(
        snapshot.state == record::RecorderState::Active
        || snapshot.state == record::RecorderState::Starting
        || snapshot.state == record::RecorderState::Stopping);
    state.set_session_dir(snapshot.session_dir);
    state.set_error(static_cast<std::uint32_t>(snapshot.error_code));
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
    const auto rec_stats = recorder_.stats();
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

    ::teleop::ui::UiHealth health;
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
    ui_.set_health(health);
    max_publish_block_ns_ = 0;
}

inline ui::CommandReply Node::on_publish(
    std::uint32_t channel, std::span<const std::byte> payload, std::int64_t now_ns) {
    if (client_id_switch_ != ClientIdSwitch::Idle) {
        return ui::reply(ui::CommandResult::Internal);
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
    (void)now_ns;
    if (config_.record.mode == RecordMode::Off) {
        return ui::reply(ui::CommandResult::RecordError);
    }
    if (client_id_switch_ != ClientIdSwitch::Idle) {
        return ui::reply(ui::CommandResult::RecordError);
    }
    const auto snapshot = recorder_.snapshot();
    if (snapshot.state == record::RecorderState::Active
        || snapshot.state == record::RecorderState::Starting) {
        return ui::reply(ui::CommandResult::Ok);
    }
    return begin_recording() ? ui::reply(ui::CommandResult::Ok)
                             : ui::reply(ui::CommandResult::RecordError);
}

inline ui::CommandReply Node::on_stop_record(std::int64_t now_ns) {
    (void)now_ns;
    recorder_.stop();
    return ui::reply(ui::CommandResult::Ok);
}

inline ui::CommandReply Node::on_set_client_id(std::string_view client_id, std::int64_t now_ns) {
    if (client_id_switch_ != ClientIdSwitch::Idle) {
        return ui::reply(ui::CommandResult::BadRequest);
    }
    if (!core::valid_client_id(client_id)) {
        return ui::reply(ui::CommandResult::InvalidClientId);
    }
    if (client_id == config_.mqtt.client_id) {
        return ui::reply(ui::CommandResult::Ok);
    }
    if (config_.client_id_file.empty()) {
        log_error(kLogConfig, "client id persist path empty");
        return ui::reply(ui::CommandResult::Internal);
    }

    auto backup = core::snapshot_text_file(config_.client_id_file);
    if (!backup) {
        log_error(
            kLogConfig, "client id state snapshot failed reason={}",
            core::error_code_name(backup.error().code));
        return ui::reply(ui::CommandResult::Internal);
    }
    persisted_backup_ = std::move(*backup);

    auto saved = core::save_persisted_client_id(config_.client_id_file, client_id);
    if (!saved) {
        persisted_backup_.reset();
        log_error(
            kLogConfig, "client id persist failed reason={}",
            core::error_code_name(saved.error().code));
        return ui::reply(ui::CommandResult::Internal);
    }

    pending_client_id_.assign(client_id.begin(), client_id.end());

    const auto snapshot = recorder_.snapshot();
    if (snapshot.state == record::RecorderState::Active
        || snapshot.state == record::RecorderState::Starting
        || snapshot.state == record::RecorderState::Stopping) {
        if (snapshot.state == record::RecorderState::Active) {
            const auto payload = std::span<const std::byte>{
                reinterpret_cast<const std::byte*>(pending_client_id_.data()),
                pending_client_id_.size()};
            recorder_.marker(record::MARKER_CLIENT_ID_CHANGED, now_ns, payload);
        }
        recorder_.stop();
        client_id_switch_ = ClientIdSwitch::StoppingRecord;
        client_id_switch_deadline_ns_ = now_ns + 6'000'000'000LL;
        log_info(kLogUi, "client id switch deferred new={}", pending_client_id_);
        return ui::deferred_reply();
    }

    retire_generation_ = mqtt_.generation();
    if (!apply_client_id(pending_client_id_, now_ns)) {
        revert_persisted_client_id();
        finish_client_id_switch(ui::CommandResult::Internal);
        return ui::reply(ui::CommandResult::Internal);
    }
    finish_client_id_switch(ui::CommandResult::Ok);
    return ui::reply(ui::CommandResult::Ok);
}

inline void Node::handle_client_id_switch(std::int64_t now_ns) {
    if (client_id_switch_ == ClientIdSwitch::Idle) {
        return;
    }

    if (client_id_switch_ == ClientIdSwitch::WaitingRetire) {
        if (!mqtt_.retiring() && mqtt_.generation() != retire_generation_) {
            client_id_switch_ = ClientIdSwitch::Idle;
            log_info(kLogMqtt, "old mqtt handle retired generation={}", retire_generation_);
        }
        return;
    }

    const auto snapshot = recorder_.snapshot();
    if (snapshot.state == record::RecorderState::Inactive) {
        retire_generation_ = mqtt_.generation();
        if (apply_client_id(pending_client_id_, now_ns)) {
            finish_client_id_switch(ui::CommandResult::Ok);
        } else {
            revert_persisted_client_id();
            finish_client_id_switch(ui::CommandResult::Internal);
        }
        return;
    }
    if (snapshot.state == record::RecorderState::Error) {
        revert_persisted_client_id();
        finish_client_id_switch(ui::CommandResult::RecordError);
        return;
    }
    if (now_ns >= client_id_switch_deadline_ns_) {
        log_warn(kLogUi, "client id switch timeout new={}", pending_client_id_);
        revert_persisted_client_id();
        finish_client_id_switch(ui::CommandResult::RecordError);
    }
}

inline bool Node::apply_client_id(const std::string& client_id, std::int64_t now_ns) {
    auto result = mqtt_.set_client_id(client_id, now_ns);
    if (!result) {
        log_error(
            kLogMqtt, "client id switch failed reason={}",
            core::error_code_name(result.error().code));
        return false;
    }
    config_.mqtt.client_id = client_id;
    ui_.set_client_id(client_id);
    upstream_.set_connected(false);
    next_health_ns_ = 0;
    log_info(kLogMqtt, "client id switched to={}", client_id);
    return true;
}

inline void Node::revert_persisted_client_id() {
    if (!persisted_backup_) {
        return;
    }
    auto result = core::restore_text_file(config_.client_id_file, *persisted_backup_);
    persisted_backup_.reset();
    if (!result) {
        log_error(
            kLogConfig, "client id state restore failed reason={}",
            core::error_code_name(result.error().code));
    }
}

inline void Node::finish_client_id_switch(ui::CommandResult result) {
    client_id_switch_ =
        result == ui::CommandResult::Ok ? ClientIdSwitch::WaitingRetire : ClientIdSwitch::Idle;
    client_id_switch_deadline_ns_ = 0;
    pending_client_id_.clear();
    persisted_backup_.reset();
    ui_.finish_deferred_ack(result);
}

inline void Node::sync_ipc_fd() {
    const int fd = ipc_.fd();
    if (fd == ipc_fd_) {
        return;
    }
    if (ipc_fd_ >= 0) {
        (void)::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, ipc_fd_, nullptr);
        ipc_fd_ = -1;
    }
    if (fd >= 0) {
        epoll_event event{};
        event.events = EPOLLIN;
        event.data.fd = fd;
        if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &event) != 0) {
            log_warn(kLogIpc, "epoll add failed errno={}", errno);
        }
        // 注册失败也记下 fd，避免每 4 ms 重试刷日志；主循环仍会轮询 IPC。
        ipc_fd_ = fd;
    }
}

inline void Node::log_summary(std::int64_t now_ns) {
    const auto ipc_stats = ipc_.stats();
    const auto mqtt_stats = mqtt_.stats();
    const auto rec_stats = recorder_.stats();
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
        kLogNode, "start version={} socket={} broker={} client_id={} record_root={} mode={}",
        kNodeVersion, config_.ipc.socket_path, config_.mqtt.broker, config_.mqtt.client_id,
        config_.record.session_root, record_mode_name(config_.record.mode));
    log_info(kLogIpc, "state={} socket={}", ipc_state_name(ipc_.state()), config_.ipc.socket_path);

    ui_.set_record_state(::teleop::ui::UiRecordState{});
    if (!ui_.open()) {
        log_warn(kLogUi, "ui link disabled path={}", config_.ui.socket_path);
    }

    start_recording();
    if (config_.record.mode == RecordMode::Auto) {
        (void)recorder_.wait_for(record::RecorderState::Active, 2000);
    }

    const auto start_ns = core::now_ns();
    update_ui_health(start_ns, true);
    const auto deadline_ns = duration_s_ > 0
                               ? start_ns + static_cast<std::int64_t>(duration_s_) * 1'000'000'000
                               : std::numeric_limits<std::int64_t>::max();
    last_summary_ns_ = start_ns;
    last_ipc_active_ = ipc_.state() == ipc::IpClient::State::Active;
    last_mqtt_connected_ = mqtt_.connected();
    int exit_code = 0;

    while (!stop_) {
        const auto now_ns = core::now_ns();
        ipc_.poll(now_ns);
        mqtt_.poll(now_ns);
        // 显式优先级：RMCS 上行 → UI 指令 → UI 展示；UI 展示的发送预算是最后一档。
        handle_ipc_ups();
        handle_upstream(now_ns);
        sync_ipc_fd();
        handle_states(now_ns);
        handle_client_id_switch(now_ns);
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
            const auto read = ::read(signalfd_, &info, sizeof info);
            if (read == static_cast<ssize_t>(sizeof info)) {
                log_info(kLogNode, "stopping reason=signal signo={}", info.ssi_signo);
                stop_ = true;
            }
        }
    }

    shutdown_recording();
    if (client_id_switch_ == ClientIdSwitch::StoppingRecord) {
        log_warn(kLogUi, "aborting pending client id switch on shutdown");
        revert_persisted_client_id();
        pending_client_id_.clear();
        client_id_switch_ = ClientIdSwitch::Idle;
        client_id_switch_deadline_ns_ = 0;
    }
    log_summary(core::now_ns());
    log_info(
        kLogNode, "stop up_tx={} up_fail={} down_rx={}", up_published_.load(),
        up_publish_failures_.load(), down_messages_.load());
    return exit_code;
}

} // namespace teleop::node
