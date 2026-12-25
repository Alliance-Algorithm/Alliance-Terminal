#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>

#include "capture_format.hpp"
#include "core/clock.hpp"
#include "core/error.hpp"
#include "stream_inspector.hpp"
#include "terminal_ipc/fd.hpp"

namespace {

namespace cap = terminal::tools::udp_capture;
namespace core = terminal::core;
namespace link = terminal::link;

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int) { g_stop = 1; }

void install_signal_handlers() {
    struct sigaction sa {};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; // 不设 SA_RESTART，确保 poll/clock_nanosleep 立刻响应 Ctrl+C
    ::sigaction(SIGINT, &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
    ::signal(SIGPIPE, SIG_IGN);
}

void print_usage(const char* argv0) {
    std::printf(
        "Usage: %s <capture|inspect|replay> [options]\n"
        "\n"
        "Subcommands:\n"
        "  capture   Bind UDP socket, save raw datagrams to .udpc with monotonic timestamps\n"
        "  inspect   Analyze a .udpc capture (UDP + 8B header + HEVC NALs) and optionally export "
        ".h265\n"
        "  replay    Replay a .udpc capture back to a UDP endpoint at original/scaled timing\n"
        "\n"
        "Capture options:\n"
        "  --bind IP                Bind IPv4 address (default: 0.0.0.0)\n"
        "  --port PORT              UDP port to listen on (default: 3334)\n"
        "  --out PATH               Output .udpc path (default: capture_YYYYMMDD_HHMMSS.udpc)\n"
        "  --rcvbuf BYTES           Requested SO_RCVBUF bytes (default: 8388608)\n"
        "  --duration SEC           Stop after SEC seconds, 0 = until Ctrl+C (default: 0)\n"
        "  --max-packets N          Stop after N packets, 0 = unlimited (default: 0)\n"
        "  --max-mib N              Stop after N MiB written, 0 = unlimited (default: 0)\n"
        "  --forward IP:PORT        Forward every received datagram unchanged to IP:PORT\n"
        "  --stats-interval-ms MS   Console status interval in ms, 0 = quiet (default: 1000)\n"
        "  --no-auto-inspect        Skip automatic post-capture analysis summary\n"
        "\n"
        "Inspect options:\n"
        "  udp-capture inspect <file.udpc> [options]\n"
        "  --export-h265 PATH       Export completed HEVC Annex-B frames to PATH\n"
        "  --export-all-frames      With --export-h265, start from frame 0 without waiting for "
        "VPS/SPS/PPS+IRAP\n"
        "  --json PATH              Write machine-readable JSON summary to PATH\n"
        "  --trace-frames N         Print first N completed frames in detail (default: 10)\n"
        "  --dump-first-packets N   Hex-dump first N raw packets' head bytes (default: 0)\n"
        "  --reassembly-timeout-ms  Incomplete frame timeout in ms (default: 500)\n"
        "\n"
        "Replay options:\n"
        "  udp-capture replay <file.udpc> [options]\n"
        "  --target IP:PORT         Destination UDP endpoint (default: 127.0.0.1:3334)\n"
        "  --speed FACTOR           Playback speed multiplier, 0 = max speed (default: 1.0)\n"
        "  --max-gap-ms MS          Cap inter-packet gap in ms, 0 = exact gap (default: 1000)\n"
        "  --loop                   Loop playback until Ctrl+C\n",
        argv0);
}

bool parse_u64(const char* text, std::uint64_t& out) {
    if (text == nullptr || *text == '\0' || *text == '-') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long long value = std::strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0') {
        return false;
    }
    out = static_cast<std::uint64_t>(value);
    return true;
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

bool parse_ipv4_endpoint(std::string_view text, sockaddr_in& out) {
    const std::size_t colon = text.rfind(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= text.size()) {
        return false;
    }
    const std::string host{text.substr(0, colon)};
    const std::string port_str{text.substr(colon + 1)};
    std::uint64_t port = 0;
    if (!parse_u64(port_str.c_str(), port) || port == 0 || port > 65535) {
        return false;
    }
    std::memset(&out, 0, sizeof(out));
    out.sin_family = AF_INET;
    out.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::inet_pton(AF_INET, host.c_str(), &out.sin_addr) != 1) {
        return false;
    }
    return true;
}

std::string default_output_path() {
    const std::time_t now = std::time(nullptr);
    std::tm tm_local{};
    ::localtime_r(&now, &tm_local);
    char buf[64]{};
    std::snprintf(
        buf, sizeof(buf), "capture_%04d%02d%02d_%02d%02d%02d.udpc", tm_local.tm_year + 1900,
        tm_local.tm_mon + 1, tm_local.tm_mday, tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec);
    return std::string{buf};
}

int run_inspect_file(
    const std::string& input_path, const cap::InspectOptions& options,
    const std::string& json_path) {
    auto reader = cap::CaptureReader::open(input_path);
    if (!reader) {
        std::fprintf(
            stderr, "error: open %s failed: %s (errno=%d)\n", input_path.c_str(),
            reader.error().context.data(), reader.error().sys_errno);
        return 1;
    }

    cap::StreamInspector inspector{options};
    inspector.set_file_header(reader->file_header());
    if (auto opened = inspector.open_export_if_needed(); !opened) {
        std::fprintf(
            stderr, "error: open export h265 failed: %s (errno=%d)\n",
            opened.error().context.data(), opened.error().sys_errno);
        return 1;
    }

    cap::PacketRecord rec{};
    while (true) {
        auto next = reader->read_next(rec);
        if (!next) {
            std::fprintf(
                stderr, "error: read %s failed: %s (errno=%d)\n", input_path.c_str(),
                next.error().context.data(), next.error().sys_errno);
            return 1;
        }
        if (!*next) {
            break;
        }
        if (auto fed = inspector.feed_packet(rec.header, rec.payload); !fed) {
            std::fprintf(
                stderr, "error: inspect failed: %s (errno=%d)\n", fed.error().context.data(),
                fed.error().sys_errno);
            return 1;
        }
    }

    inspector.set_truncated_tail(reader->truncated_tail(), reader->truncated_tail_bytes());
    auto report = inspector.finish();
    if (!report) {
        std::fprintf(
            stderr, "error: finish inspect failed: %s (errno=%d)\n", report.error().context.data(),
            report.error().sys_errno);
        return 1;
    }

    cap::print_inspection_report(*report);

    if (!json_path.empty()) {
        if (auto saved = cap::write_inspection_json(*report, json_path); !saved) {
            std::fprintf(
                stderr, "error: write json %s failed: %s (errno=%d)\n", json_path.c_str(),
                saved.error().context.data(), saved.error().sys_errno);
            return 1;
        }
        std::printf("Saved JSON report: %s\n", json_path.c_str());
    }

    if (!options.export_h265_path.empty()) {
        std::printf(
            "Next check with ffprobe:\n"
            "  ffprobe -v error -show_format -show_streams %s\n",
            options.export_h265_path.c_str());
    }
    return 0;
}

int cmd_capture(int argc, char** argv) {
    std::string bind_ip = "0.0.0.0";
    std::uint16_t port = 3334;
    std::string out_path;
    std::uint32_t req_rcvbuf_bytes = 8U * 1024U * 1024U;
    double duration_s = 0.0;
    std::uint64_t max_packets = 0;
    std::uint64_t max_mib = 0;
    std::string forward_endpoint;
    std::uint64_t stats_interval_ms = 1000;
    bool auto_inspect = true;

    for (int i = 0; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        auto need_value = [&]() -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "error: missing value for %s\n", argv[i]);
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "--bind") {
            const char* val = need_value();
            if (val == nullptr) {
                return 2;
            }
            bind_ip = val;
        } else if (arg == "--port") {
            const char* val = need_value();
            std::uint64_t parsed = 0;
            if (val == nullptr || !parse_u64(val, parsed) || parsed == 0 || parsed > 65535) {
                std::fprintf(stderr, "error: invalid --port\n");
                return 2;
            }
            port = static_cast<std::uint16_t>(parsed);
        } else if (arg == "--out") {
            const char* val = need_value();
            if (val == nullptr) {
                return 2;
            }
            out_path = val;
        } else if (arg == "--rcvbuf") {
            const char* val = need_value();
            std::uint64_t parsed = 0;
            if (val == nullptr || !parse_u64(val, parsed) || parsed < 4096
                || parsed > (256ULL * 1024ULL * 1024ULL)) {
                std::fprintf(stderr, "error: invalid --rcvbuf\n");
                return 2;
            }
            req_rcvbuf_bytes = static_cast<std::uint32_t>(parsed);
        } else if (arg == "--duration") {
            const char* val = need_value();
            if (val == nullptr || !parse_double(val, duration_s) || duration_s < 0.0) {
                std::fprintf(stderr, "error: invalid --duration\n");
                return 2;
            }
        } else if (arg == "--max-packets") {
            const char* val = need_value();
            if (val == nullptr || !parse_u64(val, max_packets)) {
                std::fprintf(stderr, "error: invalid --max-packets\n");
                return 2;
            }
        } else if (arg == "--max-mib") {
            const char* val = need_value();
            if (val == nullptr || !parse_u64(val, max_mib)) {
                std::fprintf(stderr, "error: invalid --max-mib\n");
                return 2;
            }
        } else if (arg == "--forward") {
            const char* val = need_value();
            if (val == nullptr) {
                return 2;
            }
            forward_endpoint = val;
        } else if (arg == "--stats-interval-ms") {
            const char* val = need_value();
            if (val == nullptr || !parse_u64(val, stats_interval_ms)) {
                std::fprintf(stderr, "error: invalid --stats-interval-ms\n");
                return 2;
            }
        } else if (arg == "--no-auto-inspect") {
            auto_inspect = false;
        } else if (arg == "--help" || arg == "-h") {
            print_usage("udp-capture");
            return 0;
        } else {
            std::fprintf(stderr, "error: unknown capture option: %s\n", argv[i]);
            return 2;
        }
    }

    if (out_path.empty()) {
        out_path = default_output_path();
    }

    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, bind_ip.c_str(), &bind_addr.sin_addr) != 1) {
        std::fprintf(stderr, "error: invalid --bind IPv4 address: %s\n", bind_ip.c_str());
        return 2;
    }

    link::UniqueFd rx_fd{::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
    if (!rx_fd.valid()) {
        std::fprintf(stderr, "error: socket() failed: %s\n", std::strerror(errno));
        return 1;
    }

    const int one = 1;
    (void)::setsockopt(rx_fd.get(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    const int req_buf_int = static_cast<int>(req_rcvbuf_bytes);
    (void)::setsockopt(rx_fd.get(), SOL_SOCKET, SO_RCVBUF, &req_buf_int, sizeof(req_buf_int));

    int actual_rcvbuf = 0;
    socklen_t actual_rcvbuf_len = sizeof(actual_rcvbuf);
    if (::getsockopt(rx_fd.get(), SOL_SOCKET, SO_RCVBUF, &actual_rcvbuf, &actual_rcvbuf_len) != 0
        || actual_rcvbuf < 0) {
        actual_rcvbuf = 0;
    }

    bool rxq_ovfl_enabled = false;
#ifdef SO_RXQ_OVFL
    if (::setsockopt(rx_fd.get(), SOL_SOCKET, SO_RXQ_OVFL, &one, sizeof(one)) == 0) {
        rxq_ovfl_enabled = true;
    }
#endif

    // POSIX socket 边界：sockaddr_in* 转为 const sockaddr*。
    if (::bind(rx_fd.get(), reinterpret_cast<const sockaddr*>(&bind_addr), sizeof(bind_addr))
        != 0) {
        std::fprintf(
            stderr, "error: bind %s:%u failed: %s\n", bind_ip.c_str(), port, std::strerror(errno));
        return 1;
    }

    link::UniqueFd fwd_fd;
    sockaddr_in fwd_addr{};
    if (!forward_endpoint.empty()) {
        if (!parse_ipv4_endpoint(forward_endpoint, fwd_addr)) {
            std::fprintf(
                stderr, "error: invalid --forward IP:PORT: %s\n", forward_endpoint.c_str());
            return 2;
        }
        fwd_fd.reset(::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
        if (!fwd_fd.valid()) {
            std::fprintf(stderr, "error: forward socket() failed: %s\n", std::strerror(errno));
            return 1;
        }
    }

    const std::int64_t start_mono_ns = core::now_ns();
    const std::int64_t start_realtime_ns = core::realtime_ns();

    cap::FileHeader file_hdr{};
    file_hdr.version = cap::kCaptureVersion;
    file_hdr.listen_port = port;
    file_hdr.start_mono_ns = start_mono_ns;
    file_hdr.start_realtime_ns = start_realtime_ns;
    file_hdr.rcvbuf_bytes = static_cast<std::uint32_t>(actual_rcvbuf);

    auto writer = cap::CaptureWriter::open(out_path, file_hdr);
    if (!writer) {
        std::fprintf(
            stderr, "error: open output %s failed: %s (errno=%d)\n", out_path.c_str(),
            writer.error().context.data(), writer.error().sys_errno);
        return 1;
    }

    std::printf("Listening UDP %s:%u -> %s\n", bind_ip.c_str(), port, out_path.c_str());
    std::printf(
        "SO_RCVBUF: requested=%u B, kernel_granted=%d B, SO_RXQ_OVFL=%s\n", req_rcvbuf_bytes,
        actual_rcvbuf, rxq_ovfl_enabled ? "on" : "off");
    if (actual_rcvbuf > 0 && static_cast<std::uint32_t>(actual_rcvbuf) < req_rcvbuf_bytes) {
        std::printf(
            "Note: kernel clamped SO_RCVBUF (try: sudo sysctl -w net.core.rmem_max=%u)\n",
            req_rcvbuf_bytes);
    }
    if (fwd_fd.valid()) {
        std::printf("Forwarding raw datagrams to %s\n", forward_endpoint.c_str());
    }
    std::printf("Press Ctrl+C to stop...\n");
    std::fflush(stdout);

    constexpr std::size_t kBatchSize = 64;
    constexpr std::size_t kPacketBufBytes = 65536;
    constexpr std::size_t kCmsgBufBytes = 128;

    std::vector<std::byte> packet_storage(kBatchSize * kPacketBufBytes);
    std::vector<std::byte> cmsg_storage(kBatchSize * kCmsgBufBytes);
    std::array<sockaddr_in, kBatchSize> src_addrs{};
    std::array<iovec, kBatchSize> iovs{};
    std::array<mmsghdr, kBatchSize> msgs{};

    for (std::size_t i = 0; i < kBatchSize; ++i) {
        iovs[i].iov_base = packet_storage.data() + (i * kPacketBufBytes);
        iovs[i].iov_len = kPacketBufBytes;
        msgs[i].msg_hdr.msg_name = &src_addrs[i];
        msgs[i].msg_hdr.msg_namelen = sizeof(sockaddr_in);
        msgs[i].msg_hdr.msg_iov = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
        msgs[i].msg_hdr.msg_control = cmsg_storage.data() + (i * kCmsgBufBytes);
        msgs[i].msg_hdr.msg_controllen = kCmsgBufBytes;
    }

    const std::int64_t end_mono_ns =
        (duration_s > 0.0) ? (start_mono_ns + static_cast<std::int64_t>(duration_s * 1e9)) : 0;
    const std::uint64_t max_bytes = max_mib * 1024ULL * 1024ULL;
    std::int64_t last_stats_ns = start_mono_ns;
    std::int64_t last_flush_ns = start_mono_ns;

    std::uint64_t window_packets = 0;
    std::uint64_t window_payload_bytes = 0;
    std::uint64_t total_gt_1400 = 0;
    std::uint64_t total_lt_8 = 0;
    std::uint64_t total_truncated = 0;
    std::uint64_t fwd_errors = 0;
    std::uint32_t last_kernel_drops = 0;

    bool hit_limit = false;
    bool io_failed = false;

    while (!g_stop && !hit_limit && !io_failed) {
        pollfd pfd{};
        pfd.fd = rx_fd.get();
        pfd.events = POLLIN;
        const int ready = ::poll(&pfd, 1, 100);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            std::fprintf(stderr, "error: poll() failed: %s\n", std::strerror(errno));
            io_failed = true;
            break;
        }

        if (ready > 0 && (pfd.revents & POLLIN) != 0) {
            while (!g_stop && !hit_limit) {
                for (std::size_t i = 0; i < kBatchSize; ++i) {
                    msgs[i].msg_hdr.msg_namelen = sizeof(sockaddr_in);
                    msgs[i].msg_hdr.msg_controllen = kCmsgBufBytes;
                    msgs[i].msg_hdr.msg_flags = 0;
                    msgs[i].msg_len = 0;
                }

                const int count =
                    ::recvmmsg(rx_fd.get(), msgs.data(), kBatchSize, MSG_DONTWAIT, nullptr);
                if (count < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    if (errno == EINTR) {
                        break;
                    }
                    std::fprintf(stderr, "error: recvmmsg() failed: %s\n", std::strerror(errno));
                    io_failed = true;
                    break;
                }
                if (count == 0) {
                    break;
                }

                const std::int64_t rx_mono_ns = core::now_ns();
                for (int i = 0; i < count; ++i) {
                    const auto idx = static_cast<std::size_t>(i);
                    const auto pkt_len = static_cast<std::size_t>(msgs[idx].msg_len);
                    if ((msgs[idx].msg_hdr.msg_flags & MSG_TRUNC) != 0) {
                        ++total_truncated;
                    }

#ifdef SCM_RXQ_OVFL
                    for (cmsghdr* cmsg = CMSG_FIRSTHDR(&msgs[idx].msg_hdr); cmsg != nullptr;
                         cmsg = CMSG_NXTHDR(&msgs[idx].msg_hdr, cmsg)) {
                        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RXQ_OVFL) {
                            std::uint32_t ovfl = 0;
                            std::memcpy(&ovfl, CMSG_DATA(cmsg), sizeof(ovfl));
                            last_kernel_drops = ovfl;
                        }
                    }
#endif

                    const auto* raw_ptr = packet_storage.data() + (idx * kPacketBufBytes);
                    const std::span<const std::byte> payload{
                        raw_ptr, std::min(pkt_len, kPacketBufBytes)};

                    cap::PacketHeader pkt_hdr{};
                    pkt_hdr.t_mono_ns = rx_mono_ns;
                    pkt_hdr.src_ipv4 = ntohl(src_addrs[idx].sin_addr.s_addr);
                    pkt_hdr.src_port = ntohs(src_addrs[idx].sin_port);
                    pkt_hdr.payload_bytes = static_cast<std::uint16_t>(
                        std::min(payload.size(), cap::kMaxUdpPayloadBytes));
                    pkt_hdr.kernel_drops = last_kernel_drops;

                    if (auto written = writer->write_packet(pkt_hdr, payload); !written) {
                        std::fprintf(
                            stderr, "error: write packet failed: %s (errno=%d)\n",
                            written.error().context.data(), written.error().sys_errno);
                        io_failed = true;
                        break;
                    }

                    ++window_packets;
                    window_payload_bytes += payload.size();
                    if (payload.size() > cap::kOfficialMaxDatagramBytes) {
                        ++total_gt_1400;
                    }
                    if (payload.size() < cap::kVideoHeaderBytes) {
                        ++total_lt_8;
                    }

                    if (fwd_fd.valid()) {
                        // POSIX socket 边界：sockaddr_in* 转为 const sockaddr*。
                        const ssize_t sent = ::sendto(
                            fwd_fd.get(), payload.data(), payload.size(), MSG_DONTWAIT,
                            reinterpret_cast<const sockaddr*>(&fwd_addr), sizeof(fwd_addr));
                        if (sent < 0) {
                            ++fwd_errors;
                        }
                    }

                    if ((max_packets > 0 && writer->packets_written() >= max_packets)
                        || (max_bytes > 0 && writer->bytes_written() >= max_bytes)) {
                        hit_limit = true;
                        break;
                    }
                }
                if (io_failed) {
                    break;
                }
            }
        }

        const std::int64_t now = core::now_ns();
        if (now - last_flush_ns >= 1'000'000'000) {
            if (auto flushed = writer->flush(); !flushed) {
                std::fprintf(stderr, "error: flush failed (errno=%d)\n", flushed.error().sys_errno);
                io_failed = true;
                break;
            }
            last_flush_ns = now;
        }

        if (stats_interval_ms > 0
            && (now - last_stats_ns) >= static_cast<std::int64_t>(stats_interval_ms) * 1'000'000) {
            const double dt_s = static_cast<double>(now - last_stats_ns) / 1e9;
            const double pps = (dt_s > 0.0) ? (static_cast<double>(window_packets) / dt_s) : 0.0;
            const double mbps =
                (dt_s > 0.0) ? ((static_cast<double>(window_payload_bytes) * 8.0) / (dt_s * 1e6))
                             : 0.0;
            const double total_mib =
                static_cast<double>(writer->bytes_written()) / (1024.0 * 1024.0);
            const auto elapsed_s = static_cast<long long>((now - start_mono_ns) / 1'000'000'000);
            std::printf(
                "[%04llds] pkts=%llu (+%.0f/s) rate=%.2fMbps file=%.2fMiB kdrop=%u >1400B=%llu "
                "<8B=%llu",
                elapsed_s, static_cast<unsigned long long>(writer->packets_written()), pps, mbps,
                total_mib, last_kernel_drops, static_cast<unsigned long long>(total_gt_1400),
                static_cast<unsigned long long>(total_lt_8));
            if (fwd_fd.valid()) {
                std::printf(" fwd_err=%llu", static_cast<unsigned long long>(fwd_errors));
            }
            if (total_truncated > 0) {
                std::printf(" trunc=%llu", static_cast<unsigned long long>(total_truncated));
            }
            std::printf("\n");
            std::fflush(stdout);
            window_packets = 0;
            window_payload_bytes = 0;
            last_stats_ns = now;
        }

        if (end_mono_ns > 0 && now >= end_mono_ns) {
            hit_limit = true;
        }
    }

    const std::uint64_t total_pkts = writer->packets_written();
    const std::uint64_t total_bytes = writer->bytes_written();
    if (auto closed = writer->close(true); !closed) {
        std::fprintf(
            stderr, "error: close output %s failed: %s (errno=%d)\n", out_path.c_str(),
            closed.error().context.data(), closed.error().sys_errno);
        return 1;
    }

    std::printf(
        "\nCapture saved: %s (%llu packets, %.2f MiB, kernel_drops=%u)\n", out_path.c_str(),
        static_cast<unsigned long long>(total_pkts),
        static_cast<double>(total_bytes) / (1024.0 * 1024.0), last_kernel_drops);

    if (io_failed) {
        return 1;
    }
    if (auto_inspect && total_pkts > 0) {
        cap::InspectOptions inspect_opts{};
        inspect_opts.trace_frames = 5;
        const int rc = run_inspect_file(out_path, inspect_opts, {});
        std::printf(
            "Tip: export HEVC bitstream & inspect with ffprobe:\n"
            "  udp-capture inspect %s --export-h265 out.h265 --dump-first-packets 5\n",
            out_path.c_str());
        return rc;
    }
    return 0;
}

int cmd_inspect(int argc, char** argv) {
    if (argc < 1) {
        std::fprintf(stderr, "error: inspect requires <file.udpc>\n");
        return 2;
    }
    std::string input_path;
    std::string json_path;
    cap::InspectOptions options{};

    for (int i = 0; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        auto need_value = [&]() -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "error: missing value for %s\n", argv[i]);
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "--export-h265") {
            const char* val = need_value();
            if (val == nullptr) {
                return 2;
            }
            options.export_h265_path = val;
        } else if (arg == "--export-all-frames") {
            options.export_all_frames = true;
        } else if (arg == "--json") {
            const char* val = need_value();
            if (val == nullptr) {
                return 2;
            }
            json_path = val;
        } else if (arg == "--trace-frames") {
            const char* val = need_value();
            std::uint64_t parsed = 0;
            if (val == nullptr || !parse_u64(val, parsed)) {
                std::fprintf(stderr, "error: invalid --trace-frames\n");
                return 2;
            }
            options.trace_frames = static_cast<std::size_t>(parsed);
        } else if (arg == "--dump-first-packets") {
            const char* val = need_value();
            std::uint64_t parsed = 0;
            if (val == nullptr || !parse_u64(val, parsed)) {
                std::fprintf(stderr, "error: invalid --dump-first-packets\n");
                return 2;
            }
            options.preview_packets = static_cast<std::size_t>(parsed);
        } else if (arg == "--reassembly-timeout-ms") {
            const char* val = need_value();
            std::uint64_t parsed = 0;
            if (val == nullptr || !parse_u64(val, parsed)) {
                std::fprintf(stderr, "error: invalid --reassembly-timeout-ms\n");
                return 2;
            }
            options.reassembly_timeout_ms = static_cast<std::int64_t>(parsed);
        } else if (arg == "--help" || arg == "-h") {
            print_usage("udp-capture");
            return 0;
        } else if (!arg.empty() && arg[0] != '-' && input_path.empty()) {
            input_path = std::string{arg};
        } else {
            std::fprintf(stderr, "error: unknown inspect option: %s\n", argv[i]);
            return 2;
        }
    }

    if (input_path.empty()) {
        std::fprintf(stderr, "error: inspect requires <file.udpc>\n");
        return 2;
    }
    return run_inspect_file(input_path, options, json_path);
}

int cmd_replay(int argc, char** argv) {
    if (argc < 1) {
        std::fprintf(stderr, "error: replay requires <file.udpc>\n");
        return 2;
    }
    std::string input_path;
    std::string target_str = "127.0.0.1:3334";
    double speed = 1.0;
    std::uint64_t max_gap_ms = 1000;
    bool loop = false;

    for (int i = 0; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        auto need_value = [&]() -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "error: missing value for %s\n", argv[i]);
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "--target") {
            const char* val = need_value();
            if (val == nullptr) {
                return 2;
            }
            target_str = val;
        } else if (arg == "--speed") {
            const char* val = need_value();
            if (val == nullptr || !parse_double(val, speed) || speed < 0.0) {
                std::fprintf(stderr, "error: invalid --speed\n");
                return 2;
            }
        } else if (arg == "--max-gap-ms") {
            const char* val = need_value();
            if (val == nullptr || !parse_u64(val, max_gap_ms)) {
                std::fprintf(stderr, "error: invalid --max-gap-ms\n");
                return 2;
            }
        } else if (arg == "--loop") {
            loop = true;
        } else if (arg == "--help" || arg == "-h") {
            print_usage("udp-capture");
            return 0;
        } else if (!arg.empty() && arg[0] != '-' && input_path.empty()) {
            input_path = std::string{arg};
        } else {
            std::fprintf(stderr, "error: unknown replay option: %s\n", argv[i]);
            return 2;
        }
    }

    if (input_path.empty()) {
        std::fprintf(stderr, "error: replay requires <file.udpc>\n");
        return 2;
    }

    sockaddr_in target_addr{};
    if (!parse_ipv4_endpoint(target_str, target_addr)) {
        std::fprintf(stderr, "error: invalid --target IP:PORT: %s\n", target_str.c_str());
        return 2;
    }

    auto reader = cap::CaptureReader::open(input_path);
    if (!reader) {
        std::fprintf(
            stderr, "error: open %s failed: %s (errno=%d)\n", input_path.c_str(),
            reader.error().context.data(), reader.error().sys_errno);
        return 1;
    }

    link::UniqueFd tx_fd{::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)};
    if (!tx_fd.valid()) {
        std::fprintf(stderr, "error: socket() failed: %s\n", std::strerror(errno));
        return 1;
    }

    std::printf(
        "Replaying %s -> %s (speed=%.2fx, loop=%s)\n", input_path.c_str(), target_str.c_str(),
        speed, loop ? "on" : "off");
    std::fflush(stdout);

    std::uint64_t total_sent_pkts = 0;
    std::uint64_t total_sent_bytes = 0;
    std::uint64_t send_errors = 0;
    const std::int64_t max_gap_ns = static_cast<std::int64_t>(max_gap_ms) * 1'000'000;

    cap::PacketRecord rec{};
    do {
        bool have_prev = false;
        std::int64_t prev_src_ns = 0;
        std::int64_t next_send_ns = core::now_ns();

        while (!g_stop) {
            auto next = reader->read_next(rec);
            if (!next) {
                std::fprintf(
                    stderr, "error: read capture failed: %s\n", next.error().context.data());
                return 1;
            }
            if (!*next) {
                break;
            }

            if (have_prev && speed > 0.0) {
                std::int64_t gap_ns = std::max<std::int64_t>(0, rec.header.t_mono_ns - prev_src_ns);
                if (max_gap_ns > 0 && gap_ns > max_gap_ns) {
                    gap_ns = max_gap_ns;
                }
                const auto scaled_gap_ns =
                    static_cast<std::int64_t>(static_cast<double>(gap_ns) / speed);
                next_send_ns += scaled_gap_ns;
                const std::int64_t now = core::now_ns();
                if (next_send_ns > now + 50'000) {
                    timespec ts{};
                    ts.tv_sec = static_cast<time_t>(next_send_ns / 1'000'000'000);
                    ts.tv_nsec = static_cast<long>(next_send_ns % 1'000'000'000);
                    (void)::clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
                    if (g_stop) {
                        break;
                    }
                }
            } else {
                next_send_ns = core::now_ns();
            }
            have_prev = true;
            prev_src_ns = rec.header.t_mono_ns;

            // POSIX socket 边界：sockaddr_in* 转为 const sockaddr*。
            const ssize_t sent = ::sendto(
                tx_fd.get(), rec.payload.data(), rec.payload.size(), 0,
                reinterpret_cast<const sockaddr*>(&target_addr), sizeof(target_addr));
            if (sent < 0) {
                ++send_errors;
            } else {
                ++total_sent_pkts;
                total_sent_bytes += static_cast<std::uint64_t>(sent);
            }
        }

        if (loop && !g_stop) {
            if (auto rewound = reader->rewind(); !rewound) {
                std::fprintf(stderr, "error: rewind failed: %s\n", rewound.error().context.data());
                return 1;
            }
        }
    } while (loop && !g_stop);

    std::printf(
        "Replay done: sent=%llu packets (%llu bytes, errors=%llu)\n",
        static_cast<unsigned long long>(total_sent_pkts),
        static_cast<unsigned long long>(total_sent_bytes),
        static_cast<unsigned long long>(send_errors));
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    install_signal_handlers();

    if (argc < 2) {
        print_usage(argv[0]);
        return 2;
    }

    const std::string_view cmd{argv[1]};
    if (cmd == "capture") {
        return cmd_capture(argc - 2, argv + 2);
    }
    if (cmd == "inspect") {
        return cmd_inspect(argc - 2, argv + 2);
    }
    if (cmd == "replay") {
        return cmd_replay(argc - 2, argv + 2);
    }
    if (cmd == "--help" || cmd == "-h") {
        print_usage(argv[0]);
        return 0;
    }

    std::fprintf(stderr, "error: unknown subcommand: %s\n", argv[1]);
    print_usage(argv[0]);
    return 2;
}
