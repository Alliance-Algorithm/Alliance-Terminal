#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <gtest/gtest.h>

#include "video/protocol.hpp"
#include "video/reassembler.hpp"

namespace {

namespace video = terminal::video;

std::vector<std::byte> make_datagram(
    std::uint16_t frame_id, std::uint16_t frag_index, std::uint32_t frame_bytes,
    std::span<const std::byte> payload) {
    std::vector<std::byte> out(video::kUdpHeaderBytes + payload.size());
    video::encode_udp_header(
        std::span<std::byte, video::kUdpHeaderBytes>{out.data(), video::kUdpHeaderBytes},
        video::UdpHeader{frame_id, frag_index, frame_bytes});
    if (!payload.empty()) {
        std::memcpy(out.data() + video::kUdpHeaderBytes, payload.data(), payload.size());
    }
    return out;
}

std::vector<std::byte> make_pattern(std::size_t size, std::uint8_t seed) {
    std::vector<std::byte> out(size);
    for (std::size_t i = 0; i < size; ++i) {
        out[i] = static_cast<std::byte>((seed + i * 31U) & 0xFFU);
    }
    return out;
}

TEST(VideoProtocol, UdpHeaderGoldenBytesRoundTrip) {
    std::array<std::byte, video::kUdpHeaderBytes> buf{};
    video::encode_udp_header(buf, video::UdpHeader{0x1234, 0x0007, 0x00010203});
    EXPECT_EQ(std::to_integer<std::uint8_t>(buf[0]), 0x12);
    EXPECT_EQ(std::to_integer<std::uint8_t>(buf[1]), 0x34);
    EXPECT_EQ(std::to_integer<std::uint8_t>(buf[2]), 0x00);
    EXPECT_EQ(std::to_integer<std::uint8_t>(buf[3]), 0x07);
    EXPECT_EQ(std::to_integer<std::uint8_t>(buf[4]), 0x00);
    EXPECT_EQ(std::to_integer<std::uint8_t>(buf[5]), 0x01);
    EXPECT_EQ(std::to_integer<std::uint8_t>(buf[6]), 0x02);
    EXPECT_EQ(std::to_integer<std::uint8_t>(buf[7]), 0x03);

    auto decoded = video::decode_udp_header(buf);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->frame_id, 0x1234U);
    EXPECT_EQ(decoded->frag_index, 7U);
    EXPECT_EQ(decoded->frame_bytes, 0x00010203U);

    EXPECT_FALSE(video::decode_udp_header(std::span<const std::byte>{buf.data(), 7}).has_value());
}

TEST(VideoProtocol, StreamHeaderRoundTripAndValidation) {
    video::StreamFrameHeader hdr{};
    hdr.flags = video::kFlagIrap | video::kFlagHasParamSets;
    hdr.frame_id = 42;
    hdr.payload_bytes = 12345;
    hdr.first_pkt_mono_ns = 1000;
    hdr.assembled_mono_ns = 2000;
    hdr.sent_mono_ns = 3000;
    hdr.seq = 99;

    std::array<std::byte, video::kStreamHeaderBytes> raw{};
    video::encode_stream_header(raw, hdr);
    auto parsed = video::decode_stream_header(raw);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->flags, hdr.flags);
    EXPECT_EQ(parsed->frame_id, 42U);
    EXPECT_EQ(parsed->payload_bytes, 12345U);
    EXPECT_EQ(parsed->first_pkt_mono_ns, 1000);
    EXPECT_EQ(parsed->assembled_mono_ns, 2000);
    EXPECT_EQ(parsed->sent_mono_ns, 3000);
    EXPECT_EQ(parsed->seq, 99U);

    raw[0] = std::byte{'X'};
    EXPECT_FALSE(video::decode_stream_header(raw).has_value());
}

TEST(VideoReassembler, InOrderOutOfOrderAndNonUniformFrags) {
    video::Reassembler r{};
    std::vector<std::vector<std::byte>> emitted;
    auto cb = [&](const video::ReassembledFrameView& f) {
        emitted.emplace_back(f.payload.begin(), f.payload.end());
    };

    // 帧 10：非等长分片乱序到达（500 + 200 + 300 = 1000），验证不依赖 frag_index * 1392。
    const auto frame10 = make_pattern(1000, 1);
    const auto f10_p0 = make_datagram(10, 0, 1000, std::span{frame10}.subspan(0, 500));
    const auto f10_p1 = make_datagram(10, 1, 1000, std::span{frame10}.subspan(500, 200));
    const auto f10_p2 = make_datagram(10, 2, 1000, std::span{frame10}.subspan(700, 300));

    r.push_datagram(f10_p2, 1'000'000, cb);
    r.push_datagram(f10_p0, 2'000'000, cb);
    // 重复分片不应重复计数或损坏结果。
    r.push_datagram(f10_p0, 2'500'000, cb);
    EXPECT_TRUE(emitted.empty());
    r.push_datagram(f10_p1, 3'000'000, cb);

    ASSERT_EQ(emitted.size(), 1U);
    EXPECT_EQ(emitted[0], frame10);
    EXPECT_EQ(r.stats().duplicate_frags, 1U);

    // 迟到分片应被已完成滑窗拒收。
    r.push_datagram(f10_p1, 4'000'000, cb);
    EXPECT_EQ(emitted.size(), 1U);
    EXPECT_EQ(r.stats().late_frags, 1U);
}

TEST(VideoReassembler, WraparoundTimeoutLeadEvictionAndStrictRejects) {
    video::ReassemblerConfig cfg{};
    cfg.frame_timeout_ns = 50'000'000;
    cfg.max_frame_lead = 3;
    video::Reassembler r{cfg};

    std::vector<std::uint16_t> emitted_ids;
    auto cb = [&](const video::ReassembledFrameView& f) { emitted_ids.push_back(f.frame_id); };

    // 16 位回绕：65534 -> 65535 -> 0 -> 1
    for (std::uint16_t id : std::array<std::uint16_t, 4>{65534, 65535, 0, 1}) {
        const auto payload = make_pattern(300, static_cast<std::uint8_t>(id));
        const auto d = make_datagram(id, 0, 300, payload);
        r.push_datagram(
            d, 10'000'000 + static_cast<std::int64_t>(emitted_ids.size()) * 1'000'000, cb);
    }
    ASSERT_EQ(emitted_ids.size(), 4U);
    EXPECT_EQ(emitted_ids[0], 65534U);
    EXPECT_EQ(emitted_ids[3], 1U);

    // 残帧 2 缺片，推进到 6（领先 > 3）应被立即淘汰且绝不输出。
    const auto partial2 = make_pattern(500, 2);
    r.push_datagram(make_datagram(2, 0, 1000, partial2), 20'000'000, cb);
    EXPECT_EQ(r.active_slots(), 1U);
    const auto full6 = make_pattern(400, 6);
    r.push_datagram(make_datagram(6, 0, 400, full6), 25'000'000, cb);
    EXPECT_EQ(emitted_ids.size(), 5U);
    EXPECT_EQ(emitted_ids.back(), 6U);
    EXPECT_EQ(r.stats().frames_evicted_lead, 1U);

    // 残帧 7 缺片，50ms 后主动 expire 淘汰。
    r.push_datagram(make_datagram(7, 0, 1000, partial2), 30'000'000, cb);
    EXPECT_EQ(r.active_slots(), 1U);
    r.expire(81'000'000);
    EXPECT_EQ(r.active_slots(), 0U);
    EXPECT_EQ(r.stats().frames_timed_out, 1U);

    // 超限包（>1400 B）与 frame_bytes 冲突包被拒绝。
    const auto oversize = make_datagram(8, 0, 1450, make_pattern(1450, 8));
    r.push_datagram(oversize, 90'000'000, cb);
    EXPECT_GE(r.stats().packets_rejected, 1U);

    // 非连续 frag_index（跳过 0 直接收 1 且总长等于 frame_bytes）绝不能放出。
    const auto hole_payload = make_pattern(400, 9);
    r.push_datagram(make_datagram(9, 1, 400, hole_payload), 95'000'000, cb);
    EXPECT_EQ(emitted_ids.size(), 5U);
}

} // namespace
