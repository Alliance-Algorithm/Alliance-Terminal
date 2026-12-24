#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "core/log.hpp"
#include "terminal_ipc/seqpacket.hpp"
#include "terminal_ipc/session.hpp"
#include "ui_link.pb.h"
#include "uilink/ui_link.hpp"

namespace terminal::ui {

// 单 UI 展示服务：监听 ui.sock、握手、下行单槽、健康度、录制状态、配置状态和 UI_CMD。
// 除 publish_downlink() 可由 MQTT 回调线程调用外，其余方法都在主循环线程调用。
class UiServer {
public:
    explicit UiServer(ServerConfig config)
        : config_{std::move(config)} {
        if (config_.now_ns == nullptr) {
            config_.now_ns = &core::now_ns;
        }
        config_.health_hz = std::clamp(config_.health_hz, 1, 10);
        if (config_.channels.size() > kMaxChannelCount) {
            config_.channels.resize(kMaxChannelCount);
        }

        std::array<bool, kMaxChannelCount + 1> seen{};
        for (const auto& channel : config_.channels) {
            if (channel.id == 0 || channel.id > kMaxChannelCount || channel.topic.empty()
                || seen[channel.id]) {
                continue;
            }
            seen[channel.id] = true;
            channels_[channel.id] = channel;
            has_channel_[channel.id] = true;
            if (channel.sendable) {
                has_sendable_ = true;
            }
        }
    }

    ~UiServer() { close(); }

    UiServer(const UiServer&) = delete;
    UiServer& operator=(const UiServer&) = delete;
    UiServer(UiServer&&) = delete;
    UiServer& operator=(UiServer&&) = delete;

    void set_command_sink(CommandSink* sink) noexcept { sink_ = sink; }

    // 创建 ui.sock；失败时 node 继续运行（仅无 UI 链路）。
    bool open() {
        if (listener_.has_value()) {
            return true;
        }
        if (config_.socket_path.empty()) {
            core::log_error(core::kLogUi, "open failed reason=empty_socket_path");
            return false;
        }

        std::error_code ec;
        const std::filesystem::path path{config_.socket_path};
        const auto parent = path.parent_path();
        if (!parent.empty()) {
            const bool created = std::filesystem::create_directories(parent, ec);
            if (ec) {
                core::log_error(
                    core::kLogUi, "open failed path={} reason=mkdir errno={}", config_.socket_path,
                    ec.value());
                return false;
            }
            // 只收紧自己新建的目录，避免改坏 /tmp 等共享目录权限。
            if (created) {
                (void)::chmod(parent.c_str(), 0700);
            }
        }

        auto address = link::UnixAddress::path(config_.socket_path);
        if (!address) {
            core::log_error(core::kLogUi, "open failed reason=bad_socket_path");
            return false;
        }

        struct stat existing {};
        if (::lstat(config_.socket_path.c_str(), &existing) == 0) {
            if (!S_ISSOCK(existing.st_mode)) {
                core::log_error(
                    core::kLogUi, "open failed path={} reason=not_a_socket", config_.socket_path);
                return false;
            }
            auto probe = link::Socket::connect(*address);
            if (probe) {
                core::log_error(
                    core::kLogUi, "open failed path={} reason=socket_in_use", config_.socket_path);
                return false;
            }
            if (probe.error().sys_errno != ECONNREFUSED && probe.error().sys_errno != ENOENT) {
                core::log_error(
                    core::kLogUi, "open failed path={} reason=probe errno={}", config_.socket_path,
                    probe.error().sys_errno);
                return false;
            }
            if (::unlink(config_.socket_path.c_str()) != 0) {
                core::log_error(
                    core::kLogUi, "open failed path={} reason=unlink errno={}", config_.socket_path,
                    errno);
                return false;
            }
        } else if (errno != ENOENT) {
            core::log_error(
                core::kLogUi, "open failed path={} reason=stat errno={}", config_.socket_path,
                errno);
            return false;
        }

        auto listener = link::Listener::open(*address, 2);
        if (!listener) {
            core::log_error(
                core::kLogUi, "open failed path={} reason={} errno={}", config_.socket_path,
                link::error_code_name(listener.error().code), listener.error().sys_errno);
            return false;
        }
        (void)::chmod(config_.socket_path.c_str(), 0600);
        listener_.emplace(std::move(*listener));
        owns_socket_ = true;
        core::log_info(core::kLogUi, "listening path={}", config_.socket_path);
        return true;
    }

    void close() {
        close_active("shutdown");
        close_pending("shutdown");
        if (listener_.has_value()) {
            listener_->close();
            listener_.reset();
        }
        if (owns_socket_) {
            (void)::unlink(config_.socket_path.c_str());
            owns_socket_ = false;
        }
    }

    // 主循环每个 tick 调用；accept/recv/send 全部非阻塞。
    void poll(std::int64_t now_ns) {
        if (!listener_.has_value()) {
            return;
        }
        accept_connections(now_ns);
        if (pending_.has_value()) {
            poll_pending(now_ns);
        }
        if (active_.has_value()) {
            (void)flush_control();
            if (active_.has_value()) {
                receive_active(now_ns);
            }
            if (active_.has_value()) {
                (void)flush_control();
            }
            if (active_.has_value() && control_queue_.empty()) {
                drain_data(now_ns);
            }
        }
    }

    // MQTT 回调线程：只写单槽；无 active UI 时不缓存。
    void publish_downlink(
        std::uint32_t topic_id, std::span<const std::byte> payload, std::int64_t t_recv_ns) {
        if (topic_id < kFirstDownlinkChannel || topic_id > kLastDownlinkChannel
            || !has_channel_[topic_id] || !channels_[topic_id].downlink) {
            return;
        }
        last_data_ns_.store(t_recv_ns, std::memory_order_relaxed);
        if (payload.size() > kMaxPayloadBytes) {
            oversize_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (!stream_active_.load(std::memory_order_acquire)) {
            return;
        }

        std::lock_guard lock{slot_mutex_};
        if (!stream_active_.load(std::memory_order_relaxed)) {
            return;
        }
        auto& slot = slots_[topic_id];
        if (slot.has) {
            ++slot.overwritten;
        }
        slot.size = static_cast<std::uint32_t>(payload.size());
        slot.t_recv_ns = t_recv_ns;
        if (!payload.empty()) {
            std::copy(payload.begin(), payload.end(), slot.payload.begin());
        }
        slot.has = true;
    }

    void set_health(const ::terminal::ui::UiHealth& health) {
        health_ = health;
        if (active_.has_value()) {
            (void)send_control(kMsgHealth, health, true);
        }
    }

    void set_record_state(const ::terminal::ui::UiRecordState& state) {
        if (record_state_.active() == state.active()
            && record_state_.session_dir() == state.session_dir()
            && record_state_.error() == state.error()
            && record_state_.disk_warning() == state.disk_warning()) {
            return;
        }
        record_state_ = state;
        if (active_.has_value()) {
            (void)send_control(kMsgRecordState, record_state_, false);
        }
    }

    void set_config_state(const ConfigSnapshot& snapshot) {
        const bool changed = !(config_.config_state == snapshot);
        config_.config_state = snapshot;
        if (health_.has_value()) {
            health_->set_client_id(config_.config_state.client_id);
        }
        if (changed && active_.has_value()) {
            (void)send_control(kMsgConfigState, build_config_state(), false);
        }
    }

    void set_protocol_rev(std::string_view protocol_rev) {
        config_.protocol_rev.assign(protocol_rev.begin(), protocol_rev.end());
    }

    bool finish_deferred_ack(CommandResult result) {
        if (!pending_ack_corr_.has_value()) {
            return false;
        }
        const auto corr = *pending_ack_corr_;
        pending_ack_corr_.reset();
        if (active_.has_value()) {
            (void)send_ack(corr, result);
        }
        return true;
    }

    [[nodiscard]] bool has_deferred_ack() const noexcept { return pending_ack_corr_.has_value(); }

    [[nodiscard]] std::size_t queue_depth() const {
        std::lock_guard lock{slot_mutex_};
        std::size_t count = 0;
        for (std::uint32_t id = kFirstDownlinkChannel; id <= kLastDownlinkChannel; ++id) {
            if (slots_[id].has) {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] std::int64_t last_data_ns() const noexcept {
        return last_data_ns_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] const ServerConfig& config() const noexcept { return config_; }

    [[nodiscard]] Stats stats() const {
        Stats out = stats_;
        out.tx_dropped += tx_dropped_atomic_.load(std::memory_order_relaxed);
        out.oversize = oversize_.load(std::memory_order_relaxed);
        return out;
    }

private:
    struct Slot {
        std::array<std::byte, kMaxPayloadBytes> payload{};
        std::uint32_t size{0};
        std::int64_t t_recv_ns{0};
        std::uint64_t overwritten{0};
        bool has{false};
    };

    struct DataFrame {
        std::array<std::byte, kMaxPayloadBytes> payload{};
        std::uint32_t size{0};
        std::int64_t t_recv_ns{0};
        std::uint64_t drops{0};
    };

    struct ControlMessage {
        std::uint8_t type{0};
        std::vector<std::byte> body;
    };

    static constexpr std::size_t kControlQueueCapacity = 64;

    void accept_connections(std::int64_t now_ns) {
        for (int i = 0; i < 4; ++i) {
            auto socket = listener_->accept();
            if (!socket) {
                if (socket.error().code != link::ErrorCode::WouldBlock) {
                    core::log_warn(
                        core::kLogUi, "accept failed reason={} errno={}",
                        link::error_code_name(socket.error().code), socket.error().sys_errno);
                }
                return;
            }

            auto cred = socket->peer_cred();
            if (!cred) {
                ++stats_.rejected_connections;
                socket->close();
                continue;
            }
            if (config_.allowed_peer_uid >= 0
                && static_cast<uid_t>(config_.allowed_peer_uid) != cred->uid) {
                ++stats_.rejected_connections;
                core::log_warn(
                    core::kLogUi, "rejected peer_uid={} expected={}", cred->uid,
                    config_.allowed_peer_uid);
                socket->close();
                continue;
            }
            if (active_.has_value() || pending_.has_value()) {
                ++stats_.rejected_connections;
                core::log_warn(core::kLogUi, "rejected reason=ui_busy");
                socket->close();
                continue;
            }

            link::SessionOptions options{};
            options.role = link::Role::Acceptor;
            options.now_ns = config_.now_ns;
            pending_.emplace(std::move(*socket), options);
            pending_->begin_handshake();
            handshake_deadline_ns_ =
                now_ns + static_cast<std::int64_t>(kHandshakeTimeoutMs) * 1'000'000;
            ++stats_.accepted_connections;
            core::log_info(core::kLogUi, "accepted peer_uid={} pid={}", cred->uid, cred->pid);
            return;
        }
    }

    void poll_pending(std::int64_t now_ns) {
        for (int i = 0; i < 4; ++i) {
            auto frame = pending_->recv(rx_buffer_);
            if (!frame) {
                if (frame.error().code == link::ErrorCode::WouldBlock) {
                    break;
                }
                close_pending("recv failed");
                return;
            }
            if (frame->header.msg_type != kMsgHello) {
                ++stats_.rx_unknown;
                close_pending("expected hello");
                return;
            }

            ::terminal::ui::UiHello hello;
            if (!hello.ParseFromArray(frame->body.data(), static_cast<int>(frame->body.size()))) {
                close_pending("bad hello");
                return;
            }
            if (hello.proto_version() != kProtoVersion) {
                (void)send_pending_message(kMsgHelloAck, build_hello_ack());
                close_pending("proto version mismatch");
                return;
            }
            if (!send_pending_message(kMsgHelloAck, build_hello_ack())) {
                close_pending("hello ack failed");
                return;
            }

            active_.emplace(std::move(*pending_));
            pending_.reset();
            active_->activate();
            // reset 必须在放开 MQTT 回调写槽之前完成，避免握手窗口内丢帧。
            reset_stream();
            stream_active_.store(true, std::memory_order_release);
            ++stats_.handshakes;
            core::log_info(core::kLogUi, "ui active version={}", hello.ui_version());
            if (health_.has_value()) {
                (void)send_control(kMsgHealth, *health_, true);
            }
            return;
        }

        if (now_ns >= handshake_deadline_ns_) {
            ++stats_.handshake_timeouts;
            close_pending("handshake timeout");
        }
    }

    void receive_active(std::int64_t now_ns) {
        for (int i = 0; i < 32; ++i) {
            if (control_queue_.size() >= kControlQueueCapacity) {
                break;
            }
            auto frame = active_->recv(rx_buffer_);
            if (!frame) {
                if (frame.error().code == link::ErrorCode::WouldBlock) {
                    return;
                }
                close_active("recv failed");
                return;
            }
            if (frame->header.msg_type != kMsgCmd) {
                ++stats_.rx_unknown;
                continue;
            }

            ::terminal::ui::UiCmd command;
            if (!command.ParseFromArray(frame->body.data(), static_cast<int>(frame->body.size()))) {
                close_active("bad command");
                return;
            }
            handle_command(command, now_ns);
            if (!active_.has_value()) {
                return;
            }
        }
    }

    void handle_command(const ::terminal::ui::UiCmd& command, std::int64_t now_ns) {
        ++stats_.rx_commands;
        const auto corr = command.corr();
        const auto op = static_cast<CommandOp>(command.op());
        if (sink_ == nullptr) {
            (void)send_ack(corr, CommandResult::Internal);
            return;
        }

        switch (op) {
        case CommandOp::StartRecord:
            (void)send_ack(corr, sink_->on_start_record(now_ns).result);
            return;
        case CommandOp::StopRecord:
            (void)send_ack(corr, sink_->on_stop_record(now_ns).result);
            return;
        case CommandOp::Publish: {
            const auto channel = command.channel();
            if (channel == 0 || channel > kMaxChannelCount || !has_channel_[channel]
                || !channels_[channel].sendable) {
                (void)send_ack(corr, CommandResult::NotSendable);
                return;
            }
            if (command.payload().empty()) {
                (void)send_ack(corr, CommandResult::BadRequest);
                return;
            }
            // protobuf 字节缓冲区边界强转为 byte span。
            const auto* data = reinterpret_cast<const std::byte*>(command.payload().data());
            const auto result = sink_->on_publish(
                channel, std::span<const std::byte>{data, command.payload().size()}, now_ns);
            (void)send_ack(corr, result.result);
            return;
        }
        case CommandOp::UpdateConfig: {
            if (pending_ack_corr_.has_value()) {
                (void)send_ack(corr, CommandResult::Busy);
                return;
            }
            ::terminal::ui::UiUpdateConfig request;
            if (command.payload().empty()
                || !request.ParseFromArray(
                    command.payload().data(), static_cast<int>(command.payload().size()))) {
                (void)send_ack(corr, CommandResult::BadRequest);
                return;
            }
            ConfigPatch patch{};
            if (request.has_mqtt_broker()) {
                patch.mqtt_broker = request.mqtt_broker();
            }
            if (request.has_client_id()) {
                patch.client_id = request.client_id();
            }
            if (request.has_video_udp_port()) {
                patch.video_udp_port = request.video_udp_port();
            }
            if (request.has_ipc_socket_path()) {
                patch.ipc_socket_path = request.ipc_socket_path();
            }
            if (patch.empty()) {
                (void)send_ack(corr, CommandResult::BadRequest);
                return;
            }
            const auto result = sink_->on_update_config(patch, now_ns);
            if (result.deferred) {
                pending_ack_corr_ = corr;
                return;
            }
            (void)send_ack(corr, result.result);
            return;
        }
        default: (void)send_ack(corr, CommandResult::BadRequest); return;
        }
    }

    [[nodiscard]] ::terminal::ui::UiConfigState build_config_state() const {
        ::terminal::ui::UiConfigState state;
        state.set_mqtt_broker(config_.config_state.mqtt_broker);
        state.set_client_id(config_.config_state.client_id);
        state.set_video_udp_port(config_.config_state.video_udp_port);
        state.set_ipc_socket_path(config_.config_state.ipc_socket_path);
        return state;
    }

    [[nodiscard]] ::terminal::ui::UiHelloAck build_hello_ack() const {
        ::terminal::ui::UiHelloAck ack;
        ack.set_proto_version(kProtoVersion);
        ack.set_capabilities(capabilities());
        ack.set_protocol_rev(config_.protocol_rev);
        *ack.mutable_config() = build_config_state();
        *ack.mutable_record() = record_state_;
        for (std::uint32_t id = 1; id <= kMaxChannelCount; ++id) {
            if (!has_channel_[id]) {
                continue;
            }
            auto* channel = ack.add_channels();
            channel->set_id(channels_[id].id);
            channel->set_topic(channels_[id].topic);
            channel->set_qos(channels_[id].qos);
            channel->set_sendable(channels_[id].sendable);
            channel->set_downlink(channels_[id].downlink);
        }
        return ack;
    }

    [[nodiscard]] std::uint64_t capabilities() const {
        std::uint64_t caps = kCapData | kCapHealth | kCapUpdateConfig;
        if (has_sendable_) {
            caps |= kCapPublish;
        }
        if (config_.record_control) {
            caps |= kCapRecord;
        }
        return caps;
    }

    bool send_ack(std::uint32_t corr, CommandResult result) {
        ::terminal::ui::UiCmdAck ack;
        ack.set_corr(corr);
        ack.set_result(static_cast<std::uint32_t>(result));
        return send_control(kMsgCmdAck, ack, false);
    }

    template <typename Message>
    bool send_control(std::uint8_t msg_type, const Message& message, bool droppable) {
        if (!active_.has_value()) {
            return false;
        }
        if (droppable) {
            if (!control_queue_.empty()) {
                tx_dropped_atomic_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            return send_direct(msg_type, message);
        }

        const auto size = message.ByteSizeLong();
        if (size > link::kMaxBodyBytes) {
            close_active("control message too large");
            return false;
        }
        if (control_queue_.size() >= kControlQueueCapacity) {
            close_active("control queue full");
            return false;
        }

        ControlMessage entry;
        entry.type = msg_type;
        entry.body.resize(static_cast<std::size_t>(size));
        if (size > 0
            && !message.SerializeToArray(entry.body.data(), static_cast<int>(entry.body.size()))) {
            close_active("control serialize failed");
            return false;
        }
        control_queue_.push_back(std::move(entry));
        return true;
    }

    template <typename Message>
    bool send_direct(std::uint8_t msg_type, const Message& message) {
        const auto size = message.ByteSizeLong();
        if (size > tx_body_.size()) {
            close_active("health message too large");
            return false;
        }
        if (size > 0
            && !message.SerializeToArray(tx_body_.data(), static_cast<int>(tx_body_.size()))) {
            close_active("health serialize failed");
            return false;
        }

        auto prepared = active_->prepare(
            msg_type, std::span<const std::byte>{tx_body_.data(), static_cast<std::size_t>(size)},
            tx_frame_);
        if (!prepared) {
            close_active("health prepare failed");
            return false;
        }
        auto sent = active_->send_prepared(std::span<const std::byte>{tx_frame_.data(), *prepared});
        if (!sent) {
            if (sent.error().code == link::ErrorCode::WouldBlock) {
                tx_dropped_atomic_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            close_active("health send failed");
            return false;
        }
        ++stats_.tx_health;
        return true;
    }

    bool flush_control() {
        while (active_.has_value() && !control_queue_.empty()) {
            auto& message = control_queue_.front();
            if (!control_prepared_size_.has_value()) {
                auto prepared = active_->prepare(
                    message.type,
                    std::span<const std::byte>{message.body.data(), message.body.size()},
                    tx_frame_);
                if (!prepared) {
                    close_active("control prepare failed");
                    return false;
                }
                control_prepared_size_ = *prepared;
            }
            auto sent = active_->send_prepared(
                std::span<const std::byte>{tx_frame_.data(), *control_prepared_size_});
            if (!sent) {
                if (sent.error().code == link::ErrorCode::WouldBlock) {
                    return false;
                }
                close_active("control send failed");
                return false;
            }
            switch (message.type) {
            case kMsgHealth: ++stats_.tx_health; break;
            case kMsgRecordState: ++stats_.tx_record_state; break;
            case kMsgConfigState: ++stats_.tx_config_state; break;
            case kMsgCmdAck: ++stats_.tx_acks; break;
            default: break;
            }
            control_queue_.pop_front();
            control_prepared_size_.reset();
        }
        return active_.has_value();
    }

    template <typename Message>
    bool send_pending_message(std::uint8_t msg_type, const Message& message) {
        if (!pending_.has_value()) {
            return false;
        }
        const auto size = message.ByteSizeLong();
        if (size > tx_body_.size()) {
            return false;
        }
        if (size > 0
            && !message.SerializeToArray(tx_body_.data(), static_cast<int>(tx_body_.size()))) {
            return false;
        }
        auto prepared = pending_->prepare(
            msg_type, std::span<const std::byte>{tx_body_.data(), static_cast<std::size_t>(size)},
            tx_frame_);
        if (!prepared) {
            return false;
        }
        auto sent =
            pending_->send_prepared(std::span<const std::byte>{tx_frame_.data(), *prepared});
        return sent.has_value();
    }

    enum class SendOutcome : std::uint8_t {
        Sent,
        WouldBlock,
        Dropped,
        Closed,
    };

    void drain_data(std::int64_t now_ns) {
        (void)now_ns;
        std::size_t frames = 0;
        std::size_t bytes = 0;
        constexpr std::uint32_t kDownlinkCount = kLastDownlinkChannel - kFirstDownlinkChannel + 1;
        // 按轮询游标遍历 23 路下行，避免单次预算耗尽时高编号通道长期饥饿。
        const std::uint32_t start = next_drain_channel_;
        for (std::uint32_t offset = 0; offset < kDownlinkCount; ++offset) {
            if (frames >= kMaxUiDataFramesPerPoll || bytes >= kMaxUiDataBytesPerPoll) {
                break;
            }
            const std::uint32_t id =
                kFirstDownlinkChannel + ((start - kFirstDownlinkChannel + offset) % kDownlinkCount);
            DataFrame frame;
            {
                std::lock_guard lock{slot_mutex_};
                auto& slot = slots_[id];
                if (!slot.has) {
                    continue;
                }
                frame.size = slot.size;
                frame.t_recv_ns = slot.t_recv_ns;
                frame.drops = slot.overwritten + pending_drops_[id];
                slot.overwritten = 0;
                slot.has = false;
                slot.size = 0;
                pending_drops_[id] = 0;
                if (frame.size > 0) {
                    std::copy_n(slot.payload.begin(), frame.size, frame.payload.begin());
                }
            }
            const auto outcome = send_data(id, frame);
            if (outcome == SendOutcome::Closed || !active_.has_value()) {
                return;
            }
            if (outcome == SendOutcome::WouldBlock) {
                // 发送缓冲暂满：若槽位尚未被新帧覆盖则放回，避免低频状态帧永久丢失，并本轮停止继续发。
                std::lock_guard lock{slot_mutex_};
                auto& slot = slots_[id];
                if (!slot.has) {
                    slot.size = frame.size;
                    slot.t_recv_ns = frame.t_recv_ns;
                    slot.overwritten += frame.drops;
                    if (frame.size > 0) {
                        std::copy_n(frame.payload.begin(), frame.size, slot.payload.begin());
                    }
                    slot.has = true;
                } else {
                    slot.overwritten += frame.drops + 1;
                    tx_dropped_atomic_.fetch_add(1, std::memory_order_relaxed);
                }
                next_drain_channel_ = id;
                return;
            }
            if (outcome == SendOutcome::Sent) {
                ++frames;
                bytes += frame.size;
                next_drain_channel_ =
                    kFirstDownlinkChannel + ((id - kFirstDownlinkChannel + 1) % kDownlinkCount);
            }
        }
    }

    SendOutcome send_data(std::uint32_t channel, const DataFrame& frame) {
        ::terminal::ui::UiData data;
        data.set_channel(channel);
        data.set_seq(seq_[channel] + 1);
        data.set_t_recv_ns(frame.t_recv_ns);
        data.set_drops_since_last(frame.drops);
        if (frame.size > 0) {
            data.set_payload(frame.payload.data(), frame.size);
        }

        const auto size = data.ByteSizeLong();
        if (size > tx_body_.size()
            || !data.SerializeToArray(tx_body_.data(), static_cast<int>(tx_body_.size()))) {
            pending_drops_[channel] += frame.drops + 1;
            tx_dropped_atomic_.fetch_add(1, std::memory_order_relaxed);
            return SendOutcome::Dropped;
        }
        auto prepared = active_->prepare(
            kMsgData, std::span<const std::byte>{tx_body_.data(), static_cast<std::size_t>(size)},
            tx_frame_);
        if (!prepared) {
            if (prepared.error().code == link::ErrorCode::TooLarge) {
                pending_drops_[channel] += frame.drops + 1;
                tx_dropped_atomic_.fetch_add(1, std::memory_order_relaxed);
                return SendOutcome::Dropped;
            }
            close_active("data prepare failed");
            return SendOutcome::Closed;
        }
        auto sent = active_->send_prepared(std::span<const std::byte>{tx_frame_.data(), *prepared});
        if (!sent) {
            if (sent.error().code == link::ErrorCode::WouldBlock) {
                return SendOutcome::WouldBlock;
            }
            close_active("data send failed");
            return SendOutcome::Closed;
        }
        ++seq_[channel];
        ++stats_.tx_data;
        return SendOutcome::Sent;
    }

    void reset_stream() {
        std::lock_guard lock{slot_mutex_};
        for (auto& slot : slots_) {
            slot = Slot{};
        }
        seq_.fill(0);
        pending_drops_.fill(0);
        next_drain_channel_ = kFirstDownlinkChannel;
    }

    void close_pending(std::string_view reason) {
        if (!pending_.has_value()) {
            return;
        }
        core::log_warn(core::kLogUi, "pending closed reason={}", reason);
        pending_->close();
        pending_.reset();
        handshake_deadline_ns_ = 0;
    }

    void close_active(std::string_view reason) {
        pending_ack_corr_.reset();
        control_queue_.clear();
        control_prepared_size_.reset();
        stream_active_.store(false, std::memory_order_release);
        if (!active_.has_value()) {
            reset_stream();
            return;
        }
        core::log_info(core::kLogUi, "active closed reason={}", reason);
        active_->close();
        active_.reset();
        ++stats_.disconnects;
        reset_stream();
    }

    ServerConfig config_{};
    CommandSink* sink_{nullptr};

    std::array<ChannelInfo, kMaxChannelCount + 1> channels_{};
    std::array<bool, kMaxChannelCount + 1> has_channel_{};
    bool has_sendable_{false};

    std::optional<link::Listener> listener_;
    std::optional<link::Session> pending_;
    std::optional<link::Session> active_;
    bool owns_socket_{false};
    std::int64_t handshake_deadline_ns_{0};

    std::array<std::byte, link::kMaxFrameBytes> rx_buffer_{};
    std::array<std::byte, link::kMaxBodyBytes> tx_body_{};
    std::array<std::byte, link::kMaxFrameBytes> tx_frame_{};

    std::optional<::terminal::ui::UiHealth> health_;
    ::terminal::ui::UiRecordState record_state_{};
    std::optional<std::uint32_t> pending_ack_corr_;
    std::deque<ControlMessage> control_queue_;
    std::optional<std::size_t> control_prepared_size_;

    mutable std::mutex slot_mutex_;
    std::array<Slot, kMaxChannelCount + 1> slots_{};
    std::array<std::uint64_t, kMaxChannelCount + 1> seq_{};
    std::array<std::uint64_t, kMaxChannelCount + 1> pending_drops_{};
    std::uint32_t next_drain_channel_{kFirstDownlinkChannel};
    std::atomic<bool> stream_active_{false};
    std::atomic<std::int64_t> last_data_ns_{0};
    std::atomic<std::uint64_t> oversize_{0};
    std::atomic<std::uint64_t> tx_dropped_atomic_{0};

    Stats stats_{};
};

} // namespace terminal::ui
