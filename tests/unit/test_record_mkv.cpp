#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

extern "C" {
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
}

#include <gtest/gtest.h>

#include "core/clock.hpp"
#include "record/reader.hpp"
#include "record/recorder.hpp"
#include "tools/video_sim/hevc_generator.hpp"
#include "video/hevc_nal.hpp"

namespace {

namespace core = terminal::core;
namespace record = terminal::record;
namespace video = terminal::video;
namespace vsim = terminal::tools::video_sim;

struct ScopedTempDir {
    std::filesystem::path path;
    explicit ScopedTempDir(const std::string& tag) {
        path = std::filesystem::temp_directory_path()
             / ("alliance_test_rec_" + tag + "_" + std::to_string(::getpid()) + "_"
                + std::to_string(core::now_ns()));
        std::filesystem::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

std::string read_text(const std::filesystem::path& p) {
    std::ifstream in{p};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

TEST(RecordMkv, PureMqttWithoutVideoSkipsCreatingMkv) {
    ScopedTempDir tmp{"novideo"};
    record::RecorderOptions opts{};
    opts.session_root = (tmp.path / "sessions").string();
    opts.flush_interval_ms = 20;
    opts.disk_check_interval_ms = 50;
    opts.disk_probe = [](const std::string&) -> std::optional<std::uint64_t> { return 50000ULL; };

    record::Recorder rec{opts};
    const std::int64_t t0 = core::now_ns();
    ASSERT_TRUE(rec.start_manual(t0));
    ASSERT_TRUE(rec.wait_for(core::RecordState::Active, 3000));

    const std::array<std::byte, 4> payload{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    rec.on_up(2, t0 + 1'000'000, payload);
    rec.on_down(10, t0 + 2'000'000, payload);
    rec.on_marker(
        core::RecordMarker::ClientIdChanged, t0 + 3'000'000,
        std::span<const std::byte>{reinterpret_cast<const std::byte*>("7"), 1});

    rec.stop_manual();
    ASSERT_TRUE(rec.wait_for(core::RecordState::Inactive, 3000));

    const auto snap = rec.snapshot();
    ASSERT_FALSE(snap.session_dir.empty());
    const std::filesystem::path dir{snap.session_dir};

    // 无图传时不创建空壳 video.mkv。
    EXPECT_FALSE(std::filesystem::exists(dir / "video.mkv"));

    auto up = record::read_records((dir / "mqtt_up.pb.zst").string());
    ASSERT_TRUE(up.has_value());
    EXPECT_FALSE(up->truncated);
    EXPECT_GE(up->records.size(), 3U);

    auto down = record::read_records((dir / "mqtt_down.pb.zst").string());
    ASSERT_TRUE(down.has_value());
    EXPECT_FALSE(down->truncated);
    EXPECT_GE(down->records.size(), 3U);

    const std::string manifest = read_text(dir / "manifest.json");
    EXPECT_NE(manifest.find("\"state\": \"closed\""), std::string::npos);
    EXPECT_NE(manifest.find("\"client_id\": \"7\""), std::string::npos);
}

TEST(RecordMkv, UnifiedMkvAndMqttWithLazyIrapOpenAndDiskGuard) {
    vsim::SyntheticConfig scfg{};
    scfg.width = 640;
    scfg.height = 360;
    scfg.fps = 30;
    scfg.keyint = 15;
    scfg.num_frames = 30;
    scfg.encoder = "x265";
    auto frames_res = vsim::generate_synthetic_frames(scfg);
    ASSERT_TRUE(frames_res.has_value()) << frames_res.error().context;
    const auto& frames = *frames_res;
    ASSERT_GE(frames.size(), 20U);

    ScopedTempDir tmp{"withvideo"};
    std::atomic<std::uint64_t> fake_free_mib{50000};

    record::RecorderOptions opts{};
    opts.session_root = (tmp.path / "sessions").string();
    opts.flush_interval_ms = 20;
    opts.disk_check_interval_ms = 30;
    opts.disk_warn_mib = 2048;
    opts.disk_stop_mib = 200;
    opts.disk_probe = [&](const std::string&) -> std::optional<std::uint64_t> {
        return fake_free_mib.load(std::memory_order_acquire);
    };

    record::Recorder rec{opts};
    const std::int64_t t0 = core::now_ns();
    ASSERT_TRUE(rec.start_manual(t0));
    ASSERT_TRUE(rec.wait_for(core::RecordState::Active, 3000));

    video::ParamSetCache cache;
    // 先喂一帧非关键帧 P 帧，验证延迟打开逻辑会忽略直至首个 IRAP。
    const auto p_info = video::inspect_hevc_access_unit(frames[1].annexb);
    ASSERT_FALSE(p_info.is_irap);
    rec.on_video_frame(
        video::RecordedVideoFrame{1, t0 + 10'000'000, false, false, frames[1].annexb, &cache});

    // 喂入完整 30 帧（含 2 个 IRAP），时间步进 33ms。
    std::int64_t t = t0 + 40'000'000;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto info = video::inspect_hevc_access_unit(frames[i].annexb);
        (void)cache.update(frames[i].annexb, info);
        rec.on_video_frame(video::RecordedVideoFrame{
            static_cast<std::uint16_t>(i + 2), t, info.is_irap, info.has_all_param_sets(),
            frames[i].annexb, &cache});
        t += 33'333'333LL;
    }

    // 模拟剩余空间降到预警线之下（1024 MiB）：应触发预警但继续录制。
    fake_free_mib.store(1024, std::memory_order_release);
    for (int i = 0; i < 40 && !rec.snapshot().disk_warning; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    EXPECT_TRUE(rec.snapshot().disk_warning);
    EXPECT_EQ(rec.snapshot().state, core::RecordState::Active);

    // 模拟剩余空间降到红线之下（100 MiB）：应安全封盘停录并置 DiskFull。
    fake_free_mib.store(100, std::memory_order_release);
    ASSERT_TRUE(rec.wait_for(core::RecordState::Fault, 3000));
    const auto snap = rec.snapshot();
    EXPECT_EQ(snap.error_code, core::RecordErrorCode::DiskFull);
    EXPECT_TRUE(rec.stats().disk_stopped);

    const std::filesystem::path dir{snap.session_dir};
    const auto mkv_path = dir / "video.mkv";
    ASSERT_TRUE(std::filesystem::exists(mkv_path));

    // 用 libavformat 读回校验 video.mkv 分辨率、包数、关键帧数与 PTS 单调性。
    AVFormatContext* fmt = nullptr;
    ASSERT_EQ(avformat_open_input(&fmt, mkv_path.c_str(), nullptr, nullptr), 0);
    ASSERT_GE(avformat_find_stream_info(fmt, nullptr), 0);
    ASSERT_GE(fmt->nb_streams, 1U);
    EXPECT_EQ(fmt->streams[0]->codecpar->codec_id, AV_CODEC_ID_HEVC);
    EXPECT_EQ(fmt->streams[0]->codecpar->width, 640);
    EXPECT_EQ(fmt->streams[0]->codecpar->height, 360);

    AVPacket* pkt = av_packet_alloc();
    ASSERT_NE(pkt, nullptr);
    int packets = 0;
    int keyframes = 0;
    std::int64_t prev_pts = -1;
    while (av_read_frame(fmt, pkt) >= 0) {
        ++packets;
        if ((pkt->flags & AV_PKT_FLAG_KEY) != 0) {
            ++keyframes;
        }
        EXPECT_GT(pkt->pts, prev_pts);
        prev_pts = pkt->pts;
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    avformat_close_input(&fmt);

    EXPECT_EQ(packets, static_cast<int>(frames.size()));
    EXPECT_GE(keyframes, 2);

    const std::string manifest = read_text(dir / "manifest.json");
    EXPECT_NE(manifest.find("\"video\": \"video.mkv\""), std::string::npos);
    EXPECT_NE(manifest.find("\"state\": \"disk_stopped\""), std::string::npos);
}

} // namespace
