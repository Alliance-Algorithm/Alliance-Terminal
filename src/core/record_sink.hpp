#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace terminal::core {

// 与 proto/record.proto 中 terminal.record.Marker 编号保持 1:1 一致，避免 core 依赖 protobuf。
enum class RecordMarker : std::uint32_t {
    None = 0,
    IpcConnected = 1,
    IpcDisconnected = 2,
    MqttConnected = 3,
    MqttDisconnected = 4,
    RecordStarted = 5,
    RecordStopped = 6,
    ClientIdChanged = 7,
    ConfigUpdated = 8,
    UiRecordStarted = 9,
    UiRecordStopped = 10,
    AutoMatchStarted = 11,
    DiskWarn = 12,
    DiskStopped = 13,
};

enum class RecordState : std::uint8_t {
    Inactive = 0,
    Starting,
    Active,
    Stopping,
    Fault,
};

enum class RecordErrorCode : std::uint32_t {
    None = 0,
    Open = 1,
    Write = 2,
    DiskFull = 3,
    Permission = 4,
    NotReady = 5,
};

struct RecordSnapshot {
    RecordState state{RecordState::Inactive};
    RecordErrorCode error_code{RecordErrorCode::None};
    bool disk_warning{false};
    std::string session_dir;
    std::string last_error;
};

struct RecordStats {
    std::uint64_t up_records{0};
    std::uint64_t down_records{0};
    std::uint64_t up_dropped{0};
    std::uint64_t down_dropped{0};
    std::uint64_t record_dropped{0};
    std::uint64_t video_frames{0};
    std::uint64_t video_dropped{0};
    std::size_t queue_depth{0};
    std::uint64_t disk_free_mib{0};
    bool disk_warn{false};
    bool disk_stopped{false};
};

// M2 后台同步录制模块的抽象钩子：
// on_down 可由 MQTT 回调线程调用；其余方法在 node 主线程调用。
class RecordSink {
public:
    virtual ~RecordSink() = default;

    virtual bool start_manual(std::int64_t now_ns) = 0;
    virtual void stop_manual() = 0;
    virtual void on_up(
        std::uint32_t topic_id, std::int64_t t_mono_ns, std::span<const std::byte> payload) = 0;
    virtual void on_down(
        std::uint32_t topic_id, std::int64_t t_mono_ns, std::span<const std::byte> payload) = 0;
    virtual void on_marker(
        RecordMarker marker, std::int64_t t_mono_ns, std::span<const std::byte> payload = {}) = 0;

    virtual void on_game_stage(std::uint32_t /*stage*/, std::int64_t /*now_ns*/) {}
    virtual void poll(std::int64_t /*now_ns*/) {}
    virtual void set_client_id(std::string_view /*client_id*/) {}
    virtual void shutdown() {}

    [[nodiscard]] virtual RecordSnapshot snapshot() const = 0;
    [[nodiscard]] virtual RecordStats stats() const = 0;
};

// M1 默认占位实现：完整 MKV + MQTT 同步录制将在 M2 替换挂接。
class NullRecordSink final : public RecordSink {
public:
    bool start_manual(std::int64_t /*now_ns*/) override { return false; }

    void stop_manual() override {}

    void on_up(
        std::uint32_t /*topic_id*/, std::int64_t /*t_mono_ns*/,
        std::span<const std::byte> /*payload*/) override {}

    void on_down(
        std::uint32_t /*topic_id*/, std::int64_t /*t_mono_ns*/,
        std::span<const std::byte> /*payload*/) override {}

    void on_marker(
        RecordMarker /*marker*/, std::int64_t /*t_mono_ns*/,
        std::span<const std::byte> /*payload*/) override {}

    [[nodiscard]] RecordSnapshot snapshot() const override {
        RecordSnapshot snap{};
        snap.state = RecordState::Inactive;
        snap.error_code = RecordErrorCode::None;
        return snap;
    }

    [[nodiscard]] RecordStats stats() const override { return RecordStats{}; }
};

} // namespace terminal::core
