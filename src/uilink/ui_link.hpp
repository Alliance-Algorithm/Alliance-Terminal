#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/clock.hpp"

namespace teleop::ui {

// 展示链路与 IPC 控制链路共用 32 字节帧头，但消息号和语义独立。
inline constexpr std::uint8_t kMsgHello = 1;
inline constexpr std::uint8_t kMsgHelloAck = 2;
inline constexpr std::uint8_t kMsgData = 3;
inline constexpr std::uint8_t kMsgHealth = 4;
inline constexpr std::uint8_t kMsgRecordState = 5;
inline constexpr std::uint8_t kMsgCmd = 6;
inline constexpr std::uint8_t kMsgCmdAck = 7;

inline constexpr std::uint32_t kProtoVersion = 1;

inline constexpr std::uint64_t kCapData = 1U << 0U;
inline constexpr std::uint64_t kCapHealth = 1U << 1U;
inline constexpr std::uint64_t kCapRecord = 1U << 2U;
inline constexpr std::uint64_t kCapPublish = 1U << 3U;
inline constexpr std::uint64_t kCapSetClientId = 1U << 4U;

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
    InvalidClientId = 7,
    Internal = 8,
};

enum class CommandOp : std::uint32_t {
    StartRecord = 1,
    StopRecord = 2,
    Publish = 3,
    ReloadUi = 4,
    SetClientId = 5,
};

struct ChannelInfo {
    std::uint32_t id{0};
    std::string topic;
    std::uint32_t qos{0};
    bool sendable{false};
    bool downlink{false};
};

struct CommandReply {
    CommandResult result{CommandResult::Ok};
    bool deferred{false};
};

inline CommandReply reply(CommandResult result) { return CommandReply{result, false}; }

inline CommandReply deferred_reply() { return CommandReply{CommandResult::Ok, true}; }

// 由 node 实现；只在 main 线程调用。需要延迟 ack 的命令返回 deferred=true，
// 随后由 node 调用 UiServer::finish_deferred_ack()。
class CommandSink {
public:
    virtual ~CommandSink() = default;

    virtual CommandReply on_publish(
        std::uint32_t channel, std::span<const std::byte> payload, std::int64_t now_ns) = 0;
    virtual CommandReply on_start_record(std::int64_t now_ns) = 0;
    virtual CommandReply on_stop_record(std::int64_t now_ns) = 0;
    virtual CommandReply on_set_client_id(std::string_view client_id, std::int64_t now_ns) = 0;
};

struct ServerConfig {
    std::string socket_path;
    std::string protocol_rev;
    std::string client_id;
    int allowed_peer_uid{-1};
    int health_hz{1};
    bool record_control{true};
    std::vector<ChannelInfo> channels; // id 1..32，缺失项不会出现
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
    std::uint64_t tx_acks{0};
    std::uint64_t tx_dropped{0};
    std::uint64_t oversize{0};
};

} // namespace teleop::ui
