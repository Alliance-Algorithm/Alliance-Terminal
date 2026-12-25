#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>

extern "C" {
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

#include "record/reader.hpp"

namespace {

struct VideoSummary {
    bool exists{false};
    bool ok{false};
    std::string error;
    int width{0};
    int height{0};
    std::uint64_t packets{0};
    std::uint64_t keyframes{0};
    std::uint64_t bytes{0};
    std::int64_t first_pts_ms{0};
    std::int64_t last_pts_ms{0};
    bool pts_monotonic{true};
};

VideoSummary inspect_mkv(const std::filesystem::path& path) {
    VideoSummary sum{};
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return sum;
    }
    sum.exists = true;
    av_log_set_level(AV_LOG_ERROR);

    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0 || fmt == nullptr) {
        sum.error = "avformat_open_input failed";
        return sum;
    }
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        sum.error = "avformat_find_stream_info failed";
        return sum;
    }

    int vidx = -1;
    for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
        if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            vidx = static_cast<int>(i);
            break;
        }
    }
    if (vidx < 0) {
        avformat_close_input(&fmt);
        sum.error = "no video stream found";
        return sum;
    }

    const AVStream* st = fmt->streams[vidx];
    sum.width = st->codecpar->width;
    sum.height = st->codecpar->height;

    AVPacket* pkt = av_packet_alloc();
    if (pkt == nullptr) {
        avformat_close_input(&fmt);
        sum.error = "av_packet_alloc failed";
        return sum;
    }

    bool have_pts = false;
    std::int64_t prev_pts = std::numeric_limits<std::int64_t>::min();
    while (av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == vidx) {
            ++sum.packets;
            sum.bytes += static_cast<std::uint64_t>(pkt->size > 0 ? pkt->size : 0);
            if ((pkt->flags & AV_PKT_FLAG_KEY) != 0) {
                ++sum.keyframes;
            }
            if (pkt->pts != AV_NOPTS_VALUE) {
                const std::int64_t pts_ms =
                    av_rescale_q(pkt->pts, st->time_base, AVRational{1, 1000});
                if (!have_pts) {
                    sum.first_pts_ms = pts_ms;
                    have_pts = true;
                } else if (pts_ms < prev_pts) {
                    sum.pts_monotonic = false;
                }
                sum.last_pts_ms = pts_ms;
                prev_pts = pts_ms;
            }
        }
        av_packet_unref(pkt);
    }

    av_packet_free(&pkt);
    avformat_close_input(&fmt);
    sum.ok = (sum.packets > 0 && sum.keyframes > 0);
    if (!sum.ok && sum.error.empty()) {
        sum.error = "no readable video packets/keyframes";
    }
    return sum;
}

void print_usage(const char* argv0) {
    std::printf(
        "Usage: %s <session-dir> [--verify] [--require-video]\n"
        "\n"
        "  --verify         exit non-zero if manifest/zst/mkv verification fails\n"
        "  --require-video  in --verify mode, fail if video.mkv is missing or empty\n",
        argv0);
}

} // namespace

int main(int argc, char** argv) {
    std::string session_dir;
    bool verify = false;
    bool require_video = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
        if (arg == "--verify") {
            verify = true;
        } else if (arg == "--require-video") {
            require_video = true;
        } else if (session_dir.empty()) {
            session_dir = std::string{arg};
        } else {
            std::fprintf(stderr, "unexpected argument: %s\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    if (session_dir.empty()) {
        print_usage(argv[0]);
        return 2;
    }

    const std::filesystem::path dir{session_dir};
    bool ok = true;

    const auto manifest_path = dir / "manifest.json";
    {
        std::ifstream in{manifest_path};
        if (!in) {
            std::fprintf(stderr, "manifest: MISSING (%s)\n", manifest_path.c_str());
            ok = false;
        } else {
            std::ostringstream ss;
            ss << in.rdbuf();
            const std::string text = ss.str();
            const bool has_schema = text.find("\"schema_version\"") != std::string::npos;
            std::printf(
                "manifest: ok bytes=%zu schema=%s\n", text.size(),
                has_schema ? "present" : "missing");
            if (!has_schema) {
                ok = false;
            }
        }
    }

    for (const char* name : {"mqtt_up.pb.zst", "mqtt_down.pb.zst"}) {
        const auto p = dir / name;
        auto res = terminal::record::read_records(p.string());
        if (!res) {
            std::fprintf(
                stderr, "%s: FAIL (%.*s)\n", name, static_cast<int>(res.error().context.size()),
                res.error().context.data());
            ok = false;
            continue;
        }
        std::uint64_t markers = 0;
        std::uint64_t data = 0;
        for (const auto& r : res->records) {
            if (r.direction() == terminal::record::DIRECTION_MARKER) {
                ++markers;
            } else {
                ++data;
            }
        }
        std::printf(
            "%s: ok records=%zu data=%llu markers=%llu truncated=%s\n", name, res->records.size(),
            static_cast<unsigned long long>(data), static_cast<unsigned long long>(markers),
            res->truncated ? "true" : "false");
    }

    const auto mkv = inspect_mkv(dir / "video.mkv");
    if (!mkv.exists) {
        std::printf("video.mkv: absent\n");
        if (require_video) {
            ok = false;
        }
    } else if (!mkv.ok) {
        std::fprintf(stderr, "video.mkv: FAIL (%s)\n", mkv.error.c_str());
        ok = false;
    } else {
        std::printf(
            "video.mkv: ok %dx%d packets=%llu keyframes=%llu bytes=%llu pts_ms=[%lld..%lld] "
            "monotonic=%s\n",
            mkv.width, mkv.height, static_cast<unsigned long long>(mkv.packets),
            static_cast<unsigned long long>(mkv.keyframes),
            static_cast<unsigned long long>(mkv.bytes), static_cast<long long>(mkv.first_pts_ms),
            static_cast<long long>(mkv.last_pts_ms), mkv.pts_monotonic ? "true" : "false");
        if (!mkv.pts_monotonic) {
            ok = false;
        }
    }

    if (verify && !ok) {
        return 1;
    }
    return 0;
}
