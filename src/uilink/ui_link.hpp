#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/clock.hpp"

namespace terminal::ui {

// 展示链路与 IPC 控制链路复用 32 字节帧头（v2，magic='A','T'），消息号独立。
inline constexpr std::uint8_t kMsgHello = 1;
inline constexpr std::uint8_t kMsgHelloAck = 2;
inline constexpr std::uint8_t kMsgData = 3;
inline constexpr std::uint8_t kMsgHealth = 4;
inline constexpr std::uint8_t kMsgRecordState = 5;
inline constexpr std::uint8_t kMsgCmd = 6;
inline constexpr std::uint8_t kMsgCmdAck = 7;
inline constexpr std::uint8_t kMsgConfigState = 8;

inline constexpr std::uint32_t kProtoVersion = 2;

inline constexpr std::uint64_t kCapData = std::uint64_t{1} << 0U;
inline constexpr std::uint64_t kCapHealth = std::uint64_t{1} << 1U;
inline constexpr std::uint64_t kCapRecord = std::uint64_t{1} << 2U;
inline constexpr std::uint64_t kCapPublish = std::uint64_t{1} << 3U;
inline constexpr std::uint64_t kCapUpdateConfig = std::uint64_t{1} << 4U;

inline constexpr std::uint32_t kFirstDownlinkChannel = 10;
inline constexpr std::uint32_t kLastDownlinkChannel = 32;
inline constexpr std::uint32_t kFirstCommandChannel = 3;
inline constexpr std::uint32_t kLastCommandChannel = 9;
inline constexpr std::size_t kMaxPayloadBytes = 4096;
inline constexpr std::size_t kMaxChannelCount = 32;
inline constexpr std::size_t kMaxUiDataFramesPerPoll = 8;
inline constexpr std::size_t kMaxUiDataBytesPerPoll = 16 * 1024;
inline constexpr int kHandshakeTimeoutMs = 2000;

enum class CommandResult : std::uint32_t {
    Ok = 0,
    QueueFull = 1,
    NotSendable = 2,
    MqttDown = 3,
    RateLimited = 4,
    BadRequest = 5,
    RecordError = 6,
    InvalidConfig = 7,
    Busy = 8,
    Internal = 9,
};

enum class CommandOp : std::uint32_t {
    StartRecord = 1,
    StopRecord = 2,
    Publish = 3,
    UpdateConfig = 4,
};

struct ChannelInfo {
    std::uint32_t id{0};
    std::string topic;
    std::uint32_t qos{0};
    bool sendable{false};
    bool downlink{false};
};

struct ConfigSnapshot {
    std::string mqtt_broker;
    std::string client_id;
    std::uint32_t video_udp_port{3334};
    std::string ipc_socket_path;

    bool operator==(const ConfigSnapshot&) const = default;
};

struct ConfigPatch {
    std::optional<std::string> mqtt_broker;
    std::optional<std::string> client_id;
    std::optional<std::uint32_t> video_udp_port;
    std::optional<std::string> ipc_socket_path;

    [[nodiscard]] bool empty() const noexcept {
        return !mqtt_broker.has_value() && !client_id.has_value() && !video_udp_port.has_value()
            && !ipc_socket_path.has_value();
    }
};

struct CommandReply {
    CommandResult result{CommandResult::Ok};
    bool deferred{false};
};

inline CommandReply reply(CommandResult result) { return CommandReply{result, false}; }

inline CommandReply deferred_reply() { return CommandReply{CommandResult::Ok, true}; }

// 由 node 实现；只在主循环线程调用。
class CommandSink {
public:
    virtual ~CommandSink() = default;

    virtual CommandReply on_publish(
        std::uint32_t channel, std::span<const std::byte> payload, std::int64_t now_ns) = 0;
    virtual CommandReply on_start_record(std::int64_t now_ns) = 0;
    virtual CommandReply on_stop_record(std::int64_t now_ns) = 0;
    virtual CommandReply on_update_config(const ConfigPatch& patch, std::int64_t now_ns) = 0;
};

struct ServerConfig {
    std::string socket_path;
    std::string protocol_rev;
    ConfigSnapshot config_state;
    int allowed_peer_uid{-1};
    int health_hz{1};
    bool record_control{true};
    std::vector<ChannelInfo> channels;
    core::NowFn now_ns{&core::now_ns};
};

struct Stats {
    std::uint64_t accepted_connections{0};
    std::uint64_t rejected_connections{0};
    std::uint64_t handshake_timeouts{0};
    std::uint64_t handshakes{0};
    std::uint64_t disconnects{0};
    std::uint64_t rx_commands{0};
    std::uint64_t rx_unknown{0};
    std::uint64_t tx_data{0};
    std::uint64_t tx_health{0};
    std::uint64_t tx_record_state{0};
    std::uint64_t tx_config_state{0};
    std::uint64_t tx_acks{0};
    std::uint64_t tx_dropped{0};
    std::uint64_t oversize{0};
};

} // namespace terminal::ui
