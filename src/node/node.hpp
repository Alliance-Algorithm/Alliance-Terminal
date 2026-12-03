#pragma once

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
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
#include "record/recorder.hpp"
#include "rm_proto/topics.hpp"

#ifndef TELEOP_NODE_VERSION
# define TELEOP_NODE_VERSION "0.1.0"
#endif

namespace teleop::node {

using core::kLogIpc;
using core::kLogMqtt;
using core::kLogNode;
using core::kLogRec;
using core::kLogUds;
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

// B4a：IPC ↔ MQTT ↔ 录制。展示链路在 B4b 接入。
class Node final : public mqtt::DownlinkSink {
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

    int run();

private:
    static mqtt::TopicNames build_topic_names();
    static std::vector<mqtt::Subscription> build_subscriptions();
    static std::vector<record::TopicEntry> build_record_topics();
    static ipc::Config make_ipc_config(const NodeConfig& config);
    static mqtt::ClientConfig make_mqtt_config(const NodeConfig& config);

    void start_recording();
    void shutdown_recording();
    void handle_ipc_ups();
    void handle_states(std::int64_t now_ns);
    void sync_ipc_fd();
    void log_summary(std::int64_t now_ns);
    [[nodiscard]] std::string record_protocol_rev() const;

    NodeConfig config_;
    mqtt::TopicNames topic_names_;
    std::vector<mqtt::Subscription> subscriptions_;
    std::vector<record::TopicEntry> record_topics_;

    // 声明顺序决定析构顺序：mqtt_ 必须最先析构，避免回调触碰已销毁的 recorder_/ipc_。
    record::Recorder recorder_;
    ipc::IpClient ipc_;
    mqtt::MqttClient mqtt_;

    int duration_s_{0};
    int epoll_fd_{-1};
    int signalfd_{-1};
    int ipc_fd_{-1};
    bool stop_{false};
    bool last_ipc_active_{false};
    bool last_mqtt_connected_{false};
    record::RecorderState last_recorder_state_{record::RecorderState::Inactive};
    std::int64_t last_summary_ns_{0};

    std::atomic<std::uint64_t> up_published_{0};
    std::atomic<std::uint64_t> up_publish_failures_{0};
    std::atomic<std::uint64_t> down_messages_{0};
};

inline Node::Node(NodeConfig config, int duration_s)
    : config_{std::move(config)}
    , topic_names_{build_topic_names()}
    , subscriptions_{build_subscriptions()}
    , record_topics_{build_record_topics()}
    , recorder_{}
    , ipc_{make_ipc_config(config_)}
    , mqtt_{make_mqtt_config(config_), topic_names_, subscriptions_, *this}
    , duration_s_{duration_s} {}

inline Node::~Node() {
    shutdown_recording();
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
    } else {
        log_info(kLogRec, "record starting root={}", config_.record.session_root);
    }
}

inline void Node::shutdown_recording() {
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
        if (!mqtt_.publish(kCustomControlTopicId, payload, 0)) {
            ++up_publish_failures_;
            continue;
        }
        ++up_published_;
        const auto t_mono_ns = up.t_src_ns != 0 ? up.t_src_ns : up.t_recv_ns;
        recorder_.enqueue(record::DIRECTION_UP, kCustomControlTopicId, t_mono_ns, payload);
    }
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
        last_mqtt_connected_ = mqtt_connected;
    }

    const bool ipc_active = ipc_.state() == ipc::IpClient::State::Active;
    if (ipc_active != last_ipc_active_) {
        if (ipc_active) {
            log_info(
                kLogUds, "active peer_uid={} protocol={}", ipc_.peer_uid(), ipc_.protocol_rev());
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
    if (snapshot.state != last_recorder_state_) {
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
    start_recording();
    if (config_.record.mode == RecordMode::Auto) {
        (void)recorder_.wait_for(record::RecorderState::Active, 2000);
    }

    const auto start_ns = core::now_ns();
    const auto deadline_ns = duration_s_ > 0
                               ? start_ns + static_cast<std::int64_t>(duration_s_) * 1'000'000'000
                               : std::numeric_limits<std::int64_t>::max();
    last_summary_ns_ = start_ns;
    last_ipc_active_ = ipc_.state() == ipc::IpClient::State::Active;
    last_mqtt_connected_ = mqtt_.connected();

    while (!stop_) {
        const auto now_ns = core::now_ns();
        ipc_.poll(now_ns);
        mqtt_.poll(now_ns);
        handle_ipc_ups();
        sync_ipc_fd();
        handle_states(now_ns);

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
    log_summary(core::now_ns());
    log_info(
        kLogNode, "stop up_tx={} up_fail={} down_rx={}", up_published_.load(),
        up_publish_failures_.load(), down_messages_.load());
    return 0;
}

} // namespace teleop::node
