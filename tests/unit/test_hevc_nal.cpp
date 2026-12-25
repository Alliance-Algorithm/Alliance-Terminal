#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "tools/video_sim/hevc_generator.hpp"
#include "video/hevc_nal.hpp"

namespace {

namespace video = terminal::video;
namespace vsim = terminal::tools::video_sim;

void append_nal(
    std::vector<std::byte>& out, bool four_byte_sc, std::uint8_t nal_type,
    std::initializer_list<std::uint8_t> body) {
    if (four_byte_sc) {
        out.push_back(std::byte{0x00});
    }
    out.push_back(std::byte{0x00});
    out.push_back(std::byte{0x00});
    out.push_back(std::byte{0x01});
    out.push_back(static_cast<std::byte>((nal_type & 0x3FU) << 1U));
    out.push_back(std::byte{0x01});
    for (const auto b : body) {
        out.push_back(static_cast<std::byte>(b));
    }
}

TEST(HevcNal, InspectParamSetsIrapAndPrependMissing) {
    std::vector<std::byte> idr_with_ps;
    append_nal(idr_with_ps, true, video::kNalVps, {0x11, 0x22});
    append_nal(idr_with_ps, false, video::kNalSps, {0x33, 0x44, 0x55});
    append_nal(idr_with_ps, true, video::kNalPps, {0x66, 0x77});
    append_nal(idr_with_ps, false, 19 /* IDR_W_RADL */, {0xAA, 0xBB, 0xCC});

    const auto info = video::inspect_hevc_access_unit(idr_with_ps);
    EXPECT_TRUE(info.has_all_param_sets());
    EXPECT_TRUE(info.is_irap);
    EXPECT_TRUE(info.has_vcl);
    EXPECT_EQ(info.nal_count, 4U);

    video::ParamSetCache cache;
    EXPECT_TRUE(cache.update(idr_with_ps, info));
    EXPECT_TRUE(cache.complete());
    EXPECT_EQ(cache.generation(), 1U);

    // 同一套参数集再次更新不递增 generation。
    EXPECT_FALSE(cache.update(idr_with_ps, info));
    EXPECT_EQ(cache.generation(), 1U);

    // 构造不含参数集的 CRA 关键帧，验证缓存前置拼接。
    std::vector<std::byte> bare_cra;
    append_nal(bare_cra, true, 21 /* CRA */, {0xDD, 0xEE});
    const auto bare_info = video::inspect_hevc_access_unit(bare_cra);
    EXPECT_TRUE(bare_info.is_irap);
    EXPECT_FALSE(bare_info.has_all_param_sets());

    std::vector<std::byte> merged;
    ASSERT_TRUE(cache.prepend_missing_into(bare_cra, bare_info, merged));
    const auto merged_info = video::inspect_hevc_access_unit(merged);
    EXPECT_TRUE(merged_info.has_all_param_sets());
    EXPECT_TRUE(merged_info.is_irap);

    // 普通 TRAIL_R 非关键帧。
    std::vector<std::byte> trail;
    append_nal(trail, true, 1, {0x01, 0x02});
    const auto trail_info = video::inspect_hevc_access_unit(trail);
    EXPECT_FALSE(trail_info.is_irap);
    EXPECT_TRUE(trail_info.has_vcl);
}

TEST(HevcNal, ParsesRealX265SpsDimensionsIncluding1080pCrop) {
    for (const auto& [w, h] :
         std::array<std::pair<int, int>, 3>{{{640, 360}, {1280, 720}, {1920, 1080}}}) {
        vsim::SyntheticConfig cfg{};
        cfg.width = w;
        cfg.height = h;
        cfg.fps = 30;
        cfg.keyint = 15;
        cfg.num_frames = 2;
        cfg.encoder = "x265";
        auto frames = vsim::generate_synthetic_frames(cfg);
        ASSERT_TRUE(frames.has_value()) << frames.error().context;
        ASSERT_FALSE(frames->empty());

        const auto info = video::inspect_hevc_access_unit((*frames)[0].annexb);
        ASSERT_TRUE(info.has_all_param_sets());
        ASSERT_TRUE(info.is_irap);
        const auto sps_span = std::span<const std::byte>{(*frames)[0].annexb}.subspan(
            info.sps.nal_offset, info.sps.nal_bytes);
        const auto dims = video::parse_hevc_sps_dimensions(sps_span);
        ASSERT_TRUE(dims.has_value());
        EXPECT_EQ(dims->width, static_cast<std::uint32_t>(w));
        EXPECT_EQ(dims->height, static_cast<std::uint32_t>(h));
    }
}

} // namespace
