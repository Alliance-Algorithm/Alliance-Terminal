#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "core/clock.hpp"
#include "hevc_generator.hpp"
#include "video/protocol.hpp"

namespace {

std::atomic<bool> g_stop{false};

void on_signal(int /*signo*/) { g_stop.store(true, std::memory_order_release); }

struct Options {
    std::string host{"127.0.0.1"};
    std::uint16_t port{3334};
    int width{1280};
    int height{720};
    int fps{30};
    int keyint{30};
    int bitrate_kbps{4000};
    int cache_frames{60};
    int duration_s{0};
    std::string encoder{"auto"};
    std::string input_file;
    bool realtime_encode{false};
    std::uint16_t initial_frame_id{0};
    double drop_rate{0.0};
    double reorder_rate{0.0};
    bool strip_param_sets_after_first{false};
    bool bitrate_wave{false};
    std::uint32_t seed{42};
    bool help{false};
};

void print_usage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "\n"
        "  --host IP                        destination IPv4 (default: 127.0.0.1)\n"
        "  --port PORT                      destination UDP port (default: 3334)\n"
        "  --width PX                       synthetic width (default: 1280)\n"
        "  --height PX                      synthetic height (default: 720)\n"
        "  --fps N                          output fps (default: 30)\n"
        "  --keyint N                       synthetic keyframe interval (default: 30)\n"
        "  --bitrate-kbps N                 synthetic bitrate kbps (default: 4000)\n"
        "  --cache-frames N                 pre-encoded loop frames (default: 60)\n"
        "  --encoder MODE                   auto | x265 | vaapi (default: auto)\n"
        "  --realtime-encode                encode synthetic frames live instead of looping cache\n"
        "  --input FILE                     replay .h265/.mkv/.mp4 instead of synthetic\n"
        "  --duration SEC                   stop after SEC seconds (0 = infinite)\n"
        "  --initial-frame-id N             starting 16-bit frame_id (default: 0)\n"
        "  --drop-rate R                    fragment drop probability 0..1 (default: 0)\n"
        "  --reorder-rate R                 fragment swap probability 0..1 (default: 0)\n"
        "  --strip-param-sets-after-first   strip VPS/SPS/PPS after first IRAP\n"
        "  --bitrate-wave                   alternate detail to create bitrate surges\n"
        "  --seed N                         PRNG seed for fault injection (default: 42)\n"
        "  --help                           show this help\n",
        argv0);
}

bool parse_int(const char* text, int& out, int min_v, int max_v) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const long v = std::strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || v < min_v || v > max_v) {
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool parse_double(const char* text, double& out, double min_v, double max_v) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(text, &end);
    if (errno != 0 || end == text || *end != '\0' || v < min_v || v > max_v) {
        return false;
    }
    out = v;
    return true;
}

bool next_val(int& i, int argc, char** argv, const char*& out) {
    if (i + 1 >= argc) {
        return false;
    }
    out = argv[++i];
    return true;
}

bool parse_args(int argc, char** argv, Options& opt, std::string& error) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        const char* val = nullptr;
        int iv = 0;
        double dv = 0.0;
        if (arg == "--help" || arg == "-h") {
            opt.help = true;
        } else if (arg == "--strip-param-sets-after-first") {
            opt.strip_param_sets_after_first = true;
        } else if (arg == "--bitrate-wave") {
            opt.bitrate_wave = true;
        } else if (arg == "--realtime-encode") {
            opt.realtime_encode = true;
        } else if (arg == "--host") {
            if (!next_val(i, argc, argv, val)) {
                error = "--host needs a value";
                return false;
            }
            opt.host = val;
        } else if (arg == "--port") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 1, 65535)) {
                error = "invalid --port";
                return false;
            }
            opt.port = static_cast<std::uint16_t>(iv);
        } else if (arg == "--width") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 64, 3840) || (iv % 2 != 0)) {
                error = "invalid --width";
                return false;
            }
            opt.width = iv;
        } else if (arg == "--height") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 64, 2160) || (iv % 2 != 0)) {
                error = "invalid --height";
                return false;
            }
            opt.height = iv;
        } else if (arg == "--fps") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 1, 240)) {
                error = "invalid --fps";
                return false;
            }
            opt.fps = iv;
        } else if (arg == "--keyint") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 1, 600)) {
                error = "invalid --keyint";
                return false;
            }
            opt.keyint = iv;
        } else if (arg == "--bitrate-kbps") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 100, 100000)) {
                error = "invalid --bitrate-kbps";
                return false;
            }
            opt.bitrate_kbps = iv;
        } else if (arg == "--cache-frames") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 1, 600)) {
                error = "invalid --cache-frames";
                return false;
            }
            opt.cache_frames = iv;
        } else if (arg == "--duration") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 0, 86400)) {
                error = "invalid --duration";
                return false;
            }
            opt.duration_s = iv;
        } else if (arg == "--encoder") {
            if (!next_val(i, argc, argv, val)) {
                error = "--encoder needs a value";
                return false;
            }
            opt.encoder = val;
        } else if (arg == "--input") {
            if (!next_val(i, argc, argv, val)) {
                error = "--input needs a value";
                return false;
            }
            opt.input_file = val;
        } else if (arg == "--initial-frame-id") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 0, 65535)) {
                error = "invalid --initial-frame-id";
                return false;
            }
            opt.initial_frame_id = static_cast<std::uint16_t>(iv);
        } else if (arg == "--drop-rate") {
            if (!next_val(i, argc, argv, val) || !parse_double(val, dv, 0.0, 1.0)) {
                error = "invalid --drop-rate";
                return false;
            }
            opt.drop_rate = dv;
        } else if (arg == "--reorder-rate") {
            if (!next_val(i, argc, argv, val) || !parse_double(val, dv, 0.0, 1.0)) {
                error = "invalid --reorder-rate";
                return false;
            }
            opt.reorder_rate = dv;
        } else if (arg == "--seed") {
            if (!next_val(i, argc, argv, val) || !parse_int(val, iv, 0, 2000000000)) {
                error = "invalid --seed";
                return false;
            }
            opt.seed = static_cast<std::uint32_t>(iv);
        } else {
            error = "unknown option: " + std::string{arg};
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    Options opt{};
    std::string parse_err;
    if (!parse_args(argc, argv, opt, parse_err)) {
        std::fprintf(stderr, "video-sim: %s\n", parse_err.c_str());
        print_usage(argv[0]);
        return 2;
    }
    if (opt.help) {
        print_usage(argv[0]);
        return 0;
    }

    namespace vsim = terminal::tools::video_sim;
    std::vector<vsim::GeneratedFrame> frames;
    vsim::RealtimeHevcEncoder realtime_enc;
    const bool use_realtime = opt.realtime_encode && opt.input_file.empty();
    if (use_realtime) {
        auto rres = realtime_enc.open(vsim::SyntheticConfig{
            opt.width, opt.height, opt.fps, opt.keyint, opt.bitrate_kbps, opt.cache_frames,
            opt.encoder, opt.bitrate_wave});
        if (!rres) {
            std::fprintf(
                stderr, "video-sim: realtime encoder init failed: %.*s\n",
                static_cast<int>(rres.error().context.size()), rres.error().context.data());
            return 1;
        }
    } else {
        terminal::core::Result<std::vector<vsim::GeneratedFrame>> frames_res =
            opt.input_file.empty()
                ? vsim::generate_synthetic_frames(vsim::SyntheticConfig{
                      opt.width, opt.height, opt.fps, opt.keyint, opt.bitrate_kbps,
                      opt.cache_frames, opt.encoder, opt.bitrate_wave})
                : vsim::load_hevc_frames_from_file(opt.input_file);
        if (!frames_res) {
            std::fprintf(
                stderr, "video-sim: frame source init failed: %.*s\n",
                static_cast<int>(frames_res.error().context.size()),
                frames_res.error().context.data());
            return 1;
        }
        frames = std::move(*frames_res);
        if (frames.empty()) {
            std::fprintf(stderr, "video-sim: no frames produced\n");
            return 1;
        }
    }

    const int sock = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (sock < 0) {
        std::fprintf(stderr, "video-sim: socket failed errno=%d\n", errno);
        return 1;
    }
    const int sndbuf = 4 * 1024 * 1024;
    (void)::setsockopt(sock, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(opt.port);
    if (::inet_pton(AF_INET, opt.host.c_str(), &dst.sin_addr) != 1) {
        std::fprintf(stderr, "video-sim: invalid host IP %s\n", opt.host.c_str());
        ::close(sock);
        return 2;
    }

    std::mt19937 rng{opt.seed};
    std::uniform_real_distribution<double> uni{0.0, 1.0};

    const std::int64_t interval_ns = 1'000'000'000LL / std::max(1, opt.fps);
    const std::int64_t start_ns = terminal::core::now_ns();
    const std::int64_t deadline_ns =
        opt.duration_s > 0 ? start_ns + static_cast<std::int64_t>(opt.duration_s) * 1'000'000'000LL
                           : 0;

    std::uint16_t frame_id = opt.initial_frame_id;
    std::size_t frame_idx = 0;
    std::uint64_t frames_sent = 0;
    std::uint64_t packets_sent = 0;
    std::uint64_t packets_dropped = 0;
    std::int64_t next_frame_ns = start_ns;
    bool first_irap_sent = false;

    if (use_realtime) {
        std::printf(
            "video-sim: streaming realtime %dx%d to %s:%u @ %dfps (drop=%.3f reorder=%.3f)\n",
            opt.width, opt.height, opt.host.c_str(), static_cast<unsigned>(opt.port), opt.fps,
            opt.drop_rate, opt.reorder_rate);
    } else {
        std::printf(
            "video-sim: streaming %zu cached frames to %s:%u @ %dfps (drop=%.3f reorder=%.3f)\n",
            frames.size(), opt.host.c_str(), static_cast<unsigned>(opt.port), opt.fps,
            opt.drop_rate, opt.reorder_rate);
    }
    std::fflush(stdout);

    std::vector<std::vector<std::byte>> datagrams;
    std::vector<std::byte> stripped_buf;
    vsim::GeneratedFrame live_frame;

    while (!g_stop.load(std::memory_order_acquire)) {
        const std::int64_t now_ns = terminal::core::now_ns();
        if (deadline_ns > 0 && now_ns >= deadline_ns) {
            break;
        }
        if (now_ns < next_frame_ns) {
            std::this_thread::sleep_for(std::chrono::nanoseconds(next_frame_ns - now_ns));
            continue;
        }

        const vsim::GeneratedFrame* src_ptr = nullptr;
        if (use_realtime) {
            if (!realtime_enc.encode_next(live_frame)) {
                next_frame_ns += interval_ns;
                continue;
            }
            src_ptr = &live_frame;
        } else {
            src_ptr = &frames[frame_idx];
        }
        const auto& src = *src_ptr;
        std::span<const std::byte> payload = src.annexb;
        if (opt.strip_param_sets_after_first && first_irap_sent) {
            stripped_buf = vsim::strip_param_sets(payload);
            if (!stripped_buf.empty()) {
                payload = stripped_buf;
            }
        }
        if (src.is_irap) {
            first_irap_sent = true;
        }

        const auto frame_bytes = static_cast<std::uint32_t>(payload.size());
        datagrams.clear();
        std::size_t offset = 0;
        std::uint16_t frag_idx = 0;
        while (offset < payload.size()) {
            const std::size_t chunk =
                std::min(terminal::video::kOfficialMaxPayloadBytes, payload.size() - offset);
            std::vector<std::byte> dgram(terminal::video::kUdpHeaderBytes + chunk);
            terminal::video::encode_udp_header(
                std::span<std::byte, terminal::video::kUdpHeaderBytes>{
                    dgram.data(), terminal::video::kUdpHeaderBytes},
                terminal::video::UdpHeader{frame_id, frag_idx, frame_bytes});
            std::memcpy(
                dgram.data() + terminal::video::kUdpHeaderBytes, payload.data() + offset, chunk);
            datagrams.push_back(std::move(dgram));
            offset += chunk;
            ++frag_idx;
        }

        if (opt.reorder_rate > 0.0 && datagrams.size() >= 2) {
            for (std::size_t k = 0; k + 1 < datagrams.size(); ++k) {
                if (uni(rng) < opt.reorder_rate) {
                    std::swap(datagrams[k], datagrams[k + 1]);
                }
            }
        }

        for (const auto& dgram : datagrams) {
            if (opt.drop_rate > 0.0 && uni(rng) < opt.drop_rate) {
                ++packets_dropped;
                continue;
            }
            const ssize_t sent = ::sendto(
                sock, dgram.data(), dgram.size(), 0, reinterpret_cast<const sockaddr*>(&dst),
                sizeof(dst));
            if (sent > 0) {
                ++packets_sent;
            }
        }

        ++frames_sent;
        ++frame_id;
        if (!use_realtime) {
            frame_idx = (frame_idx + 1U) % frames.size();
        }
        next_frame_ns += interval_ns;
        const std::int64_t after_ns = terminal::core::now_ns();
        if (next_frame_ns + interval_ns * 4 < after_ns) {
            next_frame_ns = after_ns;
        }
    }

    ::close(sock);
    std::printf(
        "video-sim: done frames=%llu packets=%llu dropped=%llu\n",
        static_cast<unsigned long long>(frames_sent), static_cast<unsigned long long>(packets_sent),
        static_cast<unsigned long long>(packets_dropped));
    return 0;
}
