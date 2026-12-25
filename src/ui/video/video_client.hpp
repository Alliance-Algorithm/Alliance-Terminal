#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "core/clock.hpp"
#include "core/error.hpp"
#include "video/protocol.hpp"

namespace terminal::ui::video {

struct StreamFrame {
    terminal::video::StreamFrameHeader header{};
    std::int64_t recv_mono_ns{0};
    std::vector<std::byte> payload;
};

struct VideoClientConfig {
    std::string socket_path;
    int backoff_min_ms{100};
    int backoff_max_ms{2000};
    int poll_timeout_ms{50};
};

// 从非阻塞或阻塞 AF_UNIX SOCK_STREAM 读取确切 length 字节（响应 stop_token）。
inline core::Result<void> read_exact_interruptible(
    int fd, std::byte* dst, std::size_t length, const std::stop_token& token,
    int poll_timeout_ms = 50) {
    std::size_t got = 0;
    while (got < length) {
        if (token.stop_requested()) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Closed, "video client stopped"));
        }
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        const int prc = ::poll(&pfd, 1, poll_timeout_ms);
        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "video client poll failed", errno));
        }
        if (prc == 0) {
            continue;
        }
        if ((pfd.revents & (POLLERR | POLLNVAL)) != 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Closed, "video client socket error"));
        }
        const ssize_t n = ::recv(fd, dst + got, length - got, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "video client recv failed", errno));
        }
        if (n == 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Closed, "video server closed connection"));
        }
        got += static_cast<std::size_t>(n);
    }
    return {};
}

// 连接 video.sock 的后台流式接收器：自动指数退避重连，收到完整 HEVC 访问单元即触发回调。
class VideoClient {
public:
    using FrameCallback = std::function<void(StreamFrame&&)>;
    using ConnectionCallback = std::function<void(bool)>;

    explicit VideoClient(
        VideoClientConfig config, FrameCallback on_frame, ConnectionCallback on_conn = {})
        : config_{std::move(config)}
        , on_frame_{std::move(on_frame)}
        , on_conn_{std::move(on_conn)} {
        config_.backoff_min_ms = std::max(20, config_.backoff_min_ms);
        config_.backoff_max_ms = std::max(config_.backoff_min_ms, config_.backoff_max_ms);
        config_.poll_timeout_ms = std::clamp(config_.poll_timeout_ms, 10, 500);
    }

    ~VideoClient() { stop(); }

    VideoClient(const VideoClient&) = delete;
    VideoClient& operator=(const VideoClient&) = delete;
    VideoClient(VideoClient&&) = delete;
    VideoClient& operator=(VideoClient&&) = delete;

    void start() {
        if (running_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        thread_ = std::jthread([this](std::stop_token token) { run(std::move(token)); });
    }

    void stop() {
        if (!running_.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        thread_.request_stop();
        if (thread_.joinable()) {
            thread_.join();
        }
        set_connected(false);
    }

    [[nodiscard]] bool connected() const noexcept {
        return connected_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t frames_received() const noexcept {
        return frames_received_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint64_t reconnects() const noexcept {
        return reconnects_.load(std::memory_order_relaxed);
    }

private:
    static int connect_unix_stream(const std::string& path) noexcept {
        if (path.empty() || path.size() + 1 > sizeof(sockaddr_un::sun_path)) {
            return -1;
        }
        const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return -1;
        }
        const int rcvbuf = 1024 * 1024;
        (void)::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, path.data(), path.size());
        addr.sun_path[path.size()] = '\0';

        if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::close(fd);
            return -1;
        }
        return fd;
    }

    void set_connected(bool value) {
        const bool prev = connected_.exchange(value, std::memory_order_acq_rel);
        if (prev != value && on_conn_) {
            on_conn_(value);
        }
    }

    void sleep_interruptible(int total_ms, const std::stop_token& token) const {
        int elapsed = 0;
        while (elapsed < total_ms && !token.stop_requested()) {
            const int step = std::min(25, total_ms - elapsed);
            std::this_thread::sleep_for(std::chrono::milliseconds(step));
            elapsed += step;
        }
    }

    void run(std::stop_token token) {
        int backoff_ms = config_.backoff_min_ms;
        bool had_connection = false;
        std::array<std::byte, terminal::video::kStreamHeaderBytes> hdr_buf{};

        while (!token.stop_requested() && running_.load(std::memory_order_acquire)) {
            const int fd = connect_unix_stream(config_.socket_path);
            if (fd < 0) {
                set_connected(false);
                sleep_interruptible(backoff_ms, token);
                backoff_ms = std::min(config_.backoff_max_ms, backoff_ms * 2);
                continue;
            }

            if (had_connection) {
                ++reconnects_;
            }
            had_connection = true;
            backoff_ms = config_.backoff_min_ms;
            set_connected(true);

            while (!token.stop_requested() && running_.load(std::memory_order_acquire)) {
                auto hres = read_exact_interruptible(
                    fd, hdr_buf.data(), hdr_buf.size(), token, config_.poll_timeout_ms);
                if (!hres) {
                    break;
                }
                auto parsed = terminal::video::decode_stream_header(hdr_buf);
                if (!parsed) {
                    break;
                }
                StreamFrame frame{};
                frame.header = *parsed;
                frame.payload.resize(frame.header.payload_bytes);
                auto bres = read_exact_interruptible(
                    fd, frame.payload.data(), frame.payload.size(), token, config_.poll_timeout_ms);
                if (!bres) {
                    break;
                }
                frame.recv_mono_ns = core::now_ns();
                ++frames_received_;
                if (on_frame_) {
                    on_frame_(std::move(frame));
                }
            }

            ::close(fd);
            set_connected(false);
            if (!token.stop_requested()) {
                sleep_interruptible(backoff_ms, token);
                backoff_ms = std::min(config_.backoff_max_ms, backoff_ms * 2);
            }
        }
        set_connected(false);
    }

    VideoClientConfig config_{};
    FrameCallback on_frame_{};
    ConnectionCallback on_conn_{};
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<std::uint64_t> frames_received_{0};
    std::atomic<std::uint64_t> reconnects_{0};
    std::jthread thread_;
};

} // namespace terminal::ui::video
