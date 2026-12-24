#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/clock.hpp"
#include "core/error.hpp"
#include "terminal_ipc/seqpacket.hpp"
#include "terminal_ipc/session.hpp"
#include "ui_link.pb.h"
#include "uilink/ui_link.hpp"

namespace terminal::ui {

// 前端侧展示链路客户端。非 Qt、单线程：poll() 由前端或测试事件循环驱动。
inline constexpr std::size_t kUiClientTxQueueCapacity = 16;
inline constexpr std::size_t kUiClientAckQueueCapacity = 32;

struct UiClientConfig {
    std::string socket_path;
    std::string ui_version{"terminal-client/1.0.0"};
    std::int64_t handshake_timeout_ns{2'000'000'000};
    std::int64_t backoff_min_ns{100'000'000};
    std::int64_t backoff_max_ns{2'000'000'000};
    core::NowFn now_ns{&core::now_ns};

    // 测试注入用；为空时按 socket_path 连接。
    using ConnectFn = std::function<core::Result<link::Socket>()>;
    ConnectFn connect{};
};

struct UiServerInfo {
    std::uint32_t protocol_version{0};
    std::uint64_t capabilities{0};
    std::string protocol_rev;
    ConfigSnapshot config;
    std::vector<ChannelInfo> channels;
};

struct UiClientDataChannel {
    bool has_data{false};
    std::uint64_t seq{0};
    std::uint64_t updates{0};
    std::int64_t t_recv_ns{0};
    std::uint64_t drops_since_last{0};
    std::uint32_t payload_bytes{0};
    std::array<std::byte, kMaxPayloadBytes> payload{};
};

struct UiClientStats {
    std::uint64_t connect_attempts{0};
    std::uint64_t connect_failures{0};
    std::uint64_t connects{0};
    std::uint64_t disconnects{0};
    std::uint64_t handshakes{0};
    std::uint64_t handshake_timeouts{0};
    std::uint64_t frames{0};
    std::uint64_t data_frames{0};
    std::uint64_t health_frames{0};
    std::uint64_t record_states{0};
    std::uint64_t config_states{0};
    std::uint64_t command_acks{0};
    std::uint64_t unknown_messages{0};
    std::uint64_t invalid_messages{0};
    std::uint64_t data_seq_gaps{0};
    std::uint64_t data_seq_anomalies{0};
};

struct UiCommandAck {
    std::uint32_t corr{0};
    std::uint32_t result{0};
    std::int64_t t_recv_ns{0};
};

class UiClient {
public:
    enum class State : std::uint8_t {
        Disconnected,
        Handshaking,
        Active,
        Fatal,
    };

    explicit UiClient(UiClientConfig config)
        : config_{std::move(config)} {
        if (config_.now_ns == nullptr) {
            config_.now_ns = &core::now_ns;
        }
        if (config_.handshake_timeout_ns <= 0) {
            config_.handshake_timeout_ns = 2'000'000'000;
        }
        if (config_.backoff_min_ns <= 0) {
            config_.backoff_min_ns = 1'000'000;
        }
        if (config_.backoff_max_ns < config_.backoff_min_ns) {
            config_.backoff_max_ns = config_.backoff_min_ns;
        }
        backoff_ns_ = config_.backoff_min_ns;
    }

    UiClient(const UiClient&) = delete;
    UiClient& operator=(const UiClient&) = delete;
    UiClient(UiClient&&) = delete;
    UiClient& operator=(UiClient&&) = delete;

    void poll(std::int64_t now_ns);
    void close();

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] const UiClientConfig& config() const noexcept { return config_; }
    [[nodiscard]] const UiServerInfo& server_info() const noexcept { return server_info_; }
    [[nodiscard]] const ConfigSnapshot& config_state() const noexcept {
        return server_info_.config;
    }
    [[nodiscard]] const UiClientDataChannel& data(std::uint32_t channel) const noexcept {
        return channel <= kMaxChannelCount ? data_[channel] : data_[0];
    }
    [[nodiscard]] const ::terminal::ui::UiHealth& health() const noexcept { return health_; }
    [[nodiscard]] bool has_health() const noexcept { return has_health_; }
    [[nodiscard]] const ::terminal::ui::UiRecordState& record() const noexcept { return record_; }
    [[nodiscard]] bool has_record() const noexcept { return has_record_; }
    [[nodiscard]] const UiClientStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::string& last_error() const noexcept { return last_error_; }
    [[nodiscard]] std::uint64_t version() const noexcept { return version_; }
    [[nodiscard]] std::optional<UiCommandAck> last_command_ack() const noexcept {
        return last_command_ack_;
    }
    [[nodiscard]] std::size_t pending_acks() const noexcept { return ack_queue_.size(); }
    bool try_pop_ack(UiCommandAck& out) noexcept {
        if (ack_queue_.empty()) {
            return false;
        }
        out = ack_queue_.front();
        ack_queue_.pop_front();
        return true;
    }

    // 命令仅入队，返回分配的 corr；实际发送在下一次 poll() 完成。
    core::Result<std::uint32_t> start_record();
    core::Result<std::uint32_t> stop_record();
    core::Result<std::uint32_t> publish(std::uint32_t channel, std::span<const std::byte> payload);
    core::Result<std::uint32_t> update_config(const ConfigPatch& patch);

    [[nodiscard]] static constexpr std::string_view state_name(State state) noexcept {
        switch (state) {
        case State::Disconnected: return "disconnected";
        case State::Handshaking: return "handshaking";
        case State::Active: return "active";
        case State::Fatal: return "fatal";
        }
        return "unknown";
    }

private:
    struct PendingFrame {
        std::vector<std::byte> bytes;
    };

    void attempt_connect(std::int64_t now_ns);
    void schedule_reconnect(std::int64_t now_ns);
    void drop_session(std::int64_t now_ns, std::string_view reason, bool fatal);
    void fail_fatal(std::string_view reason);
    void clear_session_state();

    template <typename Message>
    core::Result<void> enqueue_message(std::uint8_t type, const Message& message);
    core::Result<void> enqueue_hello();
    void flush_tx(std::int64_t now_ns);
    void receive(std::int64_t now_ns);
    void handle_frame(const link::FrameView& frame, std::int64_t now_ns);
    void handle_hello_ack(std::span<const std::byte> body, std::int64_t now_ns);
    void handle_data(std::span<const std::byte> body, std::int64_t now_ns);
    void handle_health(std::span<const std::byte> body, std::int64_t now_ns);
    void handle_record_state(std::span<const std::byte> body, std::int64_t now_ns);
    void handle_config_state(std::span<const std::byte> body, std::int64_t now_ns);
    void handle_ack(std::span<const std::byte> body, std::int64_t now_ns);
    core::Result<std::uint32_t>
        enqueue_command(CommandOp op, std::uint32_t channel, std::span<const std::byte> payload);
    void bump_version() noexcept { ++version_; }
    [[nodiscard]] const ChannelInfo* find_channel(std::uint32_t channel) const noexcept;

    UiClientConfig config_;
    State state_{State::Disconnected};
    std::optional<link::Session> session_;

    UiServerInfo server_info_;
    std::array<bool, kMaxChannelCount + 1> has_downlink_{};
    std::array<UiClientDataChannel, kMaxChannelCount + 1> data_{};
    ::terminal::ui::UiHealth health_{};
    bool has_health_{false};
    ::terminal::ui::UiRecordState record_{};
    bool has_record_{false};
    std::optional<UiCommandAck> last_command_ack_;
    std::deque<UiCommandAck> ack_queue_;
    UiClientStats stats_;
    std::string last_error_;
    std::uint64_t version_{0};

    std::array<std::byte, link::kMaxFrameBytes> rx_buffer_{};
    std::array<std::byte, link::kMaxFrameBytes> tx_frame_{};
    std::array<std::byte, link::kMaxBodyBytes> body_buffer_{};
    std::deque<PendingFrame> tx_queue_;

    std::int64_t next_connect_ns_{0};
    std::int64_t backoff_ns_{0};
    std::int64_t handshake_deadline_ns_{0};
    std::uint32_t next_corr_{1};
};

inline void UiClient::close() {
    if (session_.has_value()) {
        session_->close();
        session_.reset();
    }
    tx_queue_.clear();
    clear_session_state();
    state_ = State::Disconnected;
}

inline const ChannelInfo* UiClient::find_channel(std::uint32_t channel) const noexcept {
    for (const auto& entry : server_info_.channels) {
        if (entry.id == channel) {
            return &entry;
        }
    }
    return nullptr;
}

inline void UiClient::clear_session_state() {
    std::fill(data_.begin(), data_.end(), UiClientDataChannel{});
    std::fill(has_downlink_.begin(), has_downlink_.end(), false);
    server_info_ = UiServerInfo{};
    health_ = ::terminal::ui::UiHealth{};
    has_health_ = false;
    record_ = ::terminal::ui::UiRecordState{};
    has_record_ = false;
    last_command_ack_.reset();
    ack_queue_.clear();
    handshake_deadline_ns_ = 0;
}

inline void UiClient::schedule_reconnect(std::int64_t now_ns) {
    next_connect_ns_ = now_ns + backoff_ns_;
    if (backoff_ns_ < config_.backoff_max_ns) {
        backoff_ns_ = std::min(config_.backoff_max_ns, backoff_ns_ * 2);
    }
}

inline void UiClient::drop_session(std::int64_t now_ns, std::string_view reason, bool fatal) {
    if (!session_.has_value() && state_ != State::Fatal) {
        return;
    }
    if (session_.has_value()) {
        session_->close();
        session_.reset();
        ++stats_.disconnects;
    }
    tx_queue_.clear();
    clear_session_state();
    last_error_.assign(reason.begin(), reason.end());
    if (fatal) {
        state_ = State::Fatal;
    } else {
        state_ = State::Disconnected;
        schedule_reconnect(now_ns);
    }
    bump_version();
}

inline void UiClient::fail_fatal(std::string_view reason) {
    if (session_.has_value()) {
        session_->close();
        session_.reset();
        ++stats_.disconnects;
    }
    tx_queue_.clear();
    clear_session_state();
    state_ = State::Fatal;
    last_error_.assign(reason.begin(), reason.end());
    bump_version();
}

inline void UiClient::attempt_connect(std::int64_t now_ns) {
    ++stats_.connect_attempts;
    link::Result<link::Socket> socket =
        tl::make_unexpected(core::make_error(core::ErrorCode::Io, "ui socket not configured"));
    if (config_.connect) {
        socket = config_.connect();
    } else {
        auto address = link::UnixAddress::path(config_.socket_path);
        if (!address) {
            fail_fatal("invalid ui socket path");
            return;
        }
        socket = link::Socket::connect(*address);
    }
    if (!socket) {
        ++stats_.connect_failures;
        last_error_ = "connect failed: ";
        last_error_ += std::string{core::error_code_name(socket.error().code)};
        if (socket.error().sys_errno != 0) {
            last_error_ += std::string{": "} + std::strerror(socket.error().sys_errno);
        }
        schedule_reconnect(now_ns);
        bump_version();
        return;
    }

    link::SessionOptions options{};
    options.role = link::Role::Connector;
    options.now_ns = config_.now_ns;
    session_.emplace(std::move(*socket), options);
    session_->begin_handshake();
    state_ = State::Handshaking;
    handshake_deadline_ns_ = now_ns + config_.handshake_timeout_ns;
    last_error_.clear();
    ++stats_.connects;
    bump_version();

    if (!enqueue_hello()) {
        drop_session(now_ns, "hello enqueue failed", false);
        return;
    }
    flush_tx(now_ns);
}

template <typename Message>
inline core::Result<void> UiClient::enqueue_message(std::uint8_t type, const Message& message) {
    if (!session_.has_value()) {
        return tl::make_unexpected(core::make_error(core::ErrorCode::Closed, "ui link closed"));
    }
    if (tx_queue_.size() >= kUiClientTxQueueCapacity) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::WouldBlock, "ui tx queue full"));
    }
    const auto size = message.ByteSizeLong();
    if (size > body_buffer_.size()) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::TooLarge, "ui body too large"));
    }
    if (size > 0 && !message.SerializeToArray(body_buffer_.data(), static_cast<int>(size))) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Protocol, "ui message serialize failed"));
    }
    auto prepared = session_->prepare(
        type, std::span<const std::byte>{body_buffer_.data(), static_cast<std::size_t>(size)},
        tx_frame_);
    if (!prepared) {
        return tl::make_unexpected(prepared.error());
    }
    tx_queue_.push_back(
        PendingFrame{std::vector<std::byte>{tx_frame_.begin(), tx_frame_.begin() + *prepared}});
    return {};
}

inline core::Result<void> UiClient::enqueue_hello() {
    ::terminal::ui::UiHello hello;
    hello.set_proto_version(kProtoVersion);
    hello.set_ui_version(config_.ui_version);
    return enqueue_message(kMsgHello, hello);
}

inline void UiClient::flush_tx(std::int64_t now_ns) {
    if (!session_.has_value()) {
        return;
    }
    while (!tx_queue_.empty()) {
        auto result = session_->send_prepared(tx_queue_.front().bytes);
        if (!result) {
            if (result.error().code == link::ErrorCode::WouldBlock) {
                return;
            }
            drop_session(now_ns, "ui send failed", false);
            return;
        }
        tx_queue_.pop_front();
    }
}

inline void UiClient::receive(std::int64_t now_ns) {
    if (!session_.has_value()) {
        return;
    }
    for (std::size_t i = 0; i < 64; ++i) {
        auto frame = session_->recv(rx_buffer_);
        if (!frame) {
            if (frame.error().code == link::ErrorCode::WouldBlock) {
                return;
            }
            drop_session(now_ns, "ui recv failed", false);
            return;
        }
        ++stats_.frames;
        handle_frame(*frame, now_ns);
        if (!session_.has_value()) {
            return;
        }
    }
}

inline void UiClient::poll(std::int64_t now_ns) {
    if (state_ == State::Fatal) {
        return;
    }
    if (!session_.has_value()) {
        if (now_ns < next_connect_ns_) {
            return;
        }
        attempt_connect(now_ns);
        if (!session_.has_value()) {
            return;
        }
    }
    flush_tx(now_ns);
    if (!session_.has_value()) {
        return;
    }
    receive(now_ns);
    if (!session_.has_value()) {
        return;
    }
    if (state_ == State::Handshaking && now_ns >= handshake_deadline_ns_) {
        ++stats_.handshake_timeouts;
        drop_session(now_ns, "ui handshake timeout", false);
    }
}

inline void UiClient::handle_frame(const link::FrameView& frame, std::int64_t now_ns) {
    if (state_ == State::Handshaking) {
        if (frame.header.msg_type == kMsgHelloAck) {
            handle_hello_ack(frame.body, now_ns);
        } else {
            ++stats_.unknown_messages;
        }
        return;
    }
    if (state_ != State::Active) {
        return;
    }

    switch (frame.header.msg_type) {
    case kMsgData: handle_data(frame.body, now_ns); break;
    case kMsgHealth: handle_health(frame.body, now_ns); break;
    case kMsgRecordState: handle_record_state(frame.body, now_ns); break;
    case kMsgConfigState: handle_config_state(frame.body, now_ns); break;
    case kMsgCmdAck: handle_ack(frame.body, now_ns); break;
    default: ++stats_.unknown_messages; break;
    }
}

inline void UiClient::handle_hello_ack(std::span<const std::byte> body, std::int64_t now_ns) {
    ::terminal::ui::UiHelloAck ack;
    if (!ack.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        drop_session(now_ns, "bad ui hello ack", false);
        return;
    }
    if (ack.proto_version() != kProtoVersion) {
        fail_fatal("ui protocol version mismatch");
        return;
    }

    server_info_ = UiServerInfo{};
    server_info_.protocol_version = ack.proto_version();
    server_info_.capabilities = ack.capabilities();
    server_info_.protocol_rev = ack.protocol_rev();
    if (ack.has_config()) {
        server_info_.config.mqtt_broker = ack.config().mqtt_broker();
        server_info_.config.client_id = ack.config().client_id();
        server_info_.config.video_udp_port = ack.config().video_udp_port();
        server_info_.config.ipc_socket_path = ack.config().ipc_socket_path();
    }

    std::fill(has_downlink_.begin(), has_downlink_.end(), false);
    for (const auto& entry : ack.channels()) {
        if (entry.id() == 0 || entry.id() > kMaxChannelCount) {
            continue;
        }
        ChannelInfo info{};
        info.id = entry.id();
        info.topic = entry.topic();
        info.qos = entry.qos();
        info.sendable = entry.sendable();
        info.downlink = entry.downlink();
        if (info.downlink) {
            has_downlink_[info.id] = true;
        }
        server_info_.channels.push_back(std::move(info));
    }
    if (ack.has_record()) {
        record_ = ack.record();
        has_record_ = true;
    }

    session_->activate();
    state_ = State::Active;
    handshake_deadline_ns_ = 0;
    backoff_ns_ = config_.backoff_min_ns;
    last_error_.clear();
    ++stats_.handshakes;
    bump_version();
}

inline void UiClient::handle_data(std::span<const std::byte> body, std::int64_t /*now_ns*/) {
    ::terminal::ui::UiData message;
    if (!message.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    const auto channel = message.channel();
    if (channel == 0 || channel > kMaxChannelCount || !has_downlink_[channel]
        || message.payload().size() > kMaxPayloadBytes) {
        ++stats_.invalid_messages;
        return;
    }

    auto& slot = data_[channel];
    if (slot.has_data) {
        if (message.seq() <= slot.seq) {
            ++stats_.data_seq_anomalies;
        } else {
            const auto delta = message.seq() - slot.seq;
            if (delta > 1) {
                stats_.data_seq_gaps += delta - 1;
            }
            slot.seq = message.seq();
        }
    } else {
        slot.seq = message.seq();
    }
    slot.has_data = true;
    ++slot.updates;
    slot.t_recv_ns = message.t_recv_ns();
    slot.drops_since_last = message.drops_since_last();
    slot.payload_bytes = static_cast<std::uint32_t>(message.payload().size());
    if (slot.payload_bytes > 0) {
        std::memcpy(slot.payload.data(), message.payload().data(), slot.payload_bytes);
    }
    ++stats_.data_frames;
    bump_version();
}

inline void UiClient::handle_health(std::span<const std::byte> body, std::int64_t /*now_ns*/) {
    ::terminal::ui::UiHealth message;
    if (!message.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    health_ = std::move(message);
    has_health_ = true;
    ++stats_.health_frames;
    bump_version();
}

inline void
    UiClient::handle_record_state(std::span<const std::byte> body, std::int64_t /*now_ns*/) {
    ::terminal::ui::UiRecordState message;
    if (!message.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    record_ = std::move(message);
    has_record_ = true;
    ++stats_.record_states;
    bump_version();
}

inline void
    UiClient::handle_config_state(std::span<const std::byte> body, std::int64_t /*now_ns*/) {
    ::terminal::ui::UiConfigState message;
    if (!message.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    server_info_.config.mqtt_broker = message.mqtt_broker();
    server_info_.config.client_id = message.client_id();
    server_info_.config.video_udp_port = message.video_udp_port();
    server_info_.config.ipc_socket_path = message.ipc_socket_path();
    ++stats_.config_states;
    bump_version();
}

inline void UiClient::handle_ack(std::span<const std::byte> body, std::int64_t now_ns) {
    ::terminal::ui::UiCmdAck message;
    if (!message.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    const UiCommandAck ack{message.corr(), message.result(), now_ns};
    last_command_ack_ = ack;
    if (ack_queue_.size() >= kUiClientAckQueueCapacity) {
        ack_queue_.pop_front();
    }
    ack_queue_.push_back(ack);
    ++stats_.command_acks;
    bump_version();
}

inline core::Result<std::uint32_t> UiClient::enqueue_command(
    CommandOp op, std::uint32_t channel, std::span<const std::byte> payload) {
    if (state_ != State::Active || !session_.has_value()) {
        return tl::make_unexpected(core::make_error(core::ErrorCode::Closed, "ui not active"));
    }

    const std::uint32_t corr = next_corr_ == 0 ? 1U : next_corr_;
    ::terminal::ui::UiCmd command;
    command.set_corr(corr);
    command.set_op(static_cast<std::uint32_t>(op));
    command.set_channel(channel);
    if (!payload.empty()) {
        command.set_payload(payload.data(), payload.size());
    }
    if (auto result = enqueue_message(kMsgCmd, command); !result) {
        return tl::make_unexpected(result.error());
    }
    next_corr_ = corr + 1;
    if (next_corr_ == 0) {
        next_corr_ = 1;
    }
    return corr;
}

inline core::Result<std::uint32_t> UiClient::start_record() {
    return enqueue_command(CommandOp::StartRecord, 0, {});
}

inline core::Result<std::uint32_t> UiClient::stop_record() {
    return enqueue_command(CommandOp::StopRecord, 0, {});
}

inline core::Result<std::uint32_t>
    UiClient::publish(std::uint32_t channel, std::span<const std::byte> payload) {
    const auto* info = find_channel(channel);
    if (info == nullptr || !info->sendable) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::InvalidArgument, "channel not sendable"));
    }
    if (payload.empty()) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::InvalidArgument, "empty publish payload"));
    }
    return enqueue_command(CommandOp::Publish, channel, payload);
}

inline core::Result<std::uint32_t> UiClient::update_config(const ConfigPatch& patch) {
    if (patch.empty()) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::InvalidArgument, "empty config patch"));
    }
    ::terminal::ui::UiUpdateConfig message;
    if (patch.mqtt_broker.has_value()) {
        message.set_mqtt_broker(*patch.mqtt_broker);
    }
    if (patch.client_id.has_value()) {
        message.set_client_id(*patch.client_id);
    }
    if (patch.video_udp_port.has_value()) {
        message.set_video_udp_port(*patch.video_udp_port);
    }
    if (patch.ipc_socket_path.has_value()) {
        message.set_ipc_socket_path(*patch.ipc_socket_path);
    }
    std::string serialized;
    if (!message.SerializeToString(&serialized)) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Protocol, "update config serialize failed"));
    }
    // protobuf 字节缓冲区边界强转为 byte span。
    const auto* data = reinterpret_cast<const std::byte*>(serialized.data());
    return enqueue_command(
        CommandOp::UpdateConfig, 0, std::span<const std::byte>{data, serialized.size()});
}

} // namespace terminal::ui
