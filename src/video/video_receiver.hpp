#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include "core/clock.hpp"
#include "core/error.hpp"
#include "core/log.hpp"
#include "video/hevc_nal.hpp"
#include "video/protocol.hpp"
#include "video/reassembler.hpp"
#include "video/video_server.hpp"

namespace terminal::video {

struct RecordedVideoFrame {
    std::uint16_t frame_id{0};
    std::int64_t t_mono_ns{0};
    bool is_irap{false};
    bool has_all_param_sets{false};
    std::span<const std::byte> payload;
    const ParamSetCache* param_cache{nullptr};
};

struct VideoReceiverConfig {
    std::uint32_t udp_port{3334};
    std::size_t rcvbuf_bytes{8U * 1024U * 1024U};
    std::string video_socket_path;
    int allowed_peer_uid{-1};
    ReassemblerConfig reassembler{};
};

// terminal-node 独立图传接收线程：
// UDP recvmmsg() 批量收包 -> Reassembler 严格重组 -> NAL 扫描 & 参数集缓存
// -> 同步分发至 VideoServer (video.sock) 与录制回调；支持运行期热改 UDP 端口。
class VideoReceiver {
public:
    using RecordFrameCallback = std::function<void(const RecordedVideoFrame&)>;

    explicit VideoReceiver(VideoReceiverConfig config, RecordFrameCallback record_cb = {})
        : config_{std::move(config)}
        , record_cb_{std::move(record_cb)}
        , reassembler_{config_.reassembler}
        , server_{make_server_config(config_)} {}

    ~VideoReceiver() { stop(); }

    VideoReceiver(const VideoReceiver&) = delete;
    VideoReceiver& operator=(const VideoReceiver&) = delete;
    VideoReceiver(VideoReceiver&&) = delete;
    VideoReceiver& operator=(VideoReceiver&&) = delete;

    core::Result<void> start() {
        if (running_.load(std::memory_order_acquire)) {
            return {};
        }

        const int evfd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (evfd < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "video eventfd failed", errno));
        }

        std::uint32_t actual_rcvbuf = 0;
        auto udp_res = open_udp_socket(config_.udp_port, config_.rcvbuf_bytes, actual_rcvbuf);
        if (!udp_res) {
            ::close(evfd);
            return tl::make_unexpected(udp_res.error());
        }

        if (!config_.video_socket_path.empty()) {
            auto srv_res = server_.open();
            if (!srv_res) {
                ::close(*udp_res);
                ::close(evfd);
                return tl::make_unexpected(srv_res.error());
            }
        }

        event_fd_ = evfd;
        udp_fd_ = *udp_res;
        bound_port_.store(config_.udp_port, std::memory_order_release);
        actual_rcvbuf_bytes_.store(actual_rcvbuf, std::memory_order_release);
        running_.store(true, std::memory_order_release);

        thread_ = std::jthread([this](std::stop_token token) { run_loop(std::move(token)); });
        core::log_info(
            core::kLogVideo, "started udp_port={} rcvbuf={} socket={}", config_.udp_port,
            actual_rcvbuf, config_.video_socket_path);
        return {};
    }

    void stop() {
        if (!running_.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        thread_.request_stop();
        notify_loop();
        if (thread_.joinable()) {
            thread_.join();
        }
        server_.close();
        if (udp_fd_ >= 0) {
            ::close(udp_fd_);
            udp_fd_ = -1;
        }
        if (event_fd_ >= 0) {
            ::close(event_fd_);
            event_fd_ = -1;
        }
    }

    // 运行期热修改 UDP 端口：在图传线程内同步绑定新端口，失败则保持原端口不受影响。
    bool rebind_port(std::uint32_t new_port) {
        if (new_port == 0 || new_port > 65535) {
            return false;
        }
        if (!running_.load(std::memory_order_acquire)) {
            config_.udp_port = new_port;
            return true;
        }
        if (bound_port_.load(std::memory_order_acquire) == new_port) {
            return true;
        }

        std::unique_lock lock{rebind_mutex_};
        rebind_target_port_ = new_port;
        rebind_done_ = false;
        rebind_ok_ = false;
        rebind_pending_ = true;
        notify_loop();

        rebind_cv_.wait(lock, [this] { return rebind_done_ || !running_.load(); });
        return rebind_ok_;
    }

    [[nodiscard]] VideoHealthStats stats() const {
        std::lock_guard lock{stats_mutex_};
        return stats_snapshot_;
    }

    [[nodiscard]] std::uint32_t bound_port() const noexcept {
        return bound_port_.load(std::memory_order_acquire);
    }

private:
    static constexpr std::size_t kRecvBatch = 32;
    static constexpr std::size_t kRecvBufSize = 2048;
    static constexpr std::size_t kLatencyWindow = 256;

    static VideoServerConfig make_server_config(const VideoReceiverConfig& config) {
        VideoServerConfig out{};
        out.socket_path = config.video_socket_path;
        out.allowed_peer_uid = config.allowed_peer_uid;
        return out;
    }

    static core::Result<int>
        open_udp_socket(std::uint32_t port, std::size_t rcvbuf_bytes, std::uint32_t& actual_bytes) {
        const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "udp socket create failed", errno));
        }

        const int reuse = 1;
        (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

        const int requested = static_cast<int>(
            std::min<std::size_t>(rcvbuf_bytes, static_cast<std::size_t>(64 * 1024 * 1024)));
        (void)::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &requested, sizeof(requested));

        int actual = 0;
        socklen_t actual_len = sizeof(actual);
        if (::getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &actual, &actual_len) == 0 && actual > 0) {
            actual_bytes = static_cast<std::uint32_t>(actual);
            if (actual_bytes < 1024U * 1024U) {
                core::log_warn(
                    core::kLogVideo,
                    "udp SO_RCVBUF clamped requested={} actual={} (check net.core.rmem_max)",
                    requested, actual_bytes);
            }
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(static_cast<std::uint16_t>(port));

        if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            const int saved = errno;
            ::close(fd);
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "udp socket bind failed", saved));
        }
        return fd;
    }

    void notify_loop() noexcept {
        if (event_fd_ >= 0) {
            const std::uint64_t one = 1;
            const auto ignored = ::write(event_fd_, &one, sizeof(one));
            (void)ignored;
        }
    }

    void drain_eventfd() noexcept {
        if (event_fd_ < 0) {
            return;
        }
        std::uint64_t val = 0;
        while (::read(event_fd_, &val, sizeof(val)) > 0) {}
    }

    void handle_rebind(int epoll_fd) {
        std::uint32_t target = 0;
        {
            std::lock_guard lock{rebind_mutex_};
            if (!rebind_pending_) {
                return;
            }
            target = rebind_target_port_;
        }

        std::uint32_t actual_rcvbuf = 0;
        auto next_fd = open_udp_socket(target, config_.rcvbuf_bytes, actual_rcvbuf);
        bool ok = false;
        if (next_fd) {
            if (udp_fd_ >= 0) {
                (void)::epoll_ctl(epoll_fd, EPOLL_CTL_DEL, udp_fd_, nullptr);
                ::close(udp_fd_);
            }
            udp_fd_ = *next_fd;
            epoll_event ev{};
            ev.events = EPOLLIN;
            ev.data.fd = udp_fd_;
            (void)::epoll_ctl(epoll_fd, EPOLL_CTL_ADD, udp_fd_, &ev);
            reassembler_.reset();
            config_.udp_port = target;
            bound_port_.store(target, std::memory_order_release);
            actual_rcvbuf_bytes_.store(actual_rcvbuf, std::memory_order_release);
            ok = true;
            core::log_info(core::kLogVideo, "rebound udp_port={} rcvbuf={}", target, actual_rcvbuf);
        } else {
            core::log_error(
                core::kLogVideo, "rebind failed udp_port={} reason={}", target,
                core::error_code_name(next_fd.error().code));
        }

        {
            std::lock_guard lock{rebind_mutex_};
            rebind_pending_ = false;
            rebind_ok_ = ok;
            rebind_done_ = true;
        }
        rebind_cv_.notify_all();
    }

    void run_loop(std::stop_token token) {
        const int epfd = ::epoll_create1(EPOLL_CLOEXEC);
        if (epfd < 0) {
            core::log_error(core::kLogVideo, "epoll_create1 failed errno={}", errno);
            return;
        }

        auto add_fd = [epfd](int fd, std::uint32_t events) {
            if (fd < 0) {
                return;
            }
            epoll_event ev{};
            ev.events = events;
            ev.data.fd = fd;
            (void)::epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev);
        };
        add_fd(event_fd_, EPOLLIN);
        add_fd(udp_fd_, EPOLLIN);
        add_fd(server_.listen_fd(), EPOLLIN);

        std::array<std::array<std::byte, kRecvBufSize>, kRecvBatch> buffers{};
        std::array<iovec, kRecvBatch> iovs{};
        std::array<mmsghdr, kRecvBatch> msgs{};
        for (std::size_t i = 0; i < kRecvBatch; ++i) {
            iovs[i].iov_base = buffers[i].data();
            iovs[i].iov_len = buffers[i].size();
            msgs[i].msg_hdr.msg_iov = &iovs[i];
            msgs[i].msg_hdr.msg_iovlen = 1;
        }

        const auto on_frame = [this](const ReassembledFrameView& frame) {
            handle_assembled_frame(frame);
        };

        std::int64_t next_stats_ns = core::now_ns() + 250'000'000;

        while (!token.stop_requested() && running_.load(std::memory_order_acquire)) {
            epoll_event events[16]{};
            const int wait_ms = server_.has_pending_writes() ? 1 : 10;
            const int ready = ::epoll_wait(epfd, events, 16, wait_ms);
            if (ready < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }

            bool udp_ready = false;
            bool event_ready = false;
            for (int i = 0; i < ready; ++i) {
                const int fd = events[i].data.fd;
                if (fd == udp_fd_) {
                    udp_ready = true;
                } else if (fd == event_fd_) {
                    event_ready = true;
                }
            }

            if (event_ready) {
                drain_eventfd();
                handle_rebind(epfd);
            }

            if (udp_ready) {
                receive_udp_batch(buffers, msgs, on_frame);
            }

            const std::int64_t now_ns = core::now_ns();
            reassembler_.expire(now_ns);
            server_.poll();

            if (now_ns >= next_stats_ns) {
                publish_stats(now_ns);
                next_stats_ns = now_ns + 250'000'000;
            }
        }

        // 唤醒可能正在等待 rebind 的主线程。
        {
            std::lock_guard lock{rebind_mutex_};
            if (rebind_pending_) {
                rebind_pending_ = false;
                rebind_ok_ = false;
                rebind_done_ = true;
            }
        }
        rebind_cv_.notify_all();
        ::close(epfd);
    }

    void receive_udp_batch(
        std::array<std::array<std::byte, kRecvBufSize>, kRecvBatch>& buffers,
        std::array<mmsghdr, kRecvBatch>& msgs, const Reassembler::FrameCallback& on_frame) {
        for (;;) {
            const int count = ::recvmmsg(
                udp_fd_, msgs.data(), static_cast<unsigned int>(kRecvBatch), MSG_DONTWAIT, nullptr);
            if (count < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (count == 0) {
                break;
            }
            const std::int64_t batch_ns = core::now_ns();
            for (int i = 0; i < count; ++i) {
                const std::size_t len = msgs[i].msg_len;
                if (len > 0 && len <= kRecvBufSize) {
                    reassembler_.push_datagram(
                        std::span<const std::byte>{
                            buffers[static_cast<std::size_t>(i)].data(), len},
                        batch_ns, on_frame);
                }
            }
            if (static_cast<std::size_t>(count) < kRecvBatch) {
                break;
            }
        }
    }

    void handle_assembled_frame(const ReassembledFrameView& frame) {
        const auto nal_info = inspect_hevc_access_unit(frame.payload);
        (void)param_cache_.update(frame.payload, nal_info);

        const std::int64_t now_ns = core::now_ns();
        server_.push_frame(
            frame.frame_id, frame.first_pkt_mono_ns, frame.assembled_mono_ns, now_ns, frame.payload,
            nal_info, param_cache_);

        if (record_cb_) {
            RecordedVideoFrame rec{};
            rec.frame_id = frame.frame_id;
            rec.t_mono_ns = frame.assembled_mono_ns;
            rec.is_irap = nal_info.is_irap;
            rec.has_all_param_sets = nal_info.has_all_param_sets();
            rec.payload = frame.payload;
            rec.param_cache = &param_cache_;
            record_cb_(rec);
        }

        // 更新窗口统计与端到端重组转发延迟。
        ++window_frames_;
        window_bytes_ += frame.payload.size();
        if (frame.first_pkt_mono_ns > 0 && now_ns >= frame.first_pkt_mono_ns) {
            const auto delta_us =
                static_cast<std::uint64_t>((now_ns - frame.first_pkt_mono_ns) / 1'000);
            latency_us_[latency_pos_] = static_cast<std::uint32_t>(
                std::min<std::uint64_t>(delta_us, std::numeric_limits<std::uint32_t>::max()));
            latency_pos_ = (latency_pos_ + 1U) % kLatencyWindow;
            latency_count_ = std::min(kLatencyWindow, latency_count_ + 1U);
        }
    }

    [[nodiscard]] std::uint32_t latency_percentile_us(double percentile) const {
        if (latency_count_ == 0) {
            return 0;
        }
        std::array<std::uint32_t, kLatencyWindow> sorted{};
        std::copy_n(latency_us_.begin(), latency_count_, sorted.begin());
        const auto end_it = sorted.begin() + static_cast<std::ptrdiff_t>(latency_count_);
        std::sort(sorted.begin(), end_it);
        const auto idx = static_cast<std::size_t>(
            std::clamp(percentile, 0.0, 1.0) * static_cast<double>(latency_count_ - 1U));
        return sorted[idx];
    }

    void publish_stats(std::int64_t now_ns) {
        if (window_start_ns_ == 0) {
            window_start_ns_ = now_ns;
        }
        const std::int64_t elapsed_ns = now_ns - window_start_ns_;
        if (elapsed_ns >= 1'000'000'000) {
            const double sec = static_cast<double>(elapsed_ns) / 1e9;
            cached_fps_x10_ = static_cast<std::uint32_t>(
                std::min(6000.0, (static_cast<double>(window_frames_) / sec) * 10.0));
            cached_bitrate_kbps_ = static_cast<std::uint32_t>(
                std::min(1e9, (static_cast<double>(window_bytes_) * 8.0) / (sec * 1000.0)));
            window_frames_ = 0;
            window_bytes_ = 0;
            window_start_ns_ = now_ns;
        }

        const auto& rs = reassembler_.stats();
        VideoHealthStats snap{};
        snap.udp_port = bound_port_.load(std::memory_order_acquire);
        snap.fps_x10 = cached_fps_x10_;
        snap.bitrate_kbps = cached_bitrate_kbps_;
        snap.packets_received = rs.packets_received;
        snap.packets_rejected = rs.packets_rejected;
        snap.frames_assembled = rs.frames_assembled;
        snap.frames_dropped = rs.frames_dropped();
        snap.latency_p50_us = latency_percentile_us(0.50);
        snap.latency_p99_us = latency_percentile_us(0.99);
        snap.active_clients = server_.active_clients();
        snap.actual_rcvbuf_bytes = actual_rcvbuf_bytes_.load(std::memory_order_acquire);

        std::lock_guard lock{stats_mutex_};
        stats_snapshot_ = snap;
    }

    VideoReceiverConfig config_{};
    RecordFrameCallback record_cb_{};
    Reassembler reassembler_;
    ParamSetCache param_cache_;
    VideoServer server_;

    int udp_fd_{-1};
    int event_fd_{-1};
    std::atomic<bool> running_{false};
    std::atomic<std::uint32_t> bound_port_{0};
    std::atomic<std::uint32_t> actual_rcvbuf_bytes_{0};
    std::jthread thread_;

    std::mutex rebind_mutex_;
    std::condition_variable rebind_cv_;
    bool rebind_pending_{false};
    bool rebind_done_{false};
    bool rebind_ok_{false};
    std::uint32_t rebind_target_port_{0};

    std::int64_t window_start_ns_{0};
    std::uint64_t window_frames_{0};
    std::uint64_t window_bytes_{0};
    std::uint32_t cached_fps_x10_{0};
    std::uint32_t cached_bitrate_kbps_{0};
    std::array<std::uint32_t, kLatencyWindow> latency_us_{};
    std::size_t latency_pos_{0};
    std::size_t latency_count_{0};

    mutable std::mutex stats_mutex_;
    VideoHealthStats stats_snapshot_{};
};

} // namespace terminal::video
