#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <unistd.h>

#include "ipc.pb.h"
#include "terminal_ipc/control_link.hpp"
#include "terminal_ipc/fd.hpp"
#include "terminal_ipc/frame.hpp"
#include "terminal_ipc/seqpacket.hpp"
#include "terminal_ipc/session.hpp"
#include "terminal_ipc/wire.hpp"

namespace {

namespace link = terminal::link;

std::int64_t g_fake_now = 1'000'000'000;
std::int64_t fake_clock() noexcept { return g_fake_now; }

TEST(FrameV2, GoldenBytesAndVersionCheck) {
    link::FrameHeader header{};
    header.proto_version = link::kFrameVersion;
    header.msg_type = link::kMsgUpData;
    header.flags = 0x0102;
    header.body_len = 0x0010;
    header.session_id = 0x0102030405060708ULL;
    header.seq = 0x1112131415161718ULL;
    header.t_mono_ns = 0x2122232425262728LL;

    const auto encoded = link::encode_header(header);
    // Magic 'A','T' (0x41, 0x54), version 2, msg_type 3
    EXPECT_EQ(encoded[0], std::byte{0x41});
    EXPECT_EQ(encoded[1], std::byte{0x54});
    EXPECT_EQ(encoded[2], std::byte{0x02});
    EXPECT_EQ(encoded[3], std::byte{0x03});
    EXPECT_EQ(encoded[4], std::byte{0x01});
    EXPECT_EQ(encoded[5], std::byte{0x02});
    EXPECT_EQ(encoded[6], std::byte{0x00});
    EXPECT_EQ(encoded[7], std::byte{0x10});
    EXPECT_EQ(encoded[8], std::byte{0x01});
    EXPECT_EQ(encoded[15], std::byte{0x08});
    EXPECT_EQ(encoded[16], std::byte{0x11});
    EXPECT_EQ(encoded[23], std::byte{0x18});
    EXPECT_EQ(encoded[24], std::byte{0x21});
    EXPECT_EQ(encoded[31], std::byte{0x28});

    const auto decoded = link::decode_header(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->proto_version, 2U);
    EXPECT_EQ(decoded->msg_type, link::kMsgUpData);
    EXPECT_EQ(decoded->flags, 0x0102U);
    EXPECT_EQ(decoded->body_len, 0x0010U);
    EXPECT_EQ(decoded->session_id, header.session_id);
    EXPECT_EQ(decoded->seq, header.seq);
    EXPECT_EQ(decoded->t_mono_ns, header.t_mono_ns);

    // 拒绝旧版 magic ('T','L') 与旧版 proto_version (1)
    auto legacy_magic = encoded;
    legacy_magic[0] = std::byte{0x54};
    legacy_magic[1] = std::byte{0x4C};
    EXPECT_FALSE(link::decode_header(legacy_magic).has_value());

    auto legacy_ver = encoded;
    legacy_ver[2] = std::byte{0x01};
    EXPECT_FALSE(link::decode_header(legacy_ver).has_value());
}

TEST(ControlLinkV2, ChannelIdsAlignedWithTopicsAndRoundTrip) {
    EXPECT_EQ(link::kControlProtoVersion, 2U);
    EXPECT_EQ(link::kChannelCustomControl, 2U);
    EXPECT_EQ(link::kChannelCustomByteBlock, 26U);

    std::array<std::byte, 256> buf{};
    link::Hello hello{2, link::kCapUpData | link::kCapDownData | link::kCapHealth, "node/1.0"};
    auto hello_len = link::encode_hello(hello, buf);
    ASSERT_TRUE(hello_len.has_value());
    auto hello_dec = link::decode_hello(std::span<const std::byte>{buf.data(), *hello_len});
    ASSERT_TRUE(hello_dec.has_value());
    EXPECT_EQ(hello_dec->proto_version, 2U);
    EXPECT_EQ(hello_dec->capabilities, hello.capabilities);
    EXPECT_EQ(hello_dec->client_version, "node/1.0");

    const std::array<std::byte, 4> payload{
        std::byte{0x0A}, std::byte{0x02}, std::byte{0x55}, std::byte{0xAA}};
    link::UpData up{link::kChannelCustomControl, 123456789LL, payload};
    auto up_len = link::encode_up_data(up, buf);
    ASSERT_TRUE(up_len.has_value());
    auto up_dec = link::decode_up_data(std::span<const std::byte>{buf.data(), *up_len});
    ASSERT_TRUE(up_dec.has_value());
    EXPECT_EQ(up_dec->channel, 2U);
    EXPECT_EQ(up_dec->t_src_ns, 123456789LL);
    ASSERT_EQ(up_dec->payload.size(), 4U);
    EXPECT_EQ(up_dec->payload[3], std::byte{0xAA});

    link::DownData down{link::kChannelCustomByteBlock, 987654321LL, payload};
    auto down_len = link::encode_down_data(down, buf);
    ASSERT_TRUE(down_len.has_value());
    auto down_dec = link::decode_down_data(std::span<const std::byte>{buf.data(), *down_len});
    ASSERT_TRUE(down_dec.has_value());
    EXPECT_EQ(down_dec->channel, 26U);
    EXPECT_EQ(down_dec->t_recv_ns, 987654321LL);
}

TEST(SessionV2, SeqpacketPeerCredAndGapDetection) {
    auto pair = link::Socket::pair();
    ASSERT_TRUE(pair.has_value());

    const auto cred = pair->first.peer_cred();
    ASSERT_TRUE(cred.has_value());
    EXPECT_EQ(cred->uid, ::geteuid());

    link::SessionOptions tx_opts{link::Role::Connector, 42, 512, &fake_clock};
    link::SessionOptions rx_opts{link::Role::Acceptor, 99, 512, &fake_clock};
    link::Session tx{std::move(pair->first), tx_opts};
    link::Session rx{std::move(pair->second), rx_opts};

    std::array<std::byte, 256> frame_buf{};
    std::array<std::byte, 256> recv_buf{};
    const std::array<std::byte, 3> body{std::byte{1}, std::byte{2}, std::byte{3}};

    auto n1 = tx.prepare(link::kMsgUpData, body, frame_buf);
    ASSERT_TRUE(n1.has_value());
    ASSERT_TRUE(tx.send_prepared({frame_buf.data(), *n1}).has_value());

    // 准备一帧但不发，制造 seq gap=1
    auto skipped = tx.prepare(link::kMsgUpData, body, frame_buf);
    ASSERT_TRUE(skipped.has_value());

    auto n3 = tx.prepare(link::kMsgUpData, body, frame_buf);
    ASSERT_TRUE(n3.has_value());
    ASSERT_TRUE(tx.send_prepared({frame_buf.data(), *n3}).has_value());

    auto f1 = rx.recv(recv_buf);
    ASSERT_TRUE(f1.has_value());
    EXPECT_EQ(f1->header.seq, 1U);
    EXPECT_EQ(rx.stats().rx_gaps, 0U);

    auto f3 = rx.recv(recv_buf);
    ASSERT_TRUE(f3.has_value());
    EXPECT_EQ(f3->header.seq, 3U);
    EXPECT_EQ(rx.stats().rx_gaps, 1U);
}

TEST(TerminalIpcRegressions, WireTag64BitTruncationAndProtoInterop) {
    // (1ULL << 35) | (1ULL << 3) 截断为 uint32 后会误判成 field=1，必须拒绝。
    std::array<std::byte, 16> raw{};
    link::wire::Writer writer{raw};
    ASSERT_TRUE(writer.varint((1ULL << 35U) | (1ULL << 3U)).has_value());
    link::wire::Reader reader{std::span<const std::byte>{raw.data(), writer.size()}};
    const auto tag = reader.tag();
    EXPECT_FALSE(tag.has_value());
    EXPECT_EQ(tag.error().code, link::ErrorCode::Protocol);

    // 验证手写 control_link 与 protoc 生成的 ipc.pb.h 线格式完全一致。
    std::array<std::byte, 256> buf{};
    link::HelloAck hand_ack{2, link::kCapUpData | link::kCapHealth, "2027-V1.0.0"};
    const auto len = link::encode_hello_ack(hand_ack, buf);
    ASSERT_TRUE(len.has_value());
    terminal::ipc::HelloAck pb_ack;
    ASSERT_TRUE(pb_ack.ParseFromArray(buf.data(), static_cast<int>(*len)));
    EXPECT_EQ(pb_ack.proto_version(), 2U);
    EXPECT_EQ(pb_ack.capabilities(), hand_ack.capabilities);
    EXPECT_EQ(pb_ack.protocol_rev(), "2027-V1.0.0");

    terminal::ipc::UpData pb_up;
    pb_up.set_channel(link::kChannelCustomControl);
    pb_up.set_t_src_ns(42424242LL);
    pb_up.set_payload("XYZ");
    std::string serialized;
    ASSERT_TRUE(pb_up.SerializeToString(&serialized));
    const auto* bytes = reinterpret_cast<const std::byte*>(serialized.data());
    const auto hand_up = link::decode_up_data({bytes, serialized.size()});
    ASSERT_TRUE(hand_up.has_value());
    EXPECT_EQ(hand_up->channel, link::kChannelCustomControl);
    EXPECT_EQ(hand_up->t_src_ns, 42424242LL);
    EXPECT_EQ(hand_up->payload.size(), 3U);
}

TEST(TerminalIpcRegressions, SessionBoundsSeqZeroAnomalyAndMoveState) {
    auto pair = link::Socket::pair();
    ASSERT_TRUE(pair.has_value());

    // UniqueFd 自重置不得关闭 fd。
    const int dup_fd = ::dup(pair->first.fd());
    ASSERT_GE(dup_fd, 0);
    {
        link::UniqueFd owned{dup_fd};
        owned.reset(owned.get());
        EXPECT_EQ(owned.get(), dup_fd);
    }

    // rx 限制 max_body_bytes = 16，tx 发 32 B 应被 rx 拒绝。
    link::SessionOptions rx_opts{link::Role::Acceptor, 99, 16, &fake_clock};
    link::Session rx{std::move(pair->second), rx_opts};
    link::Session rx_moved{std::move(rx)};
    EXPECT_EQ(rx.state(), link::SessionState::Closed);

    std::array<std::byte, 64> raw_frame{};
    std::array<std::byte, 32> big_body{};
    link::FrameHeader hdr{};
    hdr.msg_type = link::kMsgUpData;
    hdr.session_id = 7;
    hdr.seq = 1;
    hdr.t_mono_ns = 100;
    auto flen = link::encode_frame(hdr, big_body, raw_frame);
    ASSERT_TRUE(flen.has_value());
    ASSERT_TRUE(pair->first.send({raw_frame.data(), *flen}).has_value());

    std::array<std::byte, 256> recv_buf{};
    auto oversized = rx_moved.recv(recv_buf);
    ASSERT_FALSE(oversized.has_value());
    EXPECT_EQ(oversized.error().code, link::ErrorCode::TooLarge);

    // 验证乱序帧不会回退 last_seq_ 制造虚假 gap，且 UINT64_MAX 不溢出。
    auto pair2 = link::Socket::pair();
    ASSERT_TRUE(pair2.has_value());
    link::Session rx2{
        std::move(pair2->second), link::SessionOptions{link::Role::Acceptor, 99, 128, &fake_clock}};
    const std::array<std::byte, 2> small_body{std::byte{1}, std::byte{2}};

    auto send_seq = [&](std::uint64_t seq) {
        link::FrameHeader h{};
        h.msg_type = link::kMsgUpData;
        h.session_id = 88;
        h.seq = seq;
        h.t_mono_ns = 200;
        auto n = link::encode_frame(h, small_body, raw_frame);
        ASSERT_TRUE(n.has_value());
        ASSERT_TRUE(pair2->first.send({raw_frame.data(), *n}).has_value());
    };

    send_seq(10);
    ASSERT_TRUE(rx2.recv(recv_buf).has_value());
    send_seq(2);  // 迟到/乱序
    ASSERT_TRUE(rx2.recv(recv_buf).has_value());
    EXPECT_EQ(rx2.stats().rx_anomalies, 1U);
    EXPECT_EQ(rx2.stats().rx_gaps, 0U);
    send_seq(11); // 紧接 10，不得因为 2 产生虚假 gap
    ASSERT_TRUE(rx2.recv(recv_buf).has_value());
    EXPECT_EQ(rx2.stats().rx_gaps, 0U);

    send_seq(std::numeric_limits<std::uint64_t>::max());
    ASSERT_TRUE(rx2.recv(recv_buf).has_value());
    send_seq(1);  // 应判 anomaly，不可因 UINT64_MAX + 1 溢出判 gap
    ASSERT_TRUE(rx2.recv(recv_buf).has_value());
    EXPECT_EQ(rx2.stats().rx_anomalies, 2U);

    // seq == 0 必须被拒绝
    send_seq(0);
    const auto bad_zero = rx2.recv(recv_buf);
    ASSERT_FALSE(bad_zero.has_value());
    EXPECT_EQ(bad_zero.error().code, link::ErrorCode::Protocol);
}

} // namespace
