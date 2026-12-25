#pragma once

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "core/error.hpp"
#include "video/hevc_nal.hpp"
#include "video/protocol.hpp"

namespace terminal::video {

inline constexpr std::size_t kVideoServerMaxClients = 2;
inline constexpr std::size_t kVideoServerMaxPendingFrames = 4;

struct VideoServerConfig {
    std::string socket_path;
    int allowed_peer_uid{-1}; // -1 自动采用当前进程 euid；-2 禁用（仅测试用）
    std::size_t max_pending_frames{kVideoServerMaxPendingFrames};
};

struct VideoServerStats {
    std::uint64_t accepted{0};
    std::uint64_t rejected_uid{0};
    std::uint64_t rejected_full{0};
    std::uint64_t disconnects{0};
    std::uint64_t frames_enqueued{0};
    std::uint64_t frames_sent{0};
    std::uint64_t frames_dropped_awaiting_irap{0};
    std::uint64_t frames_dropped_congestion{0};
    std::uint32_t active_clients{0};
};

// video.sock（AF_UNIX + SOCK_STREAM）单向低延迟推送服务端：
// - 新连接/拥塞严格执行 GOP 完整性守卫：一旦丢帧必清队列并等待下一个带参数集的 IRAP；
// - 自动为缺失 VPS/SPS/PPS 的 IRAP 前置注入缓存参数集，保证重连百毫秒级出画不花屏。
class VideoServer {
public:
    explicit VideoServer(VideoServerConfig config)
        : config_{std::move(config)} {
        if (config_.max_pending_frames == 0) {
            config_.max_pending_frames = 1;
        }
        if (config_.allowed_peer_uid == -1) {
            config_.allowed_peer_uid = static_cast<int>(::geteuid());
        }
    }

    ~VideoServer() { close(); }

    VideoServer(const VideoServer&) = delete;
    VideoServer& operator=(const VideoServer&) = delete;
    VideoServer(VideoServer&&) = delete;
    VideoServer& operator=(VideoServer&&) = delete;

    core::Result<void> open() {
        if (listen_fd_ >= 0) {
            return {};
        }
        if (config_.socket_path.empty()
            || config_.socket_path.size() + 1 > sizeof(sockaddr_un::sun_path)) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::InvalidArgument, "video socket path invalid"));
        }

        std::error_code ec;
        const std::filesystem::path sock_path{config_.socket_path};
        const auto parent = sock_path.parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "video socket mkdir failed", ec.value()));
            }
        }
        (void)::unlink(config_.socket_path.c_str());

        const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "video socket create failed", errno));
        }

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, config_.socket_path.data(), config_.socket_path.size());
        addr.sun_path[config_.socket_path.size()] = '\0';

        if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            const int saved = errno;
            ::close(fd);
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "video socket bind failed", saved));
        }
        (void)::chmod(config_.socket_path.c_str(), 0600);

        if (::listen(fd, 4) != 0) {
            const int saved = errno;
            ::close(fd);
            (void)::unlink(config_.socket_path.c_str());
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "video socket listen failed", saved));
        }

        listen_fd_ = fd;
        return {};
    }

    void close() noexcept {
        for (auto& client : clients_) {
            drop_client(client, false);
        }
        if (listen_fd_ >= 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
            if (!config_.socket_path.empty()) {
                (void)::unlink(config_.socket_path.c_str());
            }
        }
        stats_.active_clients = 0;
    }

    [[nodiscard]] bool is_open() const noexcept { return listen_fd_ >= 0; }
    [[nodiscard]] int listen_fd() const noexcept { return listen_fd_; }

    // 供外部 epoll 监听当前活跃客户端写就绪/断连事件。
    template <typename Callback>
    void for_each_client_fd(Callback&& cb) const {
        for (const auto& client : clients_) {
            if (client.fd >= 0) {
                cb(client.fd, !client.current_tx.empty() || !client.pending.empty());
            }
        }
    }

    void poll() {
        accept_pending();
        for (auto& client : clients_) {
            if (client.fd >= 0) {
                check_peer_closed(client);
                if (client.fd >= 0) {
                    flush_client(client);
                }
            }
        }
    }

    void push_frame(
        std::uint16_t frame_id, std::int64_t first_pkt_mono_ns, std::int64_t assembled_mono_ns,
        std::int64_t now_ns, std::span<const std::byte> au, const FrameNalInfo& nal_info,
        const ParamSetCache& param_cache) {
        if (au.empty() || au.size() > kMaxFrameBytes) {
            return;
        }
        accept_pending();

        const bool is_irap = nal_info.is_irap;
        for (auto& client : clients_) {
            if (client.fd < 0) {
                continue;
            }
            enqueue_for_client(
                client, frame_id, first_pkt_mono_ns, assembled_mono_ns, now_ns, au, nal_info,
                param_cache, is_irap);
            flush_client(client);
        }
    }

    [[nodiscard]] const VideoServerStats& stats() const noexcept { return stats_; }

    [[nodiscard]] std::uint32_t active_clients() const noexcept { return stats_.active_clients; }

    [[nodiscard]] bool has_pending_writes() const noexcept {
        for (const auto& client : clients_) {
            if (client.fd >= 0 && (!client.current_tx.empty() || !client.pending.empty())) {
                return true;
            }
        }
        return false;
    }

private:
    struct ClientSlot {
        int fd{-1};
        bool awaiting_irap{true};
        bool next_discontinuity{true};
        std::uint64_t tx_seq{0};
        std::vector<std::byte> current_tx;
        std::size_t current_offset{0};
        std::deque<std::vector<std::byte>> pending;
    };

    void accept_pending() {
        if (listen_fd_ < 0) {
            return;
        }
        for (;;) {
            const int fd = ::accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (fd < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }

            if (config_.allowed_peer_uid >= 0) {
                ucred cred{};
                socklen_t cred_len = sizeof(cred);
                if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cred_len) != 0
                    || static_cast<int>(cred.uid) != config_.allowed_peer_uid) {
                    ++stats_.rejected_uid;
                    ::close(fd);
                    continue;
                }
            }

            ClientSlot* free_slot = nullptr;
            for (auto& slot : clients_) {
                if (slot.fd < 0) {
                    free_slot = &slot;
                    break;
                }
            }
            if (free_slot == nullptr) {
                ++stats_.rejected_full;
                ::close(fd);
                continue;
            }

            // 适度增大发送缓冲以容纳单帧大 IDR，但不依赖内核调大。
            const int sndbuf = 1024 * 1024;
            (void)::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

            free_slot->fd = fd;
            free_slot->awaiting_irap = true;
            free_slot->next_discontinuity = true;
            free_slot->tx_seq = 0;
            free_slot->current_tx.clear();
            free_slot->current_offset = 0;
            free_slot->pending.clear();
            ++stats_.accepted;
            recount_clients();
        }
    }

    void enqueue_for_client(
        ClientSlot& client, std::uint16_t frame_id, std::int64_t first_pkt_mono_ns,
        std::int64_t assembled_mono_ns, std::int64_t now_ns, std::span<const std::byte> au,
        const FrameNalInfo& nal_info, const ParamSetCache& param_cache, bool is_irap) {
        if (client.awaiting_irap) {
            if (!is_irap) {
                ++stats_.frames_dropped_awaiting_irap;
                return;
            }
            if (!nal_info.has_all_param_sets() && !param_cache.complete()) {
                ++stats_.frames_dropped_awaiting_irap;
                return;
            }
            client.awaiting_irap = false;
        } else {
            // 低延迟与 GOP 完整性双守卫：
            // 1. 新 IRAP 到来时若已有旧积压，直接抛弃旧 GOP 积压跳至新 IRAP；
            // 2. 非 IRAP 遇队满时清空旧积压并转入 awaiting_irap，绝不让半截 GOP 流出导致花屏。
            if (is_irap && !client.pending.empty()) {
                stats_.frames_dropped_congestion += client.pending.size();
                client.pending.clear();
                client.next_discontinuity = true;
            } else if (client.pending.size() >= config_.max_pending_frames) {
                stats_.frames_dropped_congestion += client.pending.size() + 1U;
                client.pending.clear();
                client.awaiting_irap = true;
                client.next_discontinuity = true;
                return;
            }
        }

        std::uint16_t flags = 0;
        if (is_irap) {
            flags |= kFlagIrap;
        }
        if (client.next_discontinuity) {
            flags |= kFlagDiscontinuity;
            client.next_discontinuity = false;
        }

        std::span<const std::byte> payload = au;
        if (is_irap && !nal_info.has_all_param_sets()
            && param_cache.prepend_missing_into(au, nal_info, prepend_scratch_)) {
            if (prepend_scratch_.size() <= kMaxFrameBytes) {
                payload = prepend_scratch_;
                flags |= kFlagHasParamSets | kFlagInjectedParamSets;
            }
        } else if (nal_info.has_all_param_sets()) {
            flags |= kFlagHasParamSets;
        }

        StreamFrameHeader header{};
        header.version = kStreamVersion;
        header.flags = flags;
        header.frame_id = frame_id;
        header.payload_bytes = static_cast<std::uint32_t>(payload.size());
        header.first_pkt_mono_ns = first_pkt_mono_ns;
        header.assembled_mono_ns = assembled_mono_ns;
        header.sent_mono_ns = now_ns;
        header.seq = ++client.tx_seq;

        std::vector<std::byte> packet(kStreamHeaderBytes + payload.size());
        encode_stream_header(
            std::span<std::byte, kStreamHeaderBytes>{packet.data(), kStreamHeaderBytes}, header);
        std::memcpy(packet.data() + kStreamHeaderBytes, payload.data(), payload.size());

        client.pending.push_back(std::move(packet));
        ++stats_.frames_enqueued;
    }

    void check_peer_closed(ClientSlot& client) noexcept {
        char probe = 0;
        const ssize_t n = ::recv(client.fd, &probe, 1, MSG_PEEK | MSG_DONTWAIT);
        if (n == 0) {
            drop_client(client, true);
        } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            drop_client(client, true);
        }
    }

    void flush_client(ClientSlot& client) noexcept {
        while (client.fd >= 0) {
            if (client.current_tx.empty()) {
                if (client.pending.empty()) {
                    return;
                }
                client.current_tx = std::move(client.pending.front());
                client.pending.pop_front();
                client.current_offset = 0;
            }

            const std::size_t remaining = client.current_tx.size() - client.current_offset;
            const ssize_t sent = ::send(
                client.fd, client.current_tx.data() + client.current_offset, remaining,
                MSG_DONTWAIT | MSG_NOSIGNAL);
            if (sent < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    return;
                }
                drop_client(client, true);
                return;
            }
            if (sent == 0) {
                drop_client(client, true);
                return;
            }
            client.current_offset += static_cast<std::size_t>(sent);
            if (client.current_offset >= client.current_tx.size()) {
                client.current_tx.clear();
                client.current_offset = 0;
                ++stats_.frames_sent;
            }
        }
    }

    void drop_client(ClientSlot& client, bool count_disconnect) noexcept {
        if (client.fd >= 0) {
            ::close(client.fd);
            client.fd = -1;
            if (count_disconnect) {
                ++stats_.disconnects;
            }
        }
        client.current_tx.clear();
        client.current_offset = 0;
        client.pending.clear();
        client.awaiting_irap = true;
        client.next_discontinuity = true;
        recount_clients();
    }

    void recount_clients() noexcept {
        std::uint32_t count = 0;
        for (const auto& slot : clients_) {
            if (slot.fd >= 0) {
                ++count;
            }
        }
        stats_.active_clients = count;
    }

    VideoServerConfig config_{};
    int listen_fd_{-1};
    std::array<ClientSlot, kVideoServerMaxClients> clients_{};
    std::vector<std::byte> prepend_scratch_;
    VideoServerStats stats_{};
};

} // namespace terminal::video
