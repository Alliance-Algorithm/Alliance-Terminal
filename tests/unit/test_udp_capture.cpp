#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "tools/udp_capture/capture_format.hpp"
#include "tools/udp_capture/stream_inspector.hpp"

namespace {

namespace cap = terminal::tools::udp_capture;
namespace core = terminal::core;

std::vector<std::byte> make_bytes(std::initializer_list<std::uint8_t> init) {
    std::vector<std::byte> out;
    out.reserve(init.size());
    for (std::uint8_t value : init) {
        out.push_back(static_cast<std::byte>(value));
    }
    return out;
}

std::vector<std::byte> make_hevc_nal(
    std::uint8_t nal_type, std::size_t body_len, bool use_3byte_start_code = false,
    std::uint8_t first_slice_byte = 0x80) {
    std::vector<std::byte> out;
    if (use_3byte_start_code) {
        out.push_back(std::byte{0x00});
        out.push_back(std::byte{0x00});
        out.push_back(std::byte{0x01});
    } else {
        out.push_back(std::byte{0x00});
        out.push_back(std::byte{0x00});
        out.push_back(std::byte{0x00});
        out.push_back(std::byte{0x01});
    }
    const auto hdr0 = static_cast<std::uint8_t>((nal_type & 0x3FU) << 1U);
    out.push_back(static_cast<std::byte>(hdr0));
    out.push_back(std::byte{0x01}); // nuh_temporal_id_plus1 = 1
    if (body_len > 0) {
        out.push_back(static_cast<std::byte>(first_slice_byte));
        for (std::size_t i = 1; i < body_len; ++i) {
            out.push_back(static_cast<std::byte>((i + nal_type) & 0xFFU));
        }
    }
    return out;
}

std::vector<std::byte> concat(std::initializer_list<std::vector<std::byte>> chunks) {
    std::vector<std::byte> out;
    for (const auto& chunk : chunks) {
        out.insert(out.end(), chunk.begin(), chunk.end());
    }
    return out;
}

std::vector<std::byte> make_video_datagram(
    std::uint16_t frame_id, std::uint16_t frag_index, std::uint32_t frame_bytes,
    std::span<const std::byte> body) {
    std::vector<std::byte> pkt(cap::kVideoHeaderBytes + body.size());
    cap::detail::write_be16(pkt.data(), frame_id);
    cap::detail::write_be16(pkt.data() + 2, frag_index);
    cap::detail::write_be32(pkt.data() + 4, frame_bytes);
    if (!body.empty()) {
        std::memcpy(pkt.data() + cap::kVideoHeaderBytes, body.data(), body.size());
    }
    return pkt;
}

std::filesystem::path make_temp_file(const std::string& suffix) {
    return std::filesystem::temp_directory_path()
         / ("alliance_udp_capture_test_"
            + std::to_string(static_cast<unsigned long long>(::getpid())) + "_" + suffix);
}

TEST(UdpCaptureFormatTest, FileHeaderGoldenBytesAndErrors) {
    cap::FileHeader hdr{};
    hdr.version = cap::kCaptureVersion;
    hdr.listen_port = 3334;
    hdr.start_mono_ns = 0x0102030405060708LL;
    hdr.start_realtime_ns = 0x1112131415161718LL;
    hdr.flags = 0xAABBCCDDu;
    hdr.rcvbuf_bytes = 8388608u;

    const auto encoded = cap::encode_file_header(hdr);
    const std::array<std::uint8_t, 32> expected = {
        0x41, 0x54, 0x55, 0x43,     // "ATUC"
        0x00, 0x01,                 // version = 1
        0x0D, 0x06,                 // port = 3334
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x11, 0x12, 0x13, 0x14,
        0x15, 0x16, 0x17, 0x18, 0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x80, 0x00, 0x00, // 8 MiB
    };
    for (std::size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(std::to_integer<std::uint8_t>(encoded[i]), expected[i]) << "offset " << i;
    }

    auto decoded = cap::decode_file_header(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->version, hdr.version);
    EXPECT_EQ(decoded->listen_port, hdr.listen_port);
    EXPECT_EQ(decoded->start_mono_ns, hdr.start_mono_ns);
    EXPECT_EQ(decoded->start_realtime_ns, hdr.start_realtime_ns);
    EXPECT_EQ(decoded->flags, hdr.flags);
    EXPECT_EQ(decoded->rcvbuf_bytes, hdr.rcvbuf_bytes);

    auto bad_magic = encoded;
    bad_magic[0] = std::byte{'X'};
    auto bad_res = cap::decode_file_header(bad_magic);
    ASSERT_FALSE(bad_res.has_value());
    EXPECT_EQ(bad_res.error().code, core::ErrorCode::Protocol);

    auto bad_ver = encoded;
    bad_ver[5] = std::byte{0x02};
    auto ver_res = cap::decode_file_header(bad_ver);
    ASSERT_FALSE(ver_res.has_value());
    EXPECT_EQ(ver_res.error().code, core::ErrorCode::Unsupported);

    auto short_res = cap::decode_file_header(std::span<const std::byte>{encoded}.first(16));
    ASSERT_FALSE(short_res.has_value());
    EXPECT_EQ(short_res.error().code, core::ErrorCode::Truncated);
}

TEST(UdpCaptureFormatTest, PacketHeaderGoldenBytes) {
    cap::PacketHeader hdr{};
    hdr.t_mono_ns = 0x0000000102030405LL;
    hdr.src_ipv4 = 0xC0A8010Au;                                                 // 192.168.1.10
    hdr.src_port = 54321u;
    hdr.payload_bytes = 1400u;
    hdr.kernel_drops = 7u;

    const auto encoded = cap::encode_packet_header(hdr);
    const std::array<std::uint8_t, 20> expected = {
        0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0xC0, 0xA8,
        0x01, 0x0A, 0xD4, 0x31, 0x05, 0x78, 0x00, 0x00, 0x00, 0x07,
    };
    for (std::size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(std::to_integer<std::uint8_t>(encoded[i]), expected[i]) << "offset " << i;
    }
    EXPECT_EQ(cap::format_ipv4(hdr.src_ipv4), "192.168.1.10");

    auto decoded = cap::decode_packet_header(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->t_mono_ns, hdr.t_mono_ns);
    EXPECT_EQ(decoded->src_ipv4, hdr.src_ipv4);
    EXPECT_EQ(decoded->src_port, hdr.src_port);
    EXPECT_EQ(decoded->payload_bytes, hdr.payload_bytes);
    EXPECT_EQ(decoded->kernel_drops, hdr.kernel_drops);
}

TEST(UdpCaptureFormatTest, RoundtripAndTruncatedTailRecovery) {
    const auto path = make_temp_file("roundtrip.udpc");
    std::filesystem::remove(path);

    cap::FileHeader fhdr{};
    fhdr.listen_port = 3334;
    fhdr.start_mono_ns = 1'000'000;
    fhdr.start_realtime_ns = 2'000'000;
    fhdr.rcvbuf_bytes = 4'194'304;

    auto writer = cap::CaptureWriter::open(path.string(), fhdr);
    ASSERT_TRUE(writer.has_value());

    const auto p0 = make_bytes({1, 2, 3, 4, 5});
    const auto p1 = make_bytes({9, 8, 7});
    const std::vector<std::byte> p2;

    ASSERT_TRUE(writer->write_packet(cap::PacketHeader{1'100'000, 0x7F000001u, 4000, 0, 0}, p0)
                    .has_value());
    ASSERT_TRUE(writer->write_packet(cap::PacketHeader{1'200'000, 0xC0A80102u, 4001, 0, 2}, p1)
                    .has_value());
    ASSERT_TRUE(writer->write_packet(cap::PacketHeader{1'300'000, 0xC0A80102u, 4001, 0, 2}, p2)
                    .has_value());
    ASSERT_TRUE(writer->close(false).has_value());

    // 模拟崩溃截断：在文件末尾追加 11 字节残缺包头
    {
        std::ofstream append(path, std::ios::binary | std::ios::app);
        const char junk[11] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
        append.write(junk, sizeof(junk));
    }

    auto reader = cap::CaptureReader::open(path.string());
    ASSERT_TRUE(reader.has_value());
    EXPECT_EQ(reader->file_header().listen_port, 3334);
    EXPECT_EQ(reader->file_header().rcvbuf_bytes, 4'194'304u);

    cap::PacketRecord rec{};
    auto r0 = reader->read_next(rec);
    ASSERT_TRUE(r0.has_value() && *r0);
    EXPECT_EQ(rec.payload, p0);
    EXPECT_EQ(rec.header.src_port, 4000);

    auto r1 = reader->read_next(rec);
    ASSERT_TRUE(r1.has_value() && *r1);
    EXPECT_EQ(rec.payload, p1);
    EXPECT_EQ(rec.header.kernel_drops, 2u);

    auto r2 = reader->read_next(rec);
    ASSERT_TRUE(r2.has_value() && *r2);
    EXPECT_TRUE(rec.payload.empty());

    auto r3 = reader->read_next(rec);
    ASSERT_TRUE(r3.has_value());
    EXPECT_FALSE(*r3);
    EXPECT_TRUE(reader->truncated_tail());
    EXPECT_EQ(reader->truncated_tail_bytes(), 11u);
    EXPECT_EQ(reader->packets_read(), 3u);

    ASSERT_TRUE(reader->rewind().has_value());
    auto again = reader->read_next(rec);
    ASSERT_TRUE(again.has_value() && *again);
    EXPECT_EQ(rec.payload, p0);

    std::filesystem::remove(path);
}

TEST(UdpCaptureInspectorTest, ReassemblyWraparoundAnomaliesAndExport) {
    const auto h265_path = make_temp_file("export.h265");
    const auto json_path = make_temp_file("report.json");
    std::filesystem::remove(h265_path);
    std::filesystem::remove(json_path);

    cap::InspectOptions opts{};
    opts.reassembly_timeout_ms = 500;
    opts.trace_frames = 10;
    opts.preview_packets = 3;
    opts.export_h265_path = h265_path.string();
    opts.export_all_frames = false;

    cap::StreamInspector inspector{opts};
    ASSERT_TRUE(inspector.open_export_if_needed().has_value());

    std::int64_t t_ns = 10'000'000;
    auto feed = [&](std::span<const std::byte> datagram, std::int64_t dt_us = 1000) {
        t_ns += dt_us * 1000;
        cap::PacketHeader ph{};
        ph.t_mono_ns = t_ns;
        ph.src_ipv4 = 0xC0A80164u;
        ph.src_port = 33340;
        ph.payload_bytes = static_cast<std::uint16_t>(datagram.size());
        ASSERT_TRUE(inspector.feed_packet(ph, datagram).has_value());
    };

    // Frame 65534: 开场普通 P 帧（无参数集，导出时应被跳过）
    const auto frame_65534 = make_hevc_nal(1, 200);
    feed(
        make_video_datagram(65534, 0, static_cast<std::uint32_t>(frame_65534.size()), frame_65534),
        0);

    // Frame 65535: VPS + SPS + PPS + IDR，切成 3 片（非末片 1392B），乱序到达 [2, 0, 1] + 重复片 +
    // 迟到片
    const auto frame_65535 = concat({
        make_hevc_nal(32, 20),
        make_hevc_nal(33, 30),
        make_hevc_nal(34, 15),
        make_hevc_nal(19, 3000),
    });
    ASSERT_GT(frame_65535.size(), 2784u);
    const auto f65535_span = std::span<const std::byte>{frame_65535};
    const auto f65535_p0 = f65535_span.subspan(0, 1392);
    const auto f65535_p1 = f65535_span.subspan(1392, 1392);
    const auto f65535_p2 = f65535_span.subspan(2784);

    feed(
        make_video_datagram(65535, 2, static_cast<std::uint32_t>(frame_65535.size()), f65535_p2),
        16000);
    feed(
        make_video_datagram(65535, 0, static_cast<std::uint32_t>(frame_65535.size()), f65535_p0),
        200);
    feed(
        make_video_datagram(65535, 0, static_cast<std::uint32_t>(frame_65535.size()), f65535_p0),
        100); // dup
    // 同一帧发一个 frame_bytes 不一致的异常包
    feed(
        make_video_datagram(
            65535, 1, static_cast<std::uint32_t>(frame_65535.size() + 10), f65535_p1),
        100);
    feed(
        make_video_datagram(65535, 1, static_cast<std::uint32_t>(frame_65535.size()), f65535_p1),
        200);
    // 完成后再来一个迟到分片
    feed(
        make_video_datagram(65535, 2, static_cast<std::uint32_t>(frame_65535.size()), f65535_p2),
        100);

    // Frame 0（16 位回绕）：双 VCL 切片（3B + 4B 起始码）
    const auto frame_0 = concat({
        make_hevc_nal(1, 100, true, 0x80),
        make_hevc_nal(1, 120, false, 0x00),
    });
    feed(make_video_datagram(0, 0, static_cast<std::uint32_t>(frame_0.size()), frame_0), 16000);

    // Frame 1：缺第 1 片（将在 EOF/超时被计为残帧）
    const auto frame_1_part0 = make_bytes({0x00, 0x00, 0x00, 0x01, 0x02, 0x01, 0x80, 0x11});
    feed(make_video_datagram(1, 0, 500, frame_1_part0), 16000);

    // 异常包：<8B、==8B、>1400B
    const auto tiny_pkt = make_bytes({0xDE, 0xAD, 0xBE});
    feed(tiny_pkt, 500);
    feed(make_video_datagram(2, 0, 100, {}), 500); // ==8B
    std::vector<std::byte> oversized_body(1420, std::byte{0x55});
    const auto frame_2 =
        make_hevc_nal(21, 1410);          // CRA_NUT(21), total 1416B -> datagram 1424B > 1400B
    feed(make_video_datagram(2, 0, static_cast<std::uint32_t>(frame_2.size()), frame_2), 16000);

    auto report = inspector.finish();
    ASSERT_TRUE(report.has_value());

    EXPECT_EQ(report->completed_frames, 4u);
    EXPECT_EQ(report->first_frame_id, 65534u);
    EXPECT_EQ(report->last_frame_id, 2u);
    EXPECT_EQ(report->frame_id_wraps, 1u);
    EXPECT_EQ(report->frame_id_gaps, 1u); // Frame 1 missing
    EXPECT_EQ(report->incomplete_at_eof, 1u);
    EXPECT_EQ(report->duplicate_fragments, 1u);
    EXPECT_EQ(report->out_of_order_fragments, 1u);
    EXPECT_EQ(report->late_fragments, 1u);
    EXPECT_EQ(report->frame_bytes_mismatch_packets, 1u);
    EXPECT_EQ(report->packets_lt_8_bytes, 1u);
    EXPECT_EQ(report->packets_eq_8_bytes, 1u);
    EXPECT_EQ(report->packets_gt_1400_bytes, 1u);
    EXPECT_EQ(report->non_last_frag_count, 2u);
    EXPECT_EQ(report->non_last_frag_min_bytes, 1392u);
    EXPECT_EQ(report->non_last_frag_max_bytes, 1392u);
    EXPECT_EQ(report->non_last_frag_not_1392, 0u);

    EXPECT_EQ(report->starts_with_annexb_frames, 4u);
    EXPECT_EQ(report->missing_annexb_frames, 0u);
    EXPECT_EQ(report->frames_with_vps, 1u);
    EXPECT_EQ(report->frames_with_sps, 1u);
    EXPECT_EQ(report->frames_with_pps, 1u);
    EXPECT_EQ(report->irap_frames, 2u);
    EXPECT_EQ(report->idr_frames, 1u);
    EXPECT_EQ(report->cra_frames, 1u);
    EXPECT_EQ(report->irap_with_full_ps, 1u);
    EXPECT_EQ(report->multi_vcl_frames, 1u);
    EXPECT_EQ(report->vcl_first_slice_true, 4u);
    ASSERT_TRUE(report->first_irap_frame_index.has_value());
    EXPECT_EQ(*report->first_irap_frame_index, 1u);
    EXPECT_EQ(report->packet_previews.size(), 3u);
    EXPECT_EQ(report->frame_traces.size(), 4u);

    // 验证导出的 .h265 只包含从首个 IRAP (frame_65535) 开始的 3 帧
    EXPECT_EQ(report->exported_h265_frames, 3u);
    const auto expected_export = concat({frame_65535, frame_0, frame_2});
    EXPECT_EQ(report->exported_h265_bytes, expected_export.size());

    std::ifstream exported_in(h265_path, std::ios::binary);
    std::vector<char> actual_chars(
        (std::istreambuf_iterator<char>(exported_in)), std::istreambuf_iterator<char>());
    ASSERT_EQ(actual_chars.size(), expected_export.size());
    EXPECT_EQ(std::memcmp(actual_chars.data(), expected_export.data(), expected_export.size()), 0);

    ASSERT_TRUE(cap::write_inspection_json(*report, json_path.string()).has_value());
    EXPECT_GT(std::filesystem::file_size(json_path), 100u);

    std::filesystem::remove(h265_path);
    std::filesystem::remove(json_path);
}

} // namespace
