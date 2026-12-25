#include <cstddef>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "tools/video_sim/hevc_generator.hpp"
#include "ui/video/hevc_decoder.hpp"
#include "video/hevc_nal.hpp"

namespace {

namespace uivideo = terminal::ui::video;
namespace video = terminal::video;
namespace vsim = terminal::tools::video_sim;

uivideo::StreamFrame make_stream_frame(
    std::uint16_t fid, std::uint64_t seq, std::span<const std::byte> annexb, bool is_irap,
    bool discontinuity = false) {
    uivideo::StreamFrame f{};
    f.header.frame_id = fid;
    f.header.seq = seq;
    f.header.payload_bytes = static_cast<std::uint32_t>(annexb.size());
    f.header.flags = is_irap ? video::kFlagIrap : 0;
    if (discontinuity) {
        f.header.flags |= video::kFlagDiscontinuity;
    }
    f.payload.assign(annexb.begin(), annexb.end());
    return f;
}

TEST(HevcDecoder, SoftwareDirectPacketDecodeParamSetRecoveryAndErrorReset) {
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
    ASSERT_EQ(frames.size(), 30U);

    uivideo::DecoderConfig dcfg{};
    dcfg.prefer_vaapi = false;
    uivideo::HevcDecoder dec{dcfg};
    ASSERT_TRUE(dec.open().has_value());
    EXPECT_EQ(dec.backend(), uivideo::DecoderBackend::Software);

    uivideo::DecodedFrame out{};
    // 1. 起手喂 P 帧应被 GOP 守卫丢弃（awaiting_irap）。
    EXPECT_FALSE(dec.decode_access_unit(make_stream_frame(1, 1, frames[1].annexb, false), out));
    EXPECT_TRUE(dec.awaiting_irap());

    // 2. 喂入第一组 GOP（0..14）：应全部正常解码出 640x360 YUV 帧。
    int decoded_gop1 = 0;
    for (std::size_t i = 0; i < 15; ++i) {
        if (dec.decode_access_unit(
                make_stream_frame(
                    static_cast<std::uint16_t>(10 + i), i + 2, frames[i].annexb, frames[i].is_irap),
                out)) {
            ++decoded_gop1;
            EXPECT_EQ(out.width, 640);
            EXPECT_EQ(out.height, 360);
            EXPECT_EQ(out.y_plane.size(), 640U * 360U);
        }
    }
    EXPECT_GE(decoded_gop1, 14);

    // 3. 注入断流标志 + 剥离参数集的第二个 IRAP（frame 15）：验证依靠本地 ParamSetCache
    // 自动前置恢复！
    const auto stripped_irap = vsim::strip_param_sets(frames[15].annexb);
    ASSERT_FALSE(video::inspect_hevc_access_unit(stripped_irap).has_all_param_sets());
    ASSERT_TRUE(dec.decode_access_unit(make_stream_frame(25, 100, stripped_irap, true, true), out));
    EXPECT_EQ(out.width, 640);
    EXPECT_EQ(out.height, 360);

    // 4. 注入垃圾数据触发解码错误，验证后续 P 帧被丢弃且下一次 IRAP 正常恢复。
    std::vector<std::byte> garbage{
        std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01},
        std::byte{0x02}, std::byte{0x01}, std::byte{0xFF}, std::byte{0xFE},
    };
    (void)dec.decode_access_unit(make_stream_frame(26, 101, garbage, false), out);
    // 无论 FFmpeg 对极短坏包是立刻报错还是跳过，下一次带 DISCONTINUITY 的 IRAP 必能恢复出画。
    ASSERT_TRUE(
        dec.decode_access_unit(make_stream_frame(27, 102, frames[0].annexb, true, true), out));
    EXPECT_EQ(out.width, 640);
    EXPECT_EQ(out.height, 360);
}

TEST(HevcDecoder, PreferVaApiDecodesOrCleanlyFallsBackToSoftware) {
    vsim::SyntheticConfig scfg{};
    scfg.width = 640;
    scfg.height = 360;
    scfg.fps = 30;
    scfg.keyint = 15;
    scfg.num_frames = 16;
    scfg.encoder = "x265";
    auto frames_res = vsim::generate_synthetic_frames(scfg);
    ASSERT_TRUE(frames_res.has_value()) << frames_res.error().context;

    uivideo::DecoderConfig dcfg{};
    dcfg.prefer_vaapi = true;
    uivideo::HevcDecoder dec{dcfg};
    ASSERT_TRUE(dec.open().has_value());
    EXPECT_NE(dec.backend(), uivideo::DecoderBackend::None);

    uivideo::DecodedFrame out{};
    int decoded = 0;
    for (std::size_t i = 0; i < frames_res->size(); ++i) {
        const auto& f = (*frames_res)[i];
        if (dec.decode_access_unit(
                make_stream_frame(static_cast<std::uint16_t>(i), i + 1, f.annexb, f.is_irap),
                out)) {
            ++decoded;
            EXPECT_EQ(out.width, 640);
            EXPECT_EQ(out.height, 360);
            EXPECT_EQ(out.y_plane.size(), 640U * 360U);
        }
    }
    EXPECT_GE(decoded, 15);
}

} // namespace
