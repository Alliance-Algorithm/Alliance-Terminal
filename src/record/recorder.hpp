#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <sys/statvfs.h>

#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/error.hpp"
#include "core/log.hpp"
#include "core/record_sink.hpp"
#include "record.pb.h"
#include "record/manifest.hpp"
#include "record/match_trigger.hpp"
#include "record/mkv_writer.hpp"
#include "record/writer.hpp"
#include "rm_proto/topics.hpp"
#include "video/hevc_nal.hpp"
#include "video/video_receiver.hpp"

namespace terminal::record {

inline constexpr std::size_t kRecorderMaxMqttQueueDepth = 512;
inline constexpr std::size_t kRecorderMaxVideoQueueDepth = 32;
inline constexpr std::size_t kRecorderMaxMqttPayloadBytes = 4096;
inline constexpr std::size_t kRecorderMaxGaps = 1024;
inline constexpr std::int64_t kDiskCheckIntervalNs = 2'000'000'000LL;

using DiskFreeMiBFn = std::function<std::optional<std::uint64_t>(const std::string&)>;

inline std::optional<std::uint64_t> query_disk_free_mib(const std::string& path) noexcept {
    if (path.empty()) {
        return std::nullopt;
    }
    std::filesystem::path probe{path};
    std::error_code ec;
    while (!probe.empty() && !std::filesystem::exists(probe, ec)) {
        const auto parent = probe.parent_path();
        if (parent == probe) {
            break;
        }
        probe = parent;
    }
    if (probe.empty()) {
        probe = "/";
    }
    struct statvfs st {};
    if (::statvfs(probe.c_str(), &st) != 0) {
        return std::nullopt;
    }
    const std::uint64_t avail_bytes =
        static_cast<std::uint64_t>(st.f_bavail) * static_cast<std::uint64_t>(st.f_frsize);
    return avail_bytes / (1024ULL * 1024ULL);
}

struct RecorderOptions {
    std::string session_root;
    std::string node_version{"1.0.0"};
    std::string client_id{"1"};
    std::string protocol_rev{"2027-V1.0.0"};
    core::RecordMode mode{core::RecordMode::Auto};
    int flush_interval_ms{100};
    int manifest_interval_ms{5000};
    int disk_check_interval_ms{2000};
    std::size_t mqtt_queue_capacity{kRecorderMaxMqttQueueDepth};
    std::size_t video_queue_capacity{kRecorderMaxVideoQueueDepth};
    std::uint64_t disk_warn_mib{2048};
    std::uint64_t disk_stop_mib{200};
    std::int64_t settlement_stop_delay_ns{kDefaultSettlementStopDelayNs};
    core::NowFn now_ns{&core::now_ns};
    core::NowFn realtime_ns{&core::realtime_ns};
    DiskFreeMiBFn disk_probe{};
};

// 后台统一同步录制器（方案 4）：
// - 同一会话目录同步落盘 mqtt_up.pb.zst + mqtt_down.pb.zst + video.mkv + manifest.json；
// - 有界队列，满队列只丢录制帧绝不阻塞控制与图传线程；
// - 无图传时仅写 MQTT，收到首个带完整 VPS/SPS/PPS 的 IRAP 再延迟打开 video.mkv；
// - 独立线程每 2s 检查磁盘剩余空间，支持预警提示与红线安全封盘。
class Recorder final : public core::RecordSink {
public:
    explicit Recorder(RecorderOptions options)
        : options_{std::move(options)}
        , trigger_{options_.mode, options_.settlement_stop_delay_ns} {
        if (options_.now_ns == nullptr) {
            options_.now_ns = &core::now_ns;
        }
        if (options_.realtime_ns == nullptr) {
            options_.realtime_ns = &core::realtime_ns;
        }
        if (!options_.disk_probe) {
            options_.disk_probe = &query_disk_free_mib;
        }
        options_.mqtt_queue_capacity =
            std::clamp<std::size_t>(options_.mqtt_queue_capacity, 1, kRecorderMaxMqttQueueDepth);
        options_.video_queue_capacity =
            std::clamp<std::size_t>(options_.video_queue_capacity, 1, kRecorderMaxVideoQueueDepth);
        if (options_.flush_interval_ms <= 0) {
            options_.flush_interval_ms = 100;
        }
        if (options_.manifest_interval_ms <= 0) {
            options_.manifest_interval_ms = 5000;
        }
        if (options_.disk_check_interval_ms <= 0) {
            options_.disk_check_interval_ms = 2000;
        }
        client_id_ = options_.client_id;
        thread_ = std::jthread([this](std::stop_token token) { run(std::move(token)); });
    }

    ~Recorder() override { shutdown(); }

    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;
    Recorder(Recorder&&) = delete;
    Recorder& operator=(Recorder&&) = delete;

    void shutdown() override {
        stop_async();
        thread_.request_stop();
        queue_cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    bool start_manual(std::int64_t now_ns) override {
        if (options_.mode == core::RecordMode::Off) {
            return false;
        }
        trigger_.on_manual_start();
        return request_start(now_ns, core::RecordMarker::UiRecordStarted, false);
    }

    void stop_manual() override {
        trigger_.on_manual_stop();
        on_marker(core::RecordMarker::UiRecordStopped, options_.now_ns());
        stop_async();
    }

    void on_game_stage(std::uint32_t stage, std::int64_t now_ns) override {
        handle_trigger_action(trigger_.on_game_stage(stage, now_ns), now_ns);
    }

    void poll(std::int64_t now_ns) override {
        handle_trigger_action(trigger_.poll(now_ns), now_ns);
    }

    void set_client_id(std::string_view client_id) override {
        std::lock_guard lock{queue_mutex_};
        client_id_ = std::string{client_id};
    }

    void on_up(std::uint32_t topic_id, std::int64_t t_mono_ns, std::span<const std::byte> payload)
        override {
        enqueue_mqtt(DIRECTION_UP, topic_id, t_mono_ns, payload, MARKER_NONE);
    }

    void on_down(std::uint32_t topic_id, std::int64_t t_mono_ns, std::span<const std::byte> payload)
        override {
        enqueue_mqtt(DIRECTION_DOWN, topic_id, t_mono_ns, payload, MARKER_NONE);
    }

    void on_marker(
        core::RecordMarker marker, std::int64_t t_mono_ns,
        std::span<const std::byte> payload = {}) override {
        enqueue_mqtt(
            DIRECTION_MARKER, 0, t_mono_ns, payload,
            static_cast<::terminal::record::Marker>(static_cast<std::uint32_t>(marker)));
    }

    // 图传线程热路径投递：有界队列满时立即丢弃并计数，绝不阻塞图传线程。
    void on_video_frame(const video::RecordedVideoFrame& frame) {
        if (state_.load(std::memory_order_acquire) != core::RecordState::Active) {
            return;
        }
        if (frame.payload.empty() || frame.payload.size() > video::kMaxFrameBytes) {
            ++video_dropped_;
            return;
        }

        VideoItem item{};
        item.t_mono_ns = frame.t_mono_ns;
        item.is_irap = frame.is_irap;
        item.has_all_param_sets = frame.has_all_param_sets;

        if (frame.is_irap && frame.param_cache != nullptr && frame.param_cache->complete()) {
            item.extradata = frame.param_cache->combined_annexb();
            if (const auto dims = video::parse_hevc_sps_dimensions(frame.param_cache->sps());
                dims.has_value()) {
                item.width = dims->width;
                item.height = dims->height;
            }
            if (!frame.has_all_param_sets) {
                const auto info = video::inspect_hevc_access_unit(frame.payload);
                if (!frame.param_cache->prepend_missing_into(frame.payload, info, item.payload)) {
                    item.payload.assign(frame.payload.begin(), frame.payload.end());
                } else {
                    item.has_all_param_sets = true;
                }
            } else {
                item.payload.assign(frame.payload.begin(), frame.payload.end());
            }
        } else {
            item.payload.assign(frame.payload.begin(), frame.payload.end());
        }

        {
            std::lock_guard lock{queue_mutex_};
            if (state_.load(std::memory_order_acquire) != core::RecordState::Active) {
                return;
            }
            if (video_queue_.size() >= options_.video_queue_capacity) {
                // 队列满时若当前是新关键帧，优先丢最旧帧保最新关键帧，否则丢弃并计数。
                ++video_dropped_;
                ++session_video_dropped_;
                if (item.is_irap && !video_queue_.empty()) {
                    video_queue_.pop_front();
                    video_queue_.push_back(std::move(item));
                }
                update_queue_depth_locked();
                return;
            }
            video_queue_.push_back(std::move(item));
            update_queue_depth_locked();
        }
        queue_cv_.notify_one();
    }

    bool wait_for(core::RecordState target, int timeout_ms) const {
        std::unique_lock lock{state_mutex_};
        return state_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this, target] {
            return state_.load(std::memory_order_acquire) == target;
        });
    }

    [[nodiscard]] core::RecordSnapshot snapshot() const override {
        core::RecordSnapshot snap{};
        snap.state = state_.load(std::memory_order_acquire);
        snap.error_code = error_code_.load(std::memory_order_acquire);
        snap.disk_warning = disk_warn_.load(std::memory_order_acquire);
        std::lock_guard lock{info_mutex_};
        snap.session_dir = session_dir_;
        snap.last_error = last_error_;
        return snap;
    }

    [[nodiscard]] core::RecordStats stats() const override {
        core::RecordStats out{};
        out.up_records = up_records_.load(std::memory_order_relaxed);
        out.down_records = down_records_.load(std::memory_order_relaxed);
        out.up_dropped = up_dropped_.load(std::memory_order_relaxed);
        out.down_dropped = down_dropped_.load(std::memory_order_relaxed);
        out.record_dropped = record_dropped_.load(std::memory_order_relaxed);
        out.video_frames = video_frames_.load(std::memory_order_relaxed);
        out.video_dropped = video_dropped_.load(std::memory_order_relaxed);
        out.queue_depth = queue_depth_.load(std::memory_order_relaxed);
        out.disk_free_mib = disk_free_mib_.load(std::memory_order_relaxed);
        out.disk_warn = disk_warn_.load(std::memory_order_relaxed);
        out.disk_stopped = disk_stopped_.load(std::memory_order_relaxed);
        return out;
    }

private:
    struct MqttItem {
        std::array<std::byte, kRecorderMaxMqttPayloadBytes> payload{};
        std::uint32_t topic_id{0};
        std::uint32_t size{0};
        std::int64_t t_mono_ns{0};
        Direction direction{DIRECTION_MARKER};
        Marker marker{MARKER_NONE};
    };

    struct VideoItem {
        std::int64_t t_mono_ns{0};
        bool is_irap{false};
        bool has_all_param_sets{false};
        std::uint32_t width{0};
        std::uint32_t height{0};
        std::vector<std::byte> payload;
        std::vector<std::byte> extradata;
    };

    struct StartRequest {
        std::int64_t now_mono_ns{0};
        std::int64_t now_realtime_ns{0};
        std::string client_id;
        core::RecordMarker start_marker{core::RecordMarker::RecordStarted};
        bool split_if_active{false};
    };

    void handle_trigger_action(TriggerAction action, std::int64_t now_ns) {
        switch (action) {
        case TriggerAction::None: break;
        case TriggerAction::StartNewSession:
            (void)request_start(now_ns, core::RecordMarker::AutoMatchStarted, true);
            break;
        case TriggerAction::MarkMatchStart:
            on_marker(core::RecordMarker::AutoMatchStarted, now_ns);
            break;
        case TriggerAction::StopSession: stop_async(); break;
        }
    }

    bool request_start(std::int64_t now_ns, core::RecordMarker start_marker, bool split_if_active) {
        {
            std::lock_guard lock{queue_mutex_};
            const auto st = state_.load(std::memory_order_acquire);
            if (!split_if_active
                && (pending_start_.has_value() || st == core::RecordState::Starting
                    || st == core::RecordState::Active || st == core::RecordState::Stopping)) {
                return false;
            }
            StartRequest req{};
            req.now_mono_ns = now_ns > 0 ? now_ns : options_.now_ns();
            req.now_realtime_ns = options_.realtime_ns();
            req.client_id = client_id_;
            req.start_marker = start_marker;
            req.split_if_active = split_if_active;
            pending_start_ = std::move(req);
            pending_stop_ = false;
            if (st != core::RecordState::Active) {
                error_code_.store(core::RecordErrorCode::None, std::memory_order_release);
                disk_stopped_.store(false, std::memory_order_release);
                set_state(core::RecordState::Starting);
            }
        }
        queue_cv_.notify_all();
        return true;
    }

    void stop_async() {
        {
            std::lock_guard lock{queue_mutex_};
            const auto st = state_.load(std::memory_order_acquire);
            if (st == core::RecordState::Inactive && !pending_start_.has_value()) {
                return;
            }
            if (st == core::RecordState::Fault && !pending_start_.has_value()) {
                return;
            }
            pending_start_.reset();
            pending_stop_ = true;
            if (st == core::RecordState::Active || st == core::RecordState::Starting) {
                set_state(core::RecordState::Stopping);
            }
        }
        queue_cv_.notify_all();
    }

    void enqueue_mqtt(
        Direction direction, std::uint32_t topic_id, std::int64_t t_mono_ns,
        std::span<const std::byte> payload, Marker marker) {
        if (payload.size() > kRecorderMaxMqttPayloadBytes) {
            std::lock_guard lock{queue_mutex_};
            if (state_.load(std::memory_order_acquire) != core::RecordState::Active) {
                return;
            }
            count_mqtt_drop(direction);
            return;
        }

        std::lock_guard lock{queue_mutex_};
        if (state_.load(std::memory_order_acquire) != core::RecordState::Active) {
            return;
        }
        if (mqtt_queue_.size() >= options_.mqtt_queue_capacity) {
            count_mqtt_drop(direction);
            return;
        }
        MqttItem item{};
        item.topic_id = topic_id;
        item.size = static_cast<std::uint32_t>(payload.size());
        item.t_mono_ns = t_mono_ns;
        item.direction = direction;
        item.marker = marker;
        if (!payload.empty()) {
            std::memcpy(item.payload.data(), payload.data(), payload.size());
        }
        mqtt_queue_.push_back(item);
        update_queue_depth_locked();
        queue_cv_.notify_one();
    }

    void count_mqtt_drop(Direction direction) noexcept {
        ++record_dropped_;
        ++session_record_dropped_;
        if (direction == DIRECTION_UP) {
            ++up_dropped_;
            ++session_up_dropped_;
        } else if (direction == DIRECTION_DOWN) {
            ++down_dropped_;
            ++session_down_dropped_;
        }
    }

    void update_queue_depth_locked() noexcept {
        queue_depth_.store(mqtt_queue_.size() + video_queue_.size(), std::memory_order_relaxed);
    }

    void run(std::stop_token token) {
        const auto flush_period = std::chrono::milliseconds(options_.flush_interval_ms);
        std::int64_t last_flush_ns = options_.now_ns();
        std::int64_t last_disk_check_ns = 0;

        while (!token.stop_requested()) {
            std::optional<StartRequest> start_req;
            bool do_stop = false;
            std::optional<MqttItem> mqtt_item;
            std::optional<VideoItem> video_item;

            {
                std::unique_lock lock{queue_mutex_};
                queue_cv_.wait_for(lock, flush_period, [&] {
                    return token.stop_requested() || pending_start_.has_value() || pending_stop_
                        || !mqtt_queue_.empty() || !video_queue_.empty();
                });

                if (pending_start_.has_value()) {
                    start_req = std::move(pending_start_);
                    pending_start_.reset();
                } else if (pending_stop_) {
                    do_stop = true;
                    pending_stop_ = false;
                } else if (!mqtt_queue_.empty()) {
                    mqtt_item = mqtt_queue_.front();
                    mqtt_queue_.pop_front();
                    update_queue_depth_locked();
                } else if (!video_queue_.empty()) {
                    video_item = std::move(video_queue_.front());
                    video_queue_.pop_front();
                    update_queue_depth_locked();
                }
            }

            if (start_req.has_value()) {
                if (session_open_) {
                    drain_queues();
                    stop_session(false);
                }
                if (start_session(*start_req)) {
                    last_flush_ns = options_.now_ns();
                    last_disk_check_ns = 0;
                }
                continue;
            }

            if (do_stop) {
                if (session_open_) {
                    drain_queues();
                    stop_session(false);
                } else if (state_.load(std::memory_order_acquire) != core::RecordState::Fault) {
                    set_state(core::RecordState::Inactive);
                }
                continue;
            }

            if (mqtt_item.has_value() && session_open_) {
                if (!write_mqtt_item(*mqtt_item)) {
                    continue;
                }
            }
            if (video_item.has_value() && session_open_) {
                if (!write_video_item(*video_item)) {
                    continue;
                }
            }

            const std::int64_t now_ns = options_.now_ns();
            if (session_open_) {
                if (now_ns - last_flush_ns
                    >= static_cast<std::int64_t>(options_.flush_interval_ms) * 1'000'000LL) {
                    flush_writers();
                    last_flush_ns = now_ns;
                }
                if (now_ns - last_manifest_ns_
                    >= static_cast<std::int64_t>(options_.manifest_interval_ms) * 1'000'000LL) {
                    (void)update_manifest();
                    last_manifest_ns_ = now_ns;
                }
            }

            const std::int64_t disk_interval_ns =
                static_cast<std::int64_t>(options_.disk_check_interval_ms) * 1'000'000LL;
            if (last_disk_check_ns == 0 || (now_ns - last_disk_check_ns) >= disk_interval_ns) {
                check_disk_space(now_ns);
                last_disk_check_ns = now_ns;
            }
        }

        if (session_open_) {
            drain_queues();
            stop_session(false);
        }
    }

    bool start_session(const StartRequest& req) {
        const auto free_mib = options_.disk_probe(options_.session_root);
        if (free_mib.has_value()) {
            disk_free_mib_.store(*free_mib, std::memory_order_relaxed);
            disk_warn_.store(*free_mib < options_.disk_warn_mib, std::memory_order_release);
            if (*free_mib < options_.disk_stop_mib) {
                disk_stopped_.store(true, std::memory_order_release);
                error_code_.store(core::RecordErrorCode::DiskFull, std::memory_order_release);
                set_info(session_dir_, "disk space below stop threshold");
                set_state(core::RecordState::Fault);
                core::log_error(
                    core::kLogRec, "start rejected disk_free_mib={} stop_mib={}", *free_mib,
                    options_.disk_stop_mib);
                return false;
            }
        }

        const std::string dir = create_session_dir(req.now_realtime_ns);
        if (dir.empty()) {
            error_code_.store(core::RecordErrorCode::Open, std::memory_order_release);
            set_info({}, "create session directory failed");
            set_state(core::RecordState::Fault);
            return false;
        }

        up_writer_ = std::make_unique<Writer>(dir + "/mqtt_up.pb.zst");
        down_writer_ = std::make_unique<Writer>(dir + "/mqtt_down.pb.zst");
        mkv_writer_ = std::make_unique<MkvWriter>(dir + "/video.mkv", req.now_mono_ns);

        if (auto res = up_writer_->open(); !res) {
            fail_session(res.error());
            return false;
        }
        if (auto res = down_writer_->open(); !res) {
            fail_session(res.error());
            return false;
        }

        session_up_records_.store(0, std::memory_order_relaxed);
        session_down_records_.store(0, std::memory_order_relaxed);
        session_up_dropped_.store(0, std::memory_order_relaxed);
        session_down_dropped_.store(0, std::memory_order_relaxed);
        session_record_dropped_.store(0, std::memory_order_relaxed);
        session_video_dropped_.store(0, std::memory_order_relaxed);
        session_disk_warn_logged_ = disk_warn_.load(std::memory_order_acquire);

        manifest_ = Manifest{};
        manifest_.session_id = std::filesystem::path{dir}.filename().string();
        manifest_.node_version = options_.node_version;
        manifest_.client_id = req.client_id;
        manifest_.protocol_rev = options_.protocol_rev;
        manifest_.started_at = format_started_at(req.now_realtime_ns);
        manifest_.state = "recording";
        manifest_.started_realtime_ns = req.now_realtime_ns;
        manifest_.started_mono_ns = req.now_mono_ns;
        manifest_.realtime_minus_mono_ns = req.now_realtime_ns - req.now_mono_ns;
        manifest_.disk_free_mib = disk_free_mib_.load(std::memory_order_relaxed);
        manifest_.disk_warn = disk_warn_.load(std::memory_order_acquire);
        manifest_.disk_stopped = false;
        manifest_.topics = build_topic_entries();
        manifest_path_ = dir + "/manifest.json";

        if (!write_marker_to_both(
                static_cast<Marker>(static_cast<std::uint32_t>(req.start_marker)), req.now_mono_ns,
                {})) {
            return false;
        }
        if (req.start_marker != core::RecordMarker::RecordStarted) {
            if (!write_marker_to_both(MARKER_RECORD_STARTED, req.now_mono_ns, {})) {
                return false;
            }
        }
        if (!update_manifest()) {
            return false;
        }
        last_manifest_ns_ = req.now_mono_ns;
        session_open_ = true;
        error_code_.store(core::RecordErrorCode::None, std::memory_order_release);
        disk_stopped_.store(false, std::memory_order_release);
        set_info(dir, {});
        set_state(core::RecordState::Active);
        core::log_info(core::kLogRec, "session started dir={}", dir);
        return true;
    }

    void stop_session(bool disk_full_stop) {
        if (!session_open_) {
            return;
        }
        const std::int64_t now_ns = options_.now_ns();
        if (disk_full_stop) {
            (void)write_marker_to_both(MARKER_DISK_STOPPED, now_ns, {});
        }
        (void)write_marker_to_both(MARKER_RECORD_STOPPED, now_ns, {});

        core::Error close_err{};
        if (mkv_writer_) {
            if (auto res = mkv_writer_->close(); !res) {
                close_err = res.error();
            }
        }
        if (up_writer_) {
            if (auto res = up_writer_->close(); !res && close_err.code == core::ErrorCode::None) {
                close_err = res.error();
            }
        }
        if (down_writer_) {
            if (auto res = down_writer_->close(); !res && close_err.code == core::ErrorCode::None) {
                close_err = res.error();
            }
        }

        manifest_.state = disk_full_stop ? "disk_stopped" : "closed";
        manifest_.disk_stopped = disk_full_stop;
        (void)update_manifest();

        mkv_writer_.reset();
        up_writer_.reset();
        down_writer_.reset();
        session_open_ = false;

        {
            std::lock_guard lock{queue_mutex_};
            mqtt_queue_.clear();
            video_queue_.clear();
            update_queue_depth_locked();
        }

        if (disk_full_stop) {
            disk_stopped_.store(true, std::memory_order_release);
            error_code_.store(core::RecordErrorCode::DiskFull, std::memory_order_release);
            set_info(session_dir_, "stopped due to low disk space");
            set_state(core::RecordState::Fault);
            core::log_error(core::kLogRec, "session stopped reason=disk_full");
        } else if (close_err.code != core::ErrorCode::None) {
            error_code_.store(
                error_code_from_errno(close_err.sys_errno, core::RecordErrorCode::Write),
                std::memory_order_release);
            set_info(session_dir_, std::string{close_err.context});
            set_state(core::RecordState::Fault);
        } else {
            set_state(core::RecordState::Inactive);
            core::log_info(core::kLogRec, "session closed dir={}", session_dir_);
        }
    }

    void drain_queues() {
        for (;;) {
            std::optional<MqttItem> mqtt_item;
            std::optional<VideoItem> video_item;
            {
                std::lock_guard lock{queue_mutex_};
                if (!mqtt_queue_.empty()) {
                    mqtt_item = mqtt_queue_.front();
                    mqtt_queue_.pop_front();
                } else if (!video_queue_.empty()) {
                    video_item = std::move(video_queue_.front());
                    video_queue_.pop_front();
                } else {
                    update_queue_depth_locked();
                    return;
                }
                update_queue_depth_locked();
            }
            if (mqtt_item.has_value() && !write_mqtt_item(*mqtt_item)) {
                return;
            }
            if (video_item.has_value() && !write_video_item(*video_item)) {
                return;
            }
        }
    }

    bool write_mqtt_item(const MqttItem& item) {
        const auto payload = std::span<const std::byte>{item.payload.data(), item.size};
        if (item.direction == DIRECTION_MARKER) {
            return write_marker_to_both(item.marker, item.t_mono_ns, payload);
        }

        ::terminal::record::Record rec;
        rec.set_t_mono_ns(item.t_mono_ns);
        rec.set_topic_id(item.topic_id);
        rec.set_direction(item.direction);
        rec.set_marker(MARKER_NONE);
        if (!payload.empty()) {
            rec.set_payload(payload.data(), payload.size());
        }

        Writer* target = (item.direction == DIRECTION_UP) ? up_writer_.get() : down_writer_.get();
        if (target == nullptr) {
            return false;
        }
        if (auto res = target->write(rec); !res) {
            fail_session(res.error());
            return false;
        }
        if (item.direction == DIRECTION_UP) {
            ++up_records_;
            ++session_up_records_;
        } else {
            ++down_records_;
            ++session_down_records_;
        }
        return true;
    }

    bool write_video_item(const VideoItem& item) {
        if (!mkv_writer_) {
            return true;
        }
        const bool was_open = mkv_writer_->is_open();
        auto res = mkv_writer_->write_frame(
            item.t_mono_ns, item.is_irap, item.payload, item.extradata, item.width, item.height);
        if (!res) {
            fail_session(res.error());
            return false;
        }
        if (!was_open && mkv_writer_->is_open()) {
            manifest_.video_file = "video.mkv";
            manifest_.video_first_frame_mono_ns = mkv_writer_->first_frame_mono_ns();
            manifest_.video_width = mkv_writer_->width();
            manifest_.video_height = mkv_writer_->height();
            (void)update_manifest();
        }
        if (mkv_writer_->is_open()) {
            ++video_frames_;
        }
        return true;
    }

    bool write_marker_to_both(
        Marker marker, std::int64_t t_mono_ns, std::span<const std::byte> payload) {
        ::terminal::record::Record rec;
        rec.set_t_mono_ns(t_mono_ns);
        rec.set_topic_id(0);
        rec.set_direction(DIRECTION_MARKER);
        rec.set_marker(marker);
        if (!payload.empty()) {
            rec.set_payload(payload.data(), payload.size());
        }
        if (up_writer_) {
            if (auto res = up_writer_->write(rec); !res) {
                fail_session(res.error());
                return false;
            }
        }
        if (down_writer_) {
            if (auto res = down_writer_->write(rec); !res) {
                fail_session(res.error());
                return false;
            }
        }
        if (marker == MARKER_CLIENT_ID_CHANGED && !payload.empty()) {
            manifest_.client_id.assign(
                reinterpret_cast<const char*>(payload.data()), payload.size());
        }
        if (manifest_.gaps.size() < kRecorderMaxGaps) {
            manifest_.gaps.push_back(GapEntry{t_mono_ns, std::string{marker_name(marker)}});
        }
        return true;
    }

    void flush_writers() {
        if (up_writer_ && up_writer_->is_open()) {
            if (auto res = up_writer_->flush(); !res) {
                fail_session(res.error());
                return;
            }
        }
        if (down_writer_ && down_writer_->is_open()) {
            if (auto res = down_writer_->flush(); !res) {
                fail_session(res.error());
                return;
            }
        }
        if (mkv_writer_ && mkv_writer_->is_open()) {
            if (auto res = mkv_writer_->flush(); !res) {
                fail_session(res.error());
            }
        }
    }

    void check_disk_space(std::int64_t now_ns) {
        const std::string& probe_path = session_open_ ? session_dir_ : options_.session_root;
        const auto free_mib = options_.disk_probe(probe_path);
        if (!free_mib.has_value()) {
            return;
        }
        disk_free_mib_.store(*free_mib, std::memory_order_relaxed);
        const bool warn = *free_mib < options_.disk_warn_mib;
        disk_warn_.store(warn, std::memory_order_release);

        if (!session_open_) {
            return;
        }

        if (warn && !session_disk_warn_logged_) {
            session_disk_warn_logged_ = true;
            core::log_warn(
                core::kLogRec, "low disk warning free_mib={} warn_mib={}", *free_mib,
                options_.disk_warn_mib);
            (void)write_marker_to_both(MARKER_DISK_WARN, now_ns, {});
            (void)update_manifest();
        }
        if (*free_mib < options_.disk_stop_mib) {
            drain_queues();
            stop_session(true);
        }
    }

    bool update_manifest() {
        if (manifest_path_.empty()) {
            return true;
        }
        manifest_.up_records = session_up_records_.load(std::memory_order_relaxed);
        manifest_.down_records = session_down_records_.load(std::memory_order_relaxed);
        manifest_.up_dropped = session_up_dropped_.load(std::memory_order_relaxed);
        manifest_.down_dropped = session_down_dropped_.load(std::memory_order_relaxed);
        manifest_.record_dropped = session_record_dropped_.load(std::memory_order_relaxed);
        manifest_.up_bytes = up_writer_ ? up_writer_->bytes() : manifest_.up_bytes;
        manifest_.down_bytes = down_writer_ ? down_writer_->bytes() : manifest_.down_bytes;
        manifest_.video_dropped = session_video_dropped_.load(std::memory_order_relaxed);
        if (mkv_writer_ && mkv_writer_->frames() > 0) {
            manifest_.video_file = "video.mkv";
            manifest_.video_first_frame_mono_ns = mkv_writer_->first_frame_mono_ns();
            manifest_.video_width = mkv_writer_->width();
            manifest_.video_height = mkv_writer_->height();
            manifest_.video_frames = mkv_writer_->frames();
            manifest_.video_keyframes = mkv_writer_->keyframes();
            manifest_.video_bytes = mkv_writer_->bytes();
        }
        manifest_.disk_free_mib = disk_free_mib_.load(std::memory_order_relaxed);
        manifest_.disk_warn = disk_warn_.load(std::memory_order_acquire);

        const auto res = write_manifest(manifest_path_, manifest_);
        if (!res) {
            fail_session(res.error);
            return false;
        }
        return true;
    }

    void fail_session(const core::Error& error) {
        if (mkv_writer_) {
            (void)mkv_writer_->close();
            mkv_writer_.reset();
        }
        if (up_writer_) {
            (void)up_writer_->close();
            up_writer_.reset();
        }
        if (down_writer_) {
            (void)down_writer_->close();
            down_writer_.reset();
        }
        session_open_ = false;
        error_code_.store(
            error_code_from_errno(error.sys_errno, core::RecordErrorCode::Write),
            std::memory_order_release);
        set_info(session_dir_, std::string{error.context});
        set_state(core::RecordState::Fault);
        core::log_error(
            core::kLogRec, "session fault reason={} errno={}", error.context, error.sys_errno);
    }

    void set_state(core::RecordState next) {
        {
            std::lock_guard lock{state_mutex_};
            state_.store(next, std::memory_order_release);
        }
        state_cv_.notify_all();
    }

    void set_info(std::string dir, std::string error) {
        std::lock_guard lock{info_mutex_};
        if (!dir.empty()) {
            session_dir_ = std::move(dir);
        }
        last_error_ = std::move(error);
    }

    static core::RecordErrorCode
        error_code_from_errno(int sys_errno, core::RecordErrorCode fallback) noexcept {
        if (sys_errno == ENOSPC || sys_errno == EDQUOT) {
            return core::RecordErrorCode::DiskFull;
        }
        if (sys_errno == EACCES || sys_errno == EPERM || sys_errno == EROFS) {
            return core::RecordErrorCode::Permission;
        }
        return fallback;
    }

    static std::vector<TopicEntry> build_topic_entries() {
        std::vector<TopicEntry> out;
        out.reserve(rm::proto::kTopicCount);
        for (const auto& t : rm::proto::topics()) {
            out.push_back(TopicEntry{
                t.id,
                std::string{t.name},
                t.direction == rm::proto::Direction::Up ? "up" : "down",
                t.qos,
            });
        }
        return out;
    }

    [[nodiscard]] std::string create_session_dir(std::int64_t realtime_ns) const {
        if (options_.session_root.empty()) {
            return {};
        }
        std::error_code ec;
        std::filesystem::create_directories(options_.session_root, ec);
        if (ec) {
            return {};
        }

        const std::time_t secs = static_cast<std::time_t>(realtime_ns / 1'000'000'000LL);
        std::tm tm_local{};
        localtime_r(&secs, &tm_local);
        char base[32]{};
        std::strftime(base, sizeof(base), "%Y%m%d_%H%M%S", &tm_local);

        const std::filesystem::path root{options_.session_root};
        for (int suffix = 0; suffix < 1000; ++suffix) {
            const std::string name = suffix == 0
                                       ? std::string{base}
                                       : (std::string{base} + "_" + std::to_string(suffix));
            const auto candidate = root / name;
            if (::mkdir(candidate.c_str(), 0700) == 0) {
                return candidate.string();
            }
            if (errno != EEXIST) {
                return {};
            }
        }
        return {};
    }

    static std::string format_started_at(std::int64_t realtime_ns) {
        const std::time_t secs = static_cast<std::time_t>(realtime_ns / 1'000'000'000LL);
        std::tm tm_utc{};
        gmtime_r(&secs, &tm_utc);
        char buf[32]{};
        std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
        return std::string{buf};
    }

    static std::string_view marker_name(Marker marker) noexcept {
        switch (marker) {
        case MARKER_NONE: return "none";
        case MARKER_IPC_CONNECTED: return "ipc_connected";
        case MARKER_IPC_DISCONNECTED: return "ipc_disconnected";
        case MARKER_MQTT_CONNECTED: return "mqtt_connected";
        case MARKER_MQTT_DISCONNECTED: return "mqtt_disconnected";
        case MARKER_RECORD_STARTED: return "record_started";
        case MARKER_RECORD_STOPPED: return "record_stopped";
        case MARKER_CLIENT_ID_CHANGED: return "client_id_changed";
        case MARKER_CONFIG_UPDATED: return "config_updated";
        case MARKER_UI_RECORD_STARTED: return "ui_record_started";
        case MARKER_UI_RECORD_STOPPED: return "ui_record_stopped";
        case MARKER_AUTO_MATCH_STARTED: return "auto_match_started";
        case MARKER_DISK_WARN: return "disk_warn";
        case MARKER_DISK_STOPPED: return "disk_stopped";
        default: return "unknown";
        }
    }

    RecorderOptions options_{};
    MatchTrigger trigger_;
    std::string client_id_;

    mutable std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<MqttItem> mqtt_queue_;
    std::deque<VideoItem> video_queue_;
    std::optional<StartRequest> pending_start_;
    bool pending_stop_{false};

    mutable std::mutex state_mutex_;
    mutable std::condition_variable state_cv_;
    std::atomic<core::RecordState> state_{core::RecordState::Inactive};
    std::atomic<core::RecordErrorCode> error_code_{core::RecordErrorCode::None};

    mutable std::mutex info_mutex_;
    std::string session_dir_;
    std::string last_error_;

    bool session_open_{false};
    bool session_disk_warn_logged_{false};
    std::unique_ptr<Writer> up_writer_;
    std::unique_ptr<Writer> down_writer_;
    std::unique_ptr<MkvWriter> mkv_writer_;
    Manifest manifest_{};
    std::string manifest_path_;
    std::int64_t last_manifest_ns_{0};

    std::atomic<std::uint64_t> up_records_{0};
    std::atomic<std::uint64_t> down_records_{0};
    std::atomic<std::uint64_t> up_dropped_{0};
    std::atomic<std::uint64_t> down_dropped_{0};
    std::atomic<std::uint64_t> record_dropped_{0};
    std::atomic<std::uint64_t> video_frames_{0};
    std::atomic<std::uint64_t> video_dropped_{0};
    std::atomic<std::uint64_t> session_up_records_{0};
    std::atomic<std::uint64_t> session_down_records_{0};
    std::atomic<std::uint64_t> session_up_dropped_{0};
    std::atomic<std::uint64_t> session_down_dropped_{0};
    std::atomic<std::uint64_t> session_record_dropped_{0};
    std::atomic<std::uint64_t> session_video_dropped_{0};
    std::atomic<std::size_t> queue_depth_{0};
    std::atomic<std::uint64_t> disk_free_mib_{0};
    std::atomic<bool> disk_warn_{false};
    std::atomic<bool> disk_stopped_{false};

    std::jthread thread_;
};

} // namespace terminal::record
