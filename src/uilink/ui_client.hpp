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
#include "teleop_ipc/seqpacket.hpp"
#include "teleop_ipc/session.hpp"
#include "ui_link.hpp"
#include "ui_link.pb.h"

namespace teleop::ui {

// 前端侧展示链路客户端。非 Qt、单线程：poll() 由前端主事件循环驱动。
// 连接/握手/接收/命令发送都在调用线程完成，便于单元测试。
inline constexpr std::size_t kUiClientTxQueueCapacity = 16;

struct UiClientConfig {
    std::string socket_path;
    std::string ui_version{"teleop-client"};
    std::int64_t handshake_timeout_ns{2'000'000'000};
    std::int64_t backoff_min_ns{100'000'000};
    std::int64_t backoff_max_ns{2'000'000'000};

    // 测试注入用；为空时按 socket_path 连接。
    using ConnectFn = std::function<core::Result<link::Socket>()>;
    ConnectFn connect{};
};

struct UiServerInfo {
    std::uint32_t protocol_version{0};
    std::uint64_t capabilities{0};
    std::string protocol_rev;
    std::string client_id;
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

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] const UiClientConfig& config() const noexcept { return config_; }
    [[nodiscard]] const UiServerInfo& server_info() const noexcept { return server_info_; }
    [[nodiscard]] const UiClientDataChannel& data(std::uint32_t channel) const noexcept {
        return data_[channel];
    }
    [[nodiscard]] const ::teleop::ui::UiHealth& health() const noexcept { return health_; }
    [[nodiscard]] bool has_health() const noexcept { return has_health_; }
    [[nodiscard]] const ::teleop::ui::UiRecordState& record() const noexcept { return record_; }
    [[nodiscard]] bool has_record() const noexcept { return has_record_; }
    [[nodiscard]] const UiClientStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::string& last_error() const noexcept { return last_error_; }
    [[nodiscard]] std::uint64_t version() const noexcept { return version_; }
    [[nodiscard]] std::optional<UiCommandAck> last_command_ack() const noexcept {
        return last_command_ack_;
    }

    // 命令只负责入队，真正的 send 由下一次 poll() 完成。
    core::Result<void> start_record();
    core::Result<void> stop_record();
    core::Result<void> publish(std::uint32_t channel, std::span<const std::byte> payload);
    core::Result<void> set_client_id(std::string_view client_id);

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
    void handle_ack(std::span<const std::byte> body, std::int64_t now_ns);
    core::Result<void> enqueue_command(
        std::uint32_t op, std::uint32_t channel, std::span<const std::byte> payload);
    void bump_version() noexcept { ++version_; }
    [[nodiscard]] const ChannelInfo* find_channel(std::uint32_t channel) const noexcept;

    UiClientConfig config_;
    State state_{State::Disconnected};
    std::optional<link::Session> session_;

    UiServerInfo server_info_;
    std::array<bool, kMaxChannelCount + 1> has_downlink_{};
    std::array<UiClientDataChannel, kMaxChannelCount + 1> data_{};
    ::teleop::ui::UiHealth health_{};
    bool has_health_{false};
    ::teleop::ui::UiRecordState record_{};
    bool has_record_{false};
    std::optional<UiCommandAck> last_command_ack_;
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
    health_ = ::teleop::ui::UiHealth{};
    has_health_ = false;
    record_ = ::teleop::ui::UiRecordState{};
    has_record_ = false;
    last_command_ack_.reset();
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
    ::teleop::ui::UiHello hello;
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
    switch (frame.header.msg_type) {
    case kMsgHelloAck:
        if (state_ != State::Handshaking) {
            ++stats_.unknown_messages;
            return;
        }
        handle_hello_ack(frame.body, now_ns);
        return;
    case kMsgData:
        if (state_ != State::Active) {
            ++stats_.unknown_messages;
            return;
        }
        handle_data(frame.body, now_ns);
        return;
    case kMsgHealth:
        if (state_ != State::Active) {
            ++stats_.unknown_messages;
            return;
        }
        handle_health(frame.body, now_ns);
        return;
    case kMsgRecordState:
        if (state_ != State::Active) {
            ++stats_.unknown_messages;
            return;
        }
        handle_record_state(frame.body, now_ns);
        return;
    case kMsgCmdAck:
        if (state_ != State::Active) {
            ++stats_.unknown_messages;
            return;
        }
        handle_ack(frame.body, now_ns);
        return;
    default: ++stats_.unknown_messages; return;
    }
}

inline void UiClient::handle_hello_ack(std::span<const std::byte> body, std::int64_t now_ns) {
    ::teleop::ui::UiHelloAck ack;
    if (!ack.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        drop_session(now_ns, "bad hello ack", false);
        return;
    }
    if (ack.proto_version() != kProtoVersion) {
        ++stats_.invalid_messages;
        drop_session(now_ns, "ui protocol version mismatch", true);
        return;
    }

    server_info_ = UiServerInfo{};
    server_info_.protocol_version = ack.proto_version();
    server_info_.capabilities = ack.capabilities();
    server_info_.protocol_rev = ack.protocol_rev();
    server_info_.client_id = ack.client_id();
    server_info_.channels.reserve(static_cast<std::size_t>(ack.channels_size()));

    std::array<bool, kMaxChannelCount + 1> seen{};
    for (const auto& channel : ack.channels()) {
        if (channel.id() == 0 || channel.id() > kMaxChannelCount || channel.topic().empty()
            || seen[channel.id()]) {
            continue;
        }
        seen[channel.id()] = true;
        has_downlink_[channel.id()] = channel.downlink();
        server_info_.channels.push_back(ChannelInfo{
            channel.id(), channel.topic(), channel.qos(), channel.sendable(), channel.downlink()});
    }
    if (ack.has_record()) {
        record_ = ack.record();
        has_record_ = true;
    }
    if (!session_.has_value()) {
        return;
    }
    session_->activate();
    state_ = State::Active;
    handshake_deadline_ns_ = 0;
    backoff_ns_ = config_.backoff_min_ns;
    last_error_.clear();
    ++stats_.handshakes;
    bump_version();
}

inline void UiClient::handle_data(std::span<const std::byte> body, std::int64_t now_ns) {
    (void)now_ns;
    ::teleop::ui::UiData data;
    if (!data.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    const auto channel = data.channel();
    if (channel < kFirstDownlinkChannel || channel > kLastDownlinkChannel
        || !has_downlink_[channel]) {
        ++stats_.invalid_messages;
        return;
    }
    if (data.payload().size() > kMaxPayloadBytes) {
        ++stats_.invalid_messages;
        return;
    }

    auto& slot = data_[channel];
    if (slot.has_data) {
        if (data.seq() > slot.seq + 1) {
            stats_.data_seq_gaps += data.seq() - slot.seq - 1;
        } else if (data.seq() <= slot.seq) {
            ++stats_.data_seq_anomalies;
        }
    }
    slot.has_data = true;
    slot.seq = data.seq();
    slot.t_recv_ns = data.t_recv_ns();
    slot.drops_since_last = data.drops_since_last();
    slot.payload_bytes = static_cast<std::uint32_t>(data.payload().size());
    if (!data.payload().empty()) {
        std::memcpy(slot.payload.data(), data.payload().data(), data.payload().size());
    }
    ++slot.updates;
    ++stats_.data_frames;
    bump_version();
}

inline void UiClient::handle_health(std::span<const std::byte> body, std::int64_t now_ns) {
    (void)now_ns;
    ::teleop::ui::UiHealth health;
    if (!health.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    health_ = std::move(health);
    has_health_ = true;
    ++stats_.health_frames;
    bump_version();
}

inline void UiClient::handle_record_state(std::span<const std::byte> body, std::int64_t now_ns) {
    (void)now_ns;
    ::teleop::ui::UiRecordState record;
    if (!record.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    record_ = std::move(record);
    has_record_ = true;
    ++stats_.record_states;
    bump_version();
}

inline void UiClient::handle_ack(std::span<const std::byte> body, std::int64_t now_ns) {
    ::teleop::ui::UiCmdAck ack;
    if (!ack.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
        ++stats_.invalid_messages;
        return;
    }
    last_command_ack_ = UiCommandAck{ack.corr(), ack.result(), now_ns};
    ++stats_.command_acks;
    bump_version();
}

inline core::Result<void> UiClient::enqueue_command(
    std::uint32_t op, std::uint32_t channel, std::span<const std::byte> payload) {
    if (state_ != State::Active) {
        return tl::make_unexpected(core::make_error(core::ErrorCode::Closed, "ui link not active"));
    }
    ::teleop::ui::UiCmd command;
    command.set_corr(next_corr_);
    command.set_op(op);
    if (channel != 0) {
        command.set_channel(channel);
    }
    if (!payload.empty()) {
        command.set_payload(payload.data(), payload.size());
    }
    auto result = enqueue_message(kMsgCmd, command);
    if (result) {
        ++next_corr_;
        if (next_corr_ == 0) {
            next_corr_ = 1;
        }
    }
    return result;
}

inline core::Result<void> UiClient::start_record() {
    return enqueue_command(
        static_cast<std::uint32_t>(CommandOp::StartRecord), 0, std::span<const std::byte>{});
}

inline core::Result<void> UiClient::stop_record() {
    return enqueue_command(
        static_cast<std::uint32_t>(CommandOp::StopRecord), 0, std::span<const std::byte>{});
}

inline core::Result<void>
    UiClient::publish(std::uint32_t channel, std::span<const std::byte> payload) {
    const auto* definition = find_channel(channel);
    if (definition == nullptr || !definition->sendable) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::InvalidArgument, "ui channel not sendable"));
    }
    if (payload.empty()) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::InvalidArgument, "ui command payload empty"));
    }
    return enqueue_command(static_cast<std::uint32_t>(CommandOp::Publish), channel, payload);
}

inline core::Result<void> UiClient::set_client_id(std::string_view client_id) {
    if (client_id.empty()) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::InvalidArgument, "client id empty"));
    }
    ::teleop::ui::UiSetClientId request;
    request.set_client_id(std::string{client_id});
    auto encoded = request.ByteSizeLong();
    std::array<std::byte, 256> payload{};
    if (encoded > payload.size()) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::TooLarge, "client id too large"));
    }
    if (encoded > 0 && !request.SerializeToArray(payload.data(), static_cast<int>(encoded))) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Protocol, "client id serialize failed"));
    }
    return enqueue_command(
        static_cast<std::uint32_t>(CommandOp::SetClientId), 0,
        std::span<const std::byte>{payload.data(), static_cast<std::size_t>(encoded)});
}

} // namespace teleop::ui
