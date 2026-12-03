#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <sys/stat.h>

#include "core/clock.hpp"
#include "core/error.hpp"
#include "record.pb.h"
#include "record/manifest.hpp"
#include "record/writer.hpp"

namespace teleop::record {

inline constexpr std::size_t kRecorderQueueDepth = 512;
inline constexpr std::size_t kRecorderMaxPayloadBytes = 4096;
inline constexpr std::size_t kRecorderMaxGaps = 1024;

enum class RecorderState : std::uint8_t {
    Inactive,
    Starting,
    Active,
    Stopping,
    Error,
};

// 供 UI_RECORD_STATE.error 使用；数值是展示链路契约的一部分。
enum class RecorderErrorCode : std::uint8_t {
    None = 0,
    Open = 1,
    Write = 2,
    DiskFull = 3,
    Permission = 4,
};

struct RecorderStartConfig {
    std::string session_root;
    std::string node_version;
    std::string client_id;
    std::string protocol_rev;
    std::vector<TopicEntry> topics;
    std::int64_t now_mono_ns{0};
    std::int64_t now_realtime_ns{0};
    int flush_interval_ms{100};
    int manifest_interval_ms{5000};
    std::size_t queue_capacity{kRecorderQueueDepth};
};

struct RecorderStats {
    std::uint64_t up_records{0};
    std::uint64_t down_records{0};
    std::uint64_t up_dropped{0};
    std::uint64_t down_dropped{0};
    std::uint64_t record_dropped{0};
    std::uint64_t enqueued{0};
    std::uint64_t markers{0};
    std::uint64_t manifest_updates{0};
    std::uint64_t write_errors{0};
    std::size_t queue_depth{0};
};

struct RecorderSnapshot {
    RecorderState state{RecorderState::Inactive};
    std::string session_dir;
    std::string last_error;
    RecorderErrorCode error_code{RecorderErrorCode::None};
};

// 录制器：有界队列 + 独立写线程。
// enqueue/marker 可由 MQTT 回调线程调用；start/stop/snapshot 由主循环调用。
class Recorder {
public:
    Recorder();
    ~Recorder();

    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;
    Recorder(Recorder&&) = delete;
    Recorder& operator=(Recorder&&) = delete;

    // 已 active/starting 时返回 false；否则异步开始，结果看 snapshot()。
    bool start(RecorderStartConfig config);

    // 异步停止；结果看 snapshot()。inactive 时无操作。
    void stop();

    // 等目标状态，超时返回 false；用于 node 的优雅退出/改 clientID。
    bool wait_for(RecorderState state, int timeout_ms) const;

    // 队列满/未 active 时丢弃并计数，绝不阻塞调用方。
    void enqueue(
        Direction direction, std::uint32_t topic_id, std::int64_t t_mono_ns,
        std::span<const std::byte> payload);

    void marker(Marker marker, std::int64_t t_mono_ns, std::span<const std::byte> payload = {});

    [[nodiscard]] RecorderSnapshot snapshot() const;

    [[nodiscard]] RecorderStats stats() const;

private:
    struct Item {
        std::array<std::byte, kRecorderMaxPayloadBytes> payload{};
        std::uint32_t topic_id{0};
        std::uint32_t size{0};
        std::int64_t t_mono_ns{0};
        Direction direction{DIRECTION_MARKER};
        Marker marker{MARKER_NONE};
    };

    void run(std::stop_token token);
    bool start_session(RecorderStartConfig config);
    void stop_session();
    void drain_queue();
    bool write_item(const Item& item);
    [[nodiscard]] bool write_marker_to_both(
        Marker marker, std::int64_t t_mono_ns, std::span<const std::byte> payload);
    [[nodiscard]] bool update_manifest();
    void fail_session(const core::Error& error);
    void set_state(RecorderState state, std::string error = {});
    void set_error_code(RecorderErrorCode code) noexcept;
    void set_info(std::string session_dir, std::string error);
    [[nodiscard]] static RecorderErrorCode
        error_code_from_errno(int sys_errno, RecorderErrorCode fallback) noexcept;
    [[nodiscard]] std::string create_session_dir(const RecorderStartConfig& config);
    [[nodiscard]] static std::string format_started_at(std::int64_t realtime_ns);
    [[nodiscard]] static std::string_view marker_name(Marker marker);
    [[nodiscard]] bool pop_item(Item& out);

    mutable std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::array<Item, kRecorderQueueDepth> queue_{};
    std::size_t queue_head_{0};
    std::size_t queue_count_{0};
    std::size_t queue_capacity_{kRecorderQueueDepth};
    bool pending_start_{false};
    bool pending_stop_{false};
    RecorderStartConfig pending_config_{};

    mutable std::mutex state_mutex_;
    mutable std::condition_variable state_cv_;
    std::atomic<RecorderState> state_{RecorderState::Inactive};

    mutable std::mutex info_mutex_;
    std::string session_dir_;
    std::string last_error_;

    std::jthread thread_;

    std::unique_ptr<Writer> up_writer_;
    std::unique_ptr<Writer> down_writer_;
    Manifest manifest_{};
    std::string manifest_path_;
    std::int64_t last_manifest_ns_{0};
    int flush_interval_ms_{100};
    int manifest_interval_ms_{5000};

    std::atomic<std::uint64_t> up_records_{0};
    std::atomic<std::uint64_t> down_records_{0};
    std::atomic<std::uint64_t> up_dropped_{0};
    std::atomic<std::uint64_t> down_dropped_{0};
    std::atomic<std::uint64_t> record_dropped_{0};
    std::atomic<std::uint64_t> session_up_records_{0};
    std::atomic<std::uint64_t> session_down_records_{0};
    std::atomic<std::uint64_t> session_up_dropped_{0};
    std::atomic<std::uint64_t> session_down_dropped_{0};
    std::atomic<std::uint64_t> session_record_dropped_{0};
    std::atomic<std::uint64_t> enqueued_{0};
    std::atomic<std::uint64_t> markers_{0};
    std::atomic<std::uint64_t> manifest_updates_{0};
    std::atomic<std::uint64_t> write_errors_{0};
    std::atomic<std::size_t> queue_depth_{0};
    std::atomic<RecorderErrorCode> error_code_{RecorderErrorCode::None};
};

inline Recorder::Recorder() {
    thread_ = std::jthread([this](std::stop_token token) { run(std::move(token)); });
}

inline Recorder::~Recorder() {
    thread_.request_stop();
    queue_cv_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

inline bool Recorder::start(RecorderStartConfig config) {
    {
        std::lock_guard lock{queue_mutex_};
        const auto state = state_.load(std::memory_order_acquire);
        if (pending_start_ || state == RecorderState::Starting || state == RecorderState::Active
            || state == RecorderState::Stopping) {
            return false;
        }
        pending_config_ = std::move(config);
        pending_start_ = true;
        pending_stop_ = false;
        queue_capacity_ =
            std::min<std::size_t>(pending_config_.queue_capacity, kRecorderQueueDepth);
        if (queue_capacity_ == 0) {
            queue_capacity_ = 1;
        }
        set_error_code(RecorderErrorCode::None);
        set_state(RecorderState::Starting);
    }
    queue_cv_.notify_all();
    return true;
}

inline void Recorder::stop() {
    {
        std::lock_guard lock{queue_mutex_};
        const auto state = state_.load(std::memory_order_acquire);
        if (state == RecorderState::Error) {
            return;
        }
        if (state == RecorderState::Inactive && !pending_start_) {
            return;
        }
        pending_start_ = false;
        pending_config_ = RecorderStartConfig{};
        pending_stop_ = true;
        set_state(RecorderState::Stopping);
    }
    queue_cv_.notify_all();
}

inline bool Recorder::wait_for(RecorderState state, int timeout_ms) const {
    std::unique_lock lock{state_mutex_};
    return state_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this, state] {
        return state_.load(std::memory_order_acquire) == state;
    });
}

inline void Recorder::enqueue(
    Direction direction, std::uint32_t topic_id, std::int64_t t_mono_ns,
    std::span<const std::byte> payload) {
    if (payload.size() > kRecorderMaxPayloadBytes) {
        // 超长丢弃也必须与 stop/start 的会话切换互斥，否则计数可能落到错误的会话。
        std::lock_guard lock{queue_mutex_};
        if (state_.load(std::memory_order_acquire) != RecorderState::Active) {
            return;
        }
        if (direction == DIRECTION_UP) {
            ++up_dropped_;
            ++session_up_dropped_;
        } else {
            ++down_dropped_;
            ++session_down_dropped_;
        }
        return;
    }
    {
        std::lock_guard lock{queue_mutex_};
        if (state_.load(std::memory_order_acquire) != RecorderState::Active
            || queue_count_ >= queue_capacity_) {
            if (direction == DIRECTION_UP) {
                ++up_dropped_;
                ++session_up_dropped_;
            } else {
                ++down_dropped_;
                ++session_down_dropped_;
            }
            return;
        }
        const auto tail = (queue_head_ + queue_count_) % kRecorderQueueDepth;
        auto& item = queue_[tail];
        item.topic_id = topic_id;
        item.size = static_cast<std::uint32_t>(payload.size());
        item.t_mono_ns = t_mono_ns;
        item.direction = direction;
        item.marker = MARKER_NONE;
        std::copy(payload.begin(), payload.end(), item.payload.begin());
        ++queue_count_;
        queue_depth_.store(queue_count_, std::memory_order_relaxed);
        ++enqueued_;
    }
    queue_cv_.notify_all();
}

inline void
    Recorder::marker(Marker marker, std::int64_t t_mono_ns, std::span<const std::byte> payload) {
    if (state_.load(std::memory_order_acquire) != RecorderState::Active) {
        return;
    }
    if (payload.size() > kRecorderMaxPayloadBytes) {
        ++record_dropped_;
        ++session_record_dropped_;
        return;
    }
    {
        std::lock_guard lock{queue_mutex_};
        if (state_.load(std::memory_order_acquire) != RecorderState::Active
            || queue_count_ >= queue_capacity_) {
            ++record_dropped_;
            ++session_record_dropped_;
            return;
        }
        const auto tail = (queue_head_ + queue_count_) % kRecorderQueueDepth;
        auto& item = queue_[tail];
        item.topic_id = 0;
        item.size = static_cast<std::uint32_t>(payload.size());
        item.t_mono_ns = t_mono_ns;
        item.direction = DIRECTION_MARKER;
        item.marker = marker;
        std::copy(payload.begin(), payload.end(), item.payload.begin());
        ++queue_count_;
        queue_depth_.store(queue_count_, std::memory_order_relaxed);
        ++enqueued_;
    }
    queue_cv_.notify_all();
}

inline RecorderSnapshot Recorder::snapshot() const {
    RecorderSnapshot out{};
    out.state = state_.load(std::memory_order_acquire);
    out.error_code = error_code_.load(std::memory_order_acquire);
    std::lock_guard lock{info_mutex_};
    out.session_dir = session_dir_;
    out.last_error = last_error_;
    return out;
}

inline RecorderStats Recorder::stats() const {
    RecorderStats out{};
    out.up_records = up_records_.load(std::memory_order_relaxed);
    out.down_records = down_records_.load(std::memory_order_relaxed);
    out.up_dropped = up_dropped_.load(std::memory_order_relaxed);
    out.down_dropped = down_dropped_.load(std::memory_order_relaxed);
    out.record_dropped = record_dropped_.load(std::memory_order_relaxed);
    out.enqueued = enqueued_.load(std::memory_order_relaxed);
    out.markers = markers_.load(std::memory_order_relaxed);
    out.manifest_updates = manifest_updates_.load(std::memory_order_relaxed);
    out.write_errors = write_errors_.load(std::memory_order_relaxed);
    out.queue_depth = queue_depth_.load(std::memory_order_relaxed);
    return out;
}

inline void Recorder::run(std::stop_token token) {
    std::unique_lock lock{queue_mutex_};
    while (!token.stop_requested()) {
        queue_cv_.wait_for(lock, std::chrono::milliseconds(flush_interval_ms_), [&] {
            return token.stop_requested() || pending_start_ || pending_stop_ || queue_count_ > 0;
        });
        if (token.stop_requested()) {
            break;
        }
        const bool do_stop = pending_stop_;
        pending_stop_ = false;
        const bool do_start = pending_start_;
        pending_start_ = false;
        auto config = std::move(pending_config_);
        pending_config_ = RecorderStartConfig{};
        lock.unlock();

        if (do_stop) {
            drain_queue();
            stop_session();
        }
        if (do_start) {
            start_session(std::move(config));
        }
        drain_queue();
        if (state_.load(std::memory_order_acquire) == RecorderState::Active) {
            core::Result<void> flush_result{};
            if (up_writer_ != nullptr) {
                flush_result = up_writer_->flush();
            }
            if (flush_result && down_writer_ != nullptr) {
                flush_result = down_writer_->flush();
            }
            if (!flush_result) {
                fail_session(flush_result.error());
            } else {
                const auto now = core::now_ns();
                if (now - last_manifest_ns_
                    >= static_cast<std::int64_t>(manifest_interval_ms_) * 1'000'000) {
                    if (update_manifest()) {
                        last_manifest_ns_ = now;
                    }
                }
            }
        }
        lock.lock();
    }
    lock.unlock();
    drain_queue();
    stop_session();
}

inline bool Recorder::pop_item(Item& out) {
    std::lock_guard lock{queue_mutex_};
    if (queue_count_ == 0) {
        return false;
    }
    out = queue_[queue_head_];
    queue_head_ = (queue_head_ + 1) % kRecorderQueueDepth;
    --queue_count_;
    queue_depth_.store(queue_count_, std::memory_order_relaxed);
    return true;
}

inline void Recorder::drain_queue() {
    Item item;
    while (pop_item(item)) {
        if (!write_item(item)) {
            return;
        }
    }
}

inline bool Recorder::write_item(const Item& item) {
    ::teleop::record::Record record;
    record.set_t_mono_ns(item.t_mono_ns);
    record.set_topic_id(item.topic_id);
    record.set_direction(item.direction);
    record.set_marker(item.marker);
    if (item.size > 0) {
        record.set_payload(item.payload.data(), item.size);
    }

    if (item.direction == DIRECTION_MARKER) {
        const auto payload = std::span<const std::byte>{item.payload.data(), item.size};
        return write_marker_to_both(item.marker, item.t_mono_ns, payload);
    }

    Writer* writer = item.direction == DIRECTION_UP ? up_writer_.get() : down_writer_.get();
    if (writer == nullptr) {
        ++record_dropped_;
        ++session_record_dropped_;
        return true;
    }
    auto result = writer->write(record);
    if (!result) {
        fail_session(result.error());
        return false;
    }
    if (item.direction == DIRECTION_UP) {
        ++up_records_;
        ++session_up_records_;
        manifest_.up_records = session_up_records_.load(std::memory_order_relaxed);
        manifest_.up_bytes += item.size;
    } else {
        ++down_records_;
        ++session_down_records_;
        manifest_.down_records = session_down_records_.load(std::memory_order_relaxed);
        manifest_.down_bytes += item.size;
    }
    return true;
}

inline bool Recorder::write_marker_to_both(
    Marker marker, std::int64_t t_mono_ns, std::span<const std::byte> payload) {
    if (marker == MARKER_NONE) {
        return true;
    }
    ::teleop::record::Record record;
    record.set_t_mono_ns(t_mono_ns);
    record.set_topic_id(0);
    record.set_direction(DIRECTION_MARKER);
    record.set_marker(marker);
    if (!payload.empty()) {
        record.set_payload(payload.data(), payload.size());
    }

    auto up_result = up_writer_ != nullptr ? up_writer_->write(record) : core::Result<void>{};
    auto down_result = down_writer_ != nullptr ? down_writer_->write(record) : core::Result<void>{};
    if (!up_result || !down_result) {
        fail_session(!up_result ? up_result.error() : down_result.error());
        return false;
    }
    ++markers_;

    if (marker == MARKER_IPC_DISCONNECTED || marker == MARKER_MQTT_DISCONNECTED
        || marker == MARKER_CLIENT_ID_CHANGED) {
        if (manifest_.gaps.size() < kRecorderMaxGaps) {
            manifest_.gaps.push_back(GapEntry{t_mono_ns, std::string{marker_name(marker)}});
        }
    }
    return true;
}

inline bool Recorder::start_session(RecorderStartConfig config) {
    if (config.session_root.empty() || config.client_id.empty()) {
        set_error_code(RecorderErrorCode::Open);
        set_state(RecorderState::Error, "invalid start config");
        return false;
    }
    flush_interval_ms_ = std::clamp(config.flush_interval_ms, 10, 5000);
    manifest_interval_ms_ = std::clamp(config.manifest_interval_ms, 1000, 60000);

    const auto session_dir = create_session_dir(config);
    if (session_dir.empty()) {
        set_error_code(RecorderErrorCode::Open);
        set_state(RecorderState::Error, "cannot create session dir");
        return false;
    }

    auto up_writer = std::make_unique<Writer>(session_dir + "/mqtt_up.pb.zst");
    if (!up_writer->open()) {
        set_error_code(error_code_from_errno(errno, RecorderErrorCode::Open));
        set_state(RecorderState::Error, "cannot open mqtt_up.pb.zst");
        return false;
    }
    auto down_writer = std::make_unique<Writer>(session_dir + "/mqtt_down.pb.zst");
    if (!down_writer->open()) {
        set_error_code(error_code_from_errno(errno, RecorderErrorCode::Open));
        set_state(RecorderState::Error, "cannot open mqtt_down.pb.zst");
        return false;
    }

    up_writer_ = std::move(up_writer);
    down_writer_ = std::move(down_writer);
    session_up_records_.store(0, std::memory_order_relaxed);
    session_down_records_.store(0, std::memory_order_relaxed);
    session_up_dropped_.store(0, std::memory_order_relaxed);
    session_down_dropped_.store(0, std::memory_order_relaxed);
    session_record_dropped_.store(0, std::memory_order_relaxed);
    manifest_ = Manifest{};
    manifest_path_ = session_dir + "/manifest.json";
    manifest_.session_id = std::filesystem::path{session_dir}.filename().string();
    manifest_.node_version = config.node_version;
    manifest_.client_id = config.client_id;
    manifest_.protocol_rev = config.protocol_rev;
    manifest_.started_mono_ns = config.now_mono_ns != 0 ? config.now_mono_ns : core::now_ns();
    manifest_.started_realtime_ns =
        config.now_realtime_ns != 0 ? config.now_realtime_ns : std::time(nullptr) * 1'000'000'000;
    manifest_.realtime_minus_mono_ns = manifest_.started_realtime_ns - manifest_.started_mono_ns;
    manifest_.started_at = format_started_at(manifest_.started_realtime_ns);
    manifest_.topics = std::move(config.topics);
    manifest_.state = "recording";
    last_manifest_ns_ = core::now_ns();

    auto manifest_result = write_manifest(manifest_path_, manifest_);
    if (!manifest_result) {
        up_writer_.reset();
        down_writer_.reset();
        set_error_code(RecorderErrorCode::Write);
        set_state(
            RecorderState::Error,
            manifest_result.replaced ? "manifest sync failed" : "cannot write manifest");
        return false;
    }
    ++manifest_updates_;
    queue_depth_.store(0, std::memory_order_relaxed);
    set_error_code(RecorderErrorCode::None);
    set_info(session_dir, {});
    set_state(RecorderState::Active);
    return true;
}

inline void Recorder::stop_session() {
    if (up_writer_ == nullptr && down_writer_ == nullptr) {
        if (state_.load(std::memory_order_acquire) != RecorderState::Error) {
            set_error_code(RecorderErrorCode::None);
            set_state(RecorderState::Inactive);
        }
        return;
    }

    if (!write_marker_to_both(MARKER_RECORD_STOPPED, core::now_ns(), {})) {
        return;
    }

    core::Error first_error{};
    bool has_error = false;
    if (up_writer_ != nullptr) {
        auto result = up_writer_->close();
        if (!result) {
            first_error = result.error();
            has_error = true;
        }
    }
    if (down_writer_ != nullptr) {
        auto result = down_writer_->close();
        if (!result && !has_error) {
            first_error = result.error();
            has_error = true;
        }
    }
    up_writer_.reset();
    down_writer_.reset();
    manifest_.up_records = session_up_records_.load(std::memory_order_relaxed);
    manifest_.down_records = session_down_records_.load(std::memory_order_relaxed);
    manifest_.up_dropped = session_up_dropped_.load(std::memory_order_relaxed);
    manifest_.down_dropped = session_down_dropped_.load(std::memory_order_relaxed);
    manifest_.record_dropped = session_record_dropped_.load(std::memory_order_relaxed);
    manifest_.state = has_error ? "error" : "finalized";

    const auto manifest_result = write_manifest(manifest_path_, manifest_);
    const bool manifest_ok = manifest_result.ok();
    if (manifest_ok) {
        ++manifest_updates_;
    } else {
        ++write_errors_;
    }

    if (has_error || !manifest_ok) {
        if (has_error) {
            ++write_errors_;
            set_error_code(error_code_from_errno(first_error.sys_errno, RecorderErrorCode::Write));
        } else {
            set_error_code(RecorderErrorCode::Write);
        }
        set_state(
            RecorderState::Error,
            has_error ? "writer close failed" : "final manifest write failed");
    } else {
        set_error_code(RecorderErrorCode::None);
        set_state(RecorderState::Inactive);
    }
}

inline bool Recorder::update_manifest() {
    manifest_.up_records = session_up_records_.load(std::memory_order_relaxed);
    manifest_.down_records = session_down_records_.load(std::memory_order_relaxed);
    manifest_.up_dropped = session_up_dropped_.load(std::memory_order_relaxed);
    manifest_.down_dropped = session_down_dropped_.load(std::memory_order_relaxed);
    manifest_.record_dropped = session_record_dropped_.load(std::memory_order_relaxed);
    auto result = write_manifest(manifest_path_, manifest_);
    if (!result) {
        fail_session(result.error);
        return false;
    }
    ++manifest_updates_;
    return true;
}

inline void Recorder::fail_session(const core::Error& error) {
    ++write_errors_;
    set_error_code(error_code_from_errno(error.sys_errno, RecorderErrorCode::Write));
    const std::string text =
        std::string{core::error_code_name(error.code)} + ":" + std::string{error.context};
    manifest_.state = "error";
    set_state(RecorderState::Error, text);

    if (up_writer_ != nullptr) {
        (void)up_writer_->close();
    }
    if (down_writer_ != nullptr) {
        (void)down_writer_->close();
    }
    up_writer_.reset();
    down_writer_.reset();

    std::size_t dropped = 0;
    {
        std::lock_guard lock{queue_mutex_};
        dropped = queue_count_;
        queue_count_ = 0;
        queue_head_ = 0;
        queue_depth_.store(0, std::memory_order_relaxed);
    }
    record_dropped_ += dropped;
    session_record_dropped_ += dropped;
    manifest_.up_records = session_up_records_.load(std::memory_order_relaxed);
    manifest_.down_records = session_down_records_.load(std::memory_order_relaxed);
    manifest_.up_dropped = session_up_dropped_.load(std::memory_order_relaxed);
    manifest_.down_dropped = session_down_dropped_.load(std::memory_order_relaxed);
    manifest_.record_dropped = session_record_dropped_.load(std::memory_order_relaxed);
    if (!write_manifest(manifest_path_, manifest_)) {
        ++write_errors_;
    } else {
        ++manifest_updates_;
    }
}

inline void Recorder::set_error_code(RecorderErrorCode code) noexcept {
    error_code_.store(code, std::memory_order_release);
}

inline RecorderErrorCode
    Recorder::error_code_from_errno(int sys_errno, RecorderErrorCode fallback) noexcept {
    switch (sys_errno) {
    case ENOSPC: return RecorderErrorCode::DiskFull;
    case EACCES:
    case EPERM: return RecorderErrorCode::Permission;
    default: return fallback;
    }
}

inline void Recorder::set_state(RecorderState state, std::string error) {
    {
        std::lock_guard lock{state_mutex_};
        state_.store(state, std::memory_order_release);
        if (!error.empty()) {
            std::lock_guard info_lock{info_mutex_};
            last_error_ = std::move(error);
        }
    }
    state_cv_.notify_all();
}

inline void Recorder::set_info(std::string session_dir, std::string error) {
    std::lock_guard lock{info_mutex_};
    session_dir_ = std::move(session_dir);
    last_error_ = std::move(error);
}

inline std::string Recorder::create_session_dir(const RecorderStartConfig& config) {
    std::error_code ec;
    const std::filesystem::path root{config.session_root};
    std::filesystem::create_directories(root, ec);
    if (ec) {
        return {};
    }

    const std::time_t seconds = static_cast<std::time_t>(config.now_realtime_ns / 1'000'000'000);
    std::tm local{};
    if (::localtime_r(&seconds, &local) == nullptr) {
        return {};
    }
    char stamp[32]{};
    if (std::strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", &local) == 0) {
        return {};
    }

    for (int suffix = 0; suffix < 100; ++suffix) {
        std::string name{stamp};
        if (suffix > 0) {
            name += "_" + (suffix < 10 ? std::string{"0"} : std::string{}) + std::to_string(suffix);
        }
        const auto dir = root / name;
        if (std::filesystem::create_directory(dir, ec) && !ec) {
            (void)::chmod(dir.c_str(), 0700);
            return dir.string();
        }
        if (ec) {
            return {};
        }
    }
    return {};
}

inline std::string Recorder::format_started_at(std::int64_t realtime_ns) {
    const std::time_t seconds = static_cast<std::time_t>(realtime_ns / 1'000'000'000);
    std::tm local{};
    if (::localtime_r(&seconds, &local) == nullptr) {
        return {};
    }
    char date[32]{};
    char zone[16]{};
    if (std::strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &local) == 0
        || std::strftime(zone, sizeof zone, "%z", &local) == 0) {
        return {};
    }
    std::string offset{zone};
    if (offset.size() == 5) {
        offset.insert(3, ":");
    }
    return std::string{date} + offset;
}

inline std::string_view Recorder::marker_name(Marker marker) {
    switch (marker) {
    case MARKER_IPC_CONNECTED: return "ipc_connected";
    case MARKER_IPC_DISCONNECTED: return "ipc_disconnected";
    case MARKER_MQTT_CONNECTED: return "mqtt_connected";
    case MARKER_MQTT_DISCONNECTED: return "mqtt_disconnected";
    case MARKER_RECORD_STARTED: return "record_started";
    case MARKER_RECORD_STOPPED: return "record_stopped";
    case MARKER_CLIENT_ID_CHANGED: return "client_id_changed";
    case MARKER_UI_RECORD_STARTED: return "ui_record_started";
    case MARKER_UI_RECORD_STOPPED: return "ui_record_stopped";
    case MARKER_NONE: return "none";
    default: break;
    }
    return "unknown";
}

} // namespace teleop::record
