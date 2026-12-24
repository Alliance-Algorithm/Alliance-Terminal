// 假 RMCS 终端桥：UDS server，向客户端发 75 Hz UpData 与 1 Hz Health，收 DownData。
// 仅用于开发联调与测试；故障注入见 --drop/--slow/--stall。

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "rm/terminal.pb.h"
#include "rm_proto/codec.hpp"
#include "terminal_ipc/control_link.hpp"
#include "terminal_ipc/frame.hpp"
#include "terminal_ipc/session.hpp"

namespace {

namespace link = terminal::link;
namespace rmmsg = rm::terminal;

volatile std::sig_atomic_t g_stop = 0;
std::int64_t g_start_ns = 0;

std::int64_t now_ns() { return link::monotonic_now_ns(); }

void on_signal(int) { g_stop = 1; }

void log_line(const char* level, const char* module, const char* format, ...) {
    const auto now = now_ns();
    const auto elapsed_s = now >= g_start_ns ? (now - g_start_ns) / 1'000'000'000 : 0;

    std::printf("[%04lld][%s][%s] ", static_cast<long long>(elapsed_s), level, module);
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::putchar('\n');
    std::fflush(stdout);
}

std::string link_error(const link::Error& error) {
    std::string text{link::error_code_name(error.code)};
    if (error.sys_errno != 0) {
        text += ":";
        text += std::strerror(error.sys_errno);
    }
    return text;
}

struct Options {
    std::string socket_path = "/tmp/alliance-terminal-sim/control.sock";
    double duration_s = 0.0;
    unsigned up_hz = 75;
    unsigned health_hz = 1;
    unsigned stats_hz = 1;
    unsigned payload_bytes = 60;
    unsigned socket_mode = 0600;
    std::uint32_t ack_version = link::kControlProtoVersion;
    std::string protocol_rev = "2027-V1.0.0";
    int allowed_uid = -1;
    bool no_hello_ack = false;
    double drop_after = -1.0;
    double drop_every = 0.0;
    double slow_after = -1.0;
    double slow_for = 2.0;
    double stall_after = -1.0;
    double stall_for = 2.0;
};

void print_usage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "\n"
        "  --socket PATH          control socket (default "
        "/tmp/alliance-terminal-sim/control.sock)\n"
        "  --socket-mode OCTAL    socket file mode (default 0600)\n"
        "  --allowed-uid UID      reject peers with another uid, -1 disables (default -1)\n"
        "  --duration SEC         run time, 0 = until SIGINT/SIGTERM (default 0)\n"
        "  --up-hz HZ             UpData rate (default 75)\n"
        "  --health-hz HZ         Health rate (default 1)\n"
        "  --payload-bytes N      CustomControl.data length, 0..60 (default 60)\n"
        "  --stats-hz HZ          periodic status line, 0 disables (default 1)\n"
        "  --ack-version N        HelloAck.proto_version, !=2 simulates a bad peer\n"
        "  --no-hello-ack         stay silent after Hello (client handshake timeout)\n"
        "  --drop-after SEC       close the client once after SEC seconds\n"
        "  --drop-every SEC       close the client every SEC seconds\n"
        "  --slow-after SEC       stop reading DownData after SEC seconds\n"
        "  --slow-for SEC         slow-read window length (default 2)\n"
        "  --stall-after SEC      stop sending UpData after SEC seconds\n"
        "  --stall-for SEC        stall window length (default 2)\n"
        "  --protocol-rev STR     HelloAck.protocol_rev (default 2027-V1.0.0)\n"
        "  --help                 show this help\n",
        argv0);
}

bool parse_double(const char* text, double& out) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(text, &end);
    if (errno != 0 || end == text || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    out = value;
    return true;
}

bool parse_unsigned(const char* text, unsigned& out) {
    if (text == nullptr || *text == '\0' || *text == '-') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value > 1'000'000UL) {
        return false;
    }
    out = static_cast<unsigned>(value);
    return true;
}

bool parse_int(const char* text, int& out) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < -1 || value > 1'000'000L) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

bool parse_mode(const char* text, unsigned& out) {
    if (text == nullptr || *text == '\0' || *text == '-') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long value = std::strtoul(text, &end, 8);
    if (errno != 0 || end == text || *end != '\0' || value > 0777UL) {
        return false;
    }
    out = static_cast<unsigned>(value);
    return true;
}

std::int64_t seconds_to_ns(double seconds) {
    return static_cast<std::int64_t>(seconds * 1'000'000'000.0);
}

struct Stats {
    std::uint64_t up_tx = 0;
    std::uint64_t up_eagain = 0;
    std::uint64_t health_tx = 0;
    std::uint64_t down_rx = 0;
    std::uint64_t down_bad = 0;
    std::uint64_t handshakes = 0;
    std::uint64_t hello_rejected = 0;
    std::uint64_t disconnects = 0;
    std::uint64_t faults = 0;
    std::uint64_t unknown_frames = 0;
};

enum class Phase { Listening, WaitHello, Active };

class SimServer {
public:
    SimServer(const Options& options, link::Listener listener, std::span<const std::byte> payload)
        : options_{options}
        , listener_{std::move(listener)}
        , payload_{payload} {}

    int run() {
        const std::int64_t start = now_ns();
        const std::int64_t end =
            options_.duration_s > 0.0 ? start + seconds_to_ns(options_.duration_s) : 0;
        const std::int64_t up_period = 1'000'000'000 / options_.up_hz;
        const std::int64_t health_period = 1'000'000'000 / options_.health_hz;
        const std::int64_t stats_period =
            options_.stats_hz == 0 ? 0 : 1'000'000'000 / options_.stats_hz;

        std::int64_t drop_at =
            options_.drop_after >= 0.0 ? start + seconds_to_ns(options_.drop_after) : 0;
        std::int64_t next_drop =
            options_.drop_every > 0.0 ? start + seconds_to_ns(options_.drop_every) : 0;

        std::int64_t next_up = start;
        std::int64_t next_health = start + health_period;
        std::int64_t next_stats = stats_period == 0 ? 0 : start + stats_period;

        while (g_stop == 0 && (end == 0 || now_ns() < end)) {
            std::int64_t now = now_ns();

            if (session_) {
                if (drop_at != 0 && now >= drop_at && phase_ != Phase::Listening) {
                    ++stats_.faults;
                    drop_at = 0;
                    close_session("fault_drop_once");
                } else if (next_drop != 0 && now >= next_drop && phase_ != Phase::Listening) {
                    ++stats_.faults;
                    close_session("fault_drop_periodic");
                    next_drop = now + seconds_to_ns(options_.drop_every);
                }
            }

            if (phase_ == Phase::WaitHello && now >= handshake_deadline_) {
                log_line("WARN", "UDS", "handshake timeout");
                close_session("handshake_timeout");
            }

            const bool slow = in_window(now, options_.slow_after, options_.slow_for);
            const bool stalled = in_window(now, options_.stall_after, options_.stall_for);

            pollfd fds[2]{};
            nfds_t count = 0;
            int listener_index = -1;
            int client_index = -1;
            if (phase_ == Phase::Listening) {
                listener_index = static_cast<int>(count);
                fds[count++] = pollfd{listener_.fd(), POLLIN, 0};
            }
            if (session_) {
                client_index = static_cast<int>(count);
                fds[count++] = pollfd{session_->fd(), static_cast<short>(slow ? 0 : POLLIN), 0};
            }

            const int timeout_ms = compute_timeout(
                now, end, phase_ == Phase::Active && !stalled ? next_up : 0,
                phase_ == Phase::Active ? next_health : 0,
                phase_ == Phase::WaitHello ? handshake_deadline_ : 0, next_stats,
                drop_at != 0 && phase_ != Phase::Listening ? drop_at : 0,
                next_drop != 0 && phase_ != Phase::Listening ? next_drop : 0);

            const int rc = ::poll(count == 0 ? nullptr : fds, count, timeout_ms);
            if (rc < 0) {
                if (errno == EINTR) {
                    continue;
                }
                log_line("ERROR", "UDS", "poll failed errno=%d", errno);
                break;
            }

            now = now_ns();

            if (rc > 0 && listener_index >= 0 && (fds[listener_index].revents & POLLIN) != 0) {
                accept_client(now);
            }

            if (rc > 0 && session_ && client_index >= 0
                && (fds[client_index].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0) {
                if (slow && (fds[client_index].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                    close_session("peer_closed");
                } else {
                    drain_client(slow);
                }
            }

            if (session_ && phase_ == Phase::WaitHello && now >= handshake_deadline_) {
                log_line("WARN", "UDS", "handshake timeout");
                close_session("handshake_timeout");
            }

            if (session_ && phase_ == Phase::Active) {
                if (!stalled && now >= next_up) {
                    send_up(now);
                    next_up += up_period;
                    if (next_up <= now) {
                        next_up = now + up_period;
                    }
                }
                if (now >= next_health) {
                    send_health();
                    next_health += health_period;
                    if (next_health <= now) {
                        next_health = now + health_period;
                    }
                }
            }

            if (next_stats != 0 && now >= next_stats) {
                print_stats();
                next_stats += stats_period;
                if (next_stats <= now) {
                    next_stats = now + stats_period;
                }
            }
        }

        if (session_) {
            total_rx_gaps_ += session_->stats().rx_gaps;
            session_->close();
            session_.reset();
        }
        print_summary();
        return 0;
    }

private:
    static bool in_window(std::int64_t now, double after_s, double for_s) {
        if (after_s < 0.0 || for_s <= 0.0) {
            return false;
        }
        const auto begin = g_start_ns + seconds_to_ns(after_s);
        return now >= begin && now < begin + seconds_to_ns(for_s);
    }

    static int compute_timeout(
        std::int64_t now, std::int64_t end, std::int64_t next_up, std::int64_t next_health,
        std::int64_t handshake_deadline, std::int64_t next_stats, std::int64_t drop_at,
        std::int64_t next_drop) {
        std::int64_t deadline = 0;
        const auto consider = [&deadline](std::int64_t value) {
            if (value != 0 && (deadline == 0 || value < deadline)) {
                deadline = value;
            }
        };
        consider(end);
        consider(next_up);
        consider(next_health);
        consider(handshake_deadline);
        consider(next_stats);
        consider(drop_at);
        consider(next_drop);
        if (deadline == 0) {
            return 100;
        }
        const std::int64_t wait_ns = deadline - now;
        if (wait_ns <= 0) {
            return 0;
        }
        const std::int64_t wait_ms = std::min<std::int64_t>((wait_ns + 999'999) / 1'000'000, 10);
        return static_cast<int>(wait_ms);
    }

    void accept_client(std::int64_t now) {
        auto accepted = listener_.accept();
        if (!accepted) {
            if (accepted.error().code == link::ErrorCode::WouldBlock) {
                return;
            }
            log_line("WARN", "UDS", "accept failed error=%s", link_error(accepted.error()).c_str());
            return;
        }

        const auto cred = accepted->peer_cred();
        if (options_.allowed_uid >= 0
            && (!cred || cred->uid != static_cast<uid_t>(options_.allowed_uid))) {
            log_line(
                "WARN", "UDS", "reject peer uid=%d expected=%d",
                cred ? static_cast<int>(cred->uid) : -1, options_.allowed_uid);
            return;
        }

        link::SessionOptions session_options{};
        session_options.role = link::Role::Acceptor;
        session_options.max_body_bytes = static_cast<std::uint32_t>(link::kControlMaxBodyBytes);
        session_.emplace(std::move(*accepted), session_options);
        session_->begin_handshake();
        phase_ = Phase::WaitHello;
        handshake_deadline_ = now + 2'000'000'000;
        log_line("INFO", "UDS", "accepted peer_uid=%d", cred ? static_cast<int>(cred->uid) : -1);
    }

    void drain_client(bool slow) {
        if (slow) {
            return;
        }

        while (true) {
            auto frame = session_->recv(recv_buffer_);
            if (!frame) {
                if (frame.error().code == link::ErrorCode::WouldBlock) {
                    return;
                }
                if (frame.error().code == link::ErrorCode::Closed) {
                    close_session("peer_closed");
                } else {
                    log_line(
                        "WARN", "UDS", "receive failed error=%s",
                        link_error(frame.error()).c_str());
                    close_session("receive_error");
                }
                return;
            }

            if (phase_ == Phase::WaitHello) {
                handle_hello(*frame);
                if (!session_) {
                    return;
                }
                continue;
            }

            if (frame->header.msg_type == link::kMsgDownData) {
                handle_down_data(frame->body);
            } else {
                ++stats_.unknown_frames;
            }
        }
    }

    void handle_hello(const link::FrameView& frame) {
        if (frame.header.msg_type != link::kMsgHello) {
            log_line("WARN", "UDS", "expected HELLO got msg_type=%u", frame.header.msg_type);
            close_session("protocol");
            return;
        }

        auto hello = link::decode_hello(frame.body);
        if (!hello) {
            log_line("WARN", "UDS", "bad HELLO error=%s", link_error(hello.error()).c_str());
            close_session("protocol");
            return;
        }

        const bool version_ok = hello->proto_version == link::kControlProtoVersion;
        if (options_.no_hello_ack) {
            const std::string client_version{hello->client_version};
            log_line("WARN", "UDS", "HELLO without ACK client_version=%s", client_version.c_str());
            return;
        }

        if (!send_hello_ack()) {
            return;
        }

        if (!version_ok) {
            ++stats_.hello_rejected;
            log_line(
                "WARN", "UDS", "version mismatch peer=%u local=%u", hello->proto_version,
                link::kControlProtoVersion);
            close_session("version_mismatch");
            return;
        }

        if (options_.ack_version != link::kControlProtoVersion) {
            ++stats_.hello_rejected;
            log_line("WARN", "UDS", "bad ACK version=%u", options_.ack_version);
            close_session("bad_ack_version");
            return;
        }

        session_->activate();
        phase_ = Phase::Active;
        ++stats_.handshakes;
        const std::string client_version{hello->client_version};
        log_line(
            "INFO", "UDS", "handshake ok client_version=%s protocol=%s", client_version.c_str(),
            options_.protocol_rev.c_str());
    }

    bool send_hello_ack() {
        link::HelloAck ack{};
        ack.proto_version = options_.ack_version;
        ack.capabilities = link::kCapUpData | link::kCapDownData | link::kCapHealth;
        ack.protocol_rev = options_.protocol_rev;

        std::array<std::byte, 256> body{};
        const auto body_size = link::encode_hello_ack(ack, body);
        if (!body_size) {
            log_line("ERROR", "UDS", "encode HELLO_ACK failed");
            close_session("encode_error");
            return false;
        }

        const auto frame_size = session_->prepare(
            link::kMsgHelloAck, std::span<const std::byte>{body.data(), *body_size}, frame_buffer_);
        if (!frame_size) {
            log_line(
                "ERROR", "UDS", "prepare HELLO_ACK failed error=%s",
                link_error(frame_size.error()).c_str());
            close_session("encode_error");
            return false;
        }

        const auto sent =
            session_->send_prepared(std::span<const std::byte>{frame_buffer_.data(), *frame_size});
        if (!sent) {
            log_line(
                "WARN", "UDS", "send HELLO_ACK failed error=%s", link_error(sent.error()).c_str());
            close_session("send_error");
            return false;
        }
        return true;
    }

    void handle_down_data(std::span<const std::byte> body) {
        auto down = link::decode_down_data(body);
        if (!down) {
            ++stats_.down_bad;
            return;
        }
        if (down->channel != link::kChannelCustomByteBlock) {
            ++stats_.down_bad;
            return;
        }
        const auto bytes = std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(down->payload.data()), down->payload.size()};
        const auto decoded = rm::proto::decode(rm::proto::kCustomByteBlockTopicId, bytes);
        if (!decoded) {
            ++stats_.down_bad;
            return;
        }
        const auto* block = std::get_if<rmmsg::CustomByteBlock>(&*decoded);
        if (block == nullptr || block->data().size() > 300) {
            ++stats_.down_bad;
            return;
        }
        ++stats_.down_rx;
    }

    void send_up(std::int64_t now) {
        if (!session_) {
            return;
        }
        link::UpData up{};
        up.channel = link::kChannelCustomControl;
        up.t_src_ns = now;
        up.payload = payload_;

        const auto body_size = link::encode_up_data(up, body_buffer_);
        if (!body_size) {
            log_line("ERROR", "IPC", "encode UP_DATA failed");
            close_session("encode_error");
            return;
        }
        const auto frame_size = session_->prepare(
            link::kMsgUpData, std::span<const std::byte>{body_buffer_.data(), *body_size},
            frame_buffer_);
        if (!frame_size) {
            log_line(
                "ERROR", "IPC", "prepare UP_DATA failed error=%s",
                link_error(frame_size.error()).c_str());
            close_session("encode_error");
            return;
        }
        const auto sent =
            session_->send_prepared(std::span<const std::byte>{frame_buffer_.data(), *frame_size});
        if (!sent) {
            if (sent.error().code == link::ErrorCode::WouldBlock) {
                ++stats_.up_eagain;
                return;
            }
            log_line(
                "WARN", "IPC", "send UP_DATA failed error=%s", link_error(sent.error()).c_str());
            close_session("send_error");
            return;
        }
        ++stats_.up_tx;
    }

    void send_health() {
        if (!session_) {
            return;
        }
        link::Health health{};
        health.state = 0b111U;
        health.load_pct = 0;

        const auto body_size = link::encode_health(health, body_buffer_);
        if (!body_size) {
            return;
        }
        const auto frame_size = session_->prepare(
            link::kMsgHealth, std::span<const std::byte>{body_buffer_.data(), *body_size},
            frame_buffer_);
        if (!frame_size) {
            return;
        }
        const auto sent =
            session_->send_prepared(std::span<const std::byte>{frame_buffer_.data(), *frame_size});
        if (sent) {
            ++stats_.health_tx;
        } else if (sent.error().code != link::ErrorCode::WouldBlock) {
            log_line(
                "WARN", "IPC", "send HEALTH failed error=%s", link_error(sent.error()).c_str());
            close_session("send_error");
        }
    }

    void close_session(const char* reason) {
        if (!session_) {
            phase_ = Phase::Listening;
            return;
        }
        total_rx_gaps_ += session_->stats().rx_gaps;
        session_->close();
        session_.reset();
        phase_ = Phase::Listening;
        ++stats_.disconnects;
        log_line("INFO", "UDS", "disconnected reason=%s", reason);
    }

    void print_stats() const {
        log_line(
            "INFO", "IPC", "state=%s up_tx=%llu down_rx=%llu handshakes=%llu disconnects=%llu",
            phase_name(), static_cast<unsigned long long>(stats_.up_tx),
            static_cast<unsigned long long>(stats_.down_rx),
            static_cast<unsigned long long>(stats_.handshakes),
            static_cast<unsigned long long>(stats_.disconnects));
    }

    void print_summary() const {
        const auto rx_gaps = total_rx_gaps_ + (session_ ? session_->stats().rx_gaps : 0);
        std::printf(
            "SUMMARY rmcs_sim up_tx=%llu up_eagain=%llu health_tx=%llu down_rx=%llu "
            "down_bad=%llu handshakes=%llu hello_rejected=%llu disconnects=%llu faults=%llu "
            "unknown_frames=%llu rx_gaps=%llu\n",
            static_cast<unsigned long long>(stats_.up_tx),
            static_cast<unsigned long long>(stats_.up_eagain),
            static_cast<unsigned long long>(stats_.health_tx),
            static_cast<unsigned long long>(stats_.down_rx),
            static_cast<unsigned long long>(stats_.down_bad),
            static_cast<unsigned long long>(stats_.handshakes),
            static_cast<unsigned long long>(stats_.hello_rejected),
            static_cast<unsigned long long>(stats_.disconnects),
            static_cast<unsigned long long>(stats_.faults),
            static_cast<unsigned long long>(stats_.unknown_frames),
            static_cast<unsigned long long>(rx_gaps));
        std::fflush(stdout);
    }

    const char* phase_name() const {
        switch (phase_) {
        case Phase::Listening: return "listening";
        case Phase::WaitHello: return "handshake";
        case Phase::Active: return "active";
        }
        return "unknown";
    }

    Options options_;
    link::Listener listener_;
    std::span<const std::byte> payload_;
    std::optional<link::Session> session_;
    Phase phase_ = Phase::Listening;
    std::int64_t handshake_deadline_ = 0;
    Stats stats_;
    std::uint64_t total_rx_gaps_ = 0;
    std::array<std::byte, link::kHeaderBytes + link::kControlMaxBodyBytes> frame_buffer_{};
    std::array<std::byte, link::kControlMaxBodyBytes> body_buffer_{};
    std::array<std::byte, link::kHeaderBytes + link::kControlMaxBodyBytes> recv_buffer_{};
};

} // namespace

int main(int argc, char** argv) {
    Options options;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        const auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", name);
                std::exit(2);
            }
            return argv[++i];
        };

        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--socket") {
            options.socket_path = next("--socket");
        } else if (arg == "--socket-mode") {
            if (!parse_mode(next("--socket-mode"), options.socket_mode)) {
                std::fprintf(stderr, "invalid --socket-mode\n");
                return 2;
            }
        } else if (arg == "--allowed-uid") {
            if (!parse_int(next("--allowed-uid"), options.allowed_uid)) {
                std::fprintf(stderr, "invalid --allowed-uid\n");
                return 2;
            }
        } else if (arg == "--duration") {
            if (!parse_double(next("--duration"), options.duration_s) || options.duration_s < 0.0
                || options.duration_s > 86400.0) {
                std::fprintf(stderr, "invalid --duration\n");
                return 2;
            }
        } else if (arg == "--up-hz") {
            if (!parse_unsigned(next("--up-hz"), options.up_hz) || options.up_hz == 0
                || options.up_hz > 1000) {
                std::fprintf(stderr, "invalid --up-hz (1..1000)\n");
                return 2;
            }
        } else if (arg == "--health-hz") {
            if (!parse_unsigned(next("--health-hz"), options.health_hz) || options.health_hz == 0
                || options.health_hz > 1000) {
                std::fprintf(stderr, "invalid --health-hz (1..1000)\n");
                return 2;
            }
        } else if (arg == "--stats-hz") {
            if (!parse_unsigned(next("--stats-hz"), options.stats_hz) || options.stats_hz > 100) {
                std::fprintf(stderr, "invalid --stats-hz (0..100)\n");
                return 2;
            }
        } else if (arg == "--payload-bytes") {
            if (!parse_unsigned(next("--payload-bytes"), options.payload_bytes)
                || options.payload_bytes > 60) {
                std::fprintf(stderr, "invalid --payload-bytes (0..60)\n");
                return 2;
            }
        } else if (arg == "--ack-version") {
            unsigned value = link::kControlProtoVersion;
            if (!parse_unsigned(next("--ack-version"), value) || value == 0 || value > 1000) {
                std::fprintf(stderr, "invalid --ack-version\n");
                return 2;
            }
            options.ack_version = value;
        } else if (arg == "--no-hello-ack") {
            options.no_hello_ack = true;
        } else if (arg == "--protocol-rev") {
            options.protocol_rev = next("--protocol-rev");
            if (options.protocol_rev.size() > 200) {
                std::fprintf(stderr, "invalid --protocol-rev (too long)\n");
                return 2;
            }
        } else if (arg == "--drop-after") {
            if (!parse_double(next("--drop-after"), options.drop_after) || options.drop_after < 0.0
                || options.drop_after > 86400.0) {
                std::fprintf(stderr, "invalid --drop-after\n");
                return 2;
            }
        } else if (arg == "--drop-every") {
            if (!parse_double(next("--drop-every"), options.drop_every) || options.drop_every <= 0.0
                || options.drop_every > 86400.0) {
                std::fprintf(stderr, "invalid --drop-every\n");
                return 2;
            }
        } else if (arg == "--slow-after") {
            if (!parse_double(next("--slow-after"), options.slow_after) || options.slow_after < 0.0
                || options.slow_after > 86400.0) {
                std::fprintf(stderr, "invalid --slow-after\n");
                return 2;
            }
        } else if (arg == "--slow-for") {
            if (!parse_double(next("--slow-for"), options.slow_for) || options.slow_for <= 0.0
                || options.slow_for > 86400.0) {
                std::fprintf(stderr, "invalid --slow-for\n");
                return 2;
            }
        } else if (arg == "--stall-after") {
            if (!parse_double(next("--stall-after"), options.stall_after)
                || options.stall_after < 0.0 || options.stall_after > 86400.0) {
                std::fprintf(stderr, "invalid --stall-after\n");
                return 2;
            }
        } else if (arg == "--stall-for") {
            if (!parse_double(next("--stall-for"), options.stall_for) || options.stall_for <= 0.0
                || options.stall_for > 86400.0) {
                std::fprintf(stderr, "invalid --stall-for\n");
                return 2;
            }
        } else {
            std::fprintf(stderr, "unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    if (options.socket_path.empty()) {
        std::fprintf(stderr, "socket path is empty\n");
        return 2;
    }

    g_start_ns = now_ns();

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);

    const std::filesystem::path socket_path{options.socket_path};
    if (socket_path.has_parent_path()) {
        std::error_code error;
        std::filesystem::create_directories(socket_path.parent_path(), error);
        if (error) {
            std::fprintf(
                stderr, "cannot create socket directory %s: %s\n",
                socket_path.parent_path().c_str(), error.message().c_str());
            return 2;
        }
    }
    auto address = link::UnixAddress::path(options.socket_path);
    if (!address) {
        std::fprintf(stderr, "bad socket path: %s\n", options.socket_path.c_str());
        return 2;
    }

    struct stat socket_stat {};
    if (::lstat(options.socket_path.c_str(), &socket_stat) == 0) {
        if (!S_ISSOCK(socket_stat.st_mode)) {
            std::fprintf(
                stderr, "refusing to remove non-socket path: %s\n", options.socket_path.c_str());
            return 2;
        }
        auto probe = link::Socket::connect(*address);
        if (probe) {
            std::fprintf(
                stderr, "refusing to remove live socket: %s\n", options.socket_path.c_str());
            return 2;
        }
        if (probe.error().sys_errno != ECONNREFUSED && probe.error().sys_errno != ENOENT) {
            std::fprintf(
                stderr, "cannot probe socket path: %s\n", std::strerror(probe.error().sys_errno));
            return 2;
        }
        if (::unlink(options.socket_path.c_str()) != 0) {
            std::fprintf(stderr, "cannot remove stale socket: %s\n", std::strerror(errno));
            return 2;
        }
    } else if (errno != ENOENT) {
        std::fprintf(stderr, "cannot stat socket path: %s\n", std::strerror(errno));
        return 2;
    }

    auto listener = link::Listener::open(*address, 1);
    if (!listener) {
        std::fprintf(
            stderr, "cannot listen on %s: %s\n", options.socket_path.c_str(),
            link_error(listener.error()).c_str());
        return 2;
    }
    if (::chmod(options.socket_path.c_str(), static_cast<mode_t>(options.socket_mode)) != 0) {
        std::fprintf(stderr, "cannot chmod socket: %s\n", std::strerror(errno));
        listener->close();
        ::unlink(options.socket_path.c_str());
        return 2;
    }

    rmmsg::CustomControl control;
    if (options.payload_bytes > 0) {
        std::string data(options.payload_bytes, '\0');
        for (std::size_t i = 0; i < data.size(); ++i) {
            data[i] = static_cast<char>((i * 7U) & 0xFFU);
        }
        control.set_data(data);
    }
    const auto encoded = rm::proto::encode(control);
    std::vector<std::byte> payload(encoded.bytes.size());
    if (!payload.empty()) {
        std::memcpy(payload.data(), encoded.bytes.data(), payload.size());
    }

    log_line(
        "INFO", "UDS", "listen path=%s mode=%03o up_hz=%u health_hz=%u",
        options.socket_path.c_str(), options.socket_mode, options.up_hz, options.health_hz);
    if (options.duration_s > 0.0) {
        log_line("INFO", "UDS", "duration=%.0fs", options.duration_s);
    }

    SimServer server{options, std::move(*listener), payload};
    const int result = server.run();
    ::unlink(options.socket_path.c_str());
    return result;
}
