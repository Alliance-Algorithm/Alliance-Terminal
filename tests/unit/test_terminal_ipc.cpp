#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <unistd.h>

#include "terminal_ipc/control_link.hpp"
#include "terminal_ipc/frame.hpp"
#include "terminal_ipc/seqpacket.hpp"
#include "terminal_ipc/session.hpp"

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

} // namespace
