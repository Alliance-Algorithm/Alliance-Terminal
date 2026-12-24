#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>

#include <gtest/gtest.h>
#include <unistd.h>

#include "ipc/ipc_client.hpp"
#include "terminal_ipc/control_link.hpp"
#include "terminal_ipc/seqpacket.hpp"
#include "terminal_ipc/session.hpp"

namespace {

namespace ipc = terminal::ipc;
namespace link = terminal::link;

std::int64_t g_now_ns = 1'000'000'000;
std::int64_t fake_now() noexcept { return g_now_ns; }

struct FakeBridge {
    std::string path;
    link::Listener listener;
    std::optional<link::Session> session;
    std::uint32_t ack_version{link::kControlProtoVersion};

    explicit FakeBridge(std::string socket_path)
        : path{std::move(socket_path)} {
        ::unlink(path.c_str());
        auto addr = link::UnixAddress::path(path);
        if (!addr) {
            ADD_FAILURE() << "bad socket path";
            return;
        }
        auto opened = link::Listener::open(*addr, 2);
        if (!opened) {
            ADD_FAILURE() << "listener open failed";
            return;
        }
        listener = std::move(*opened);
    }

    ~FakeBridge() {
        if (session) {
            session->close();
        }
        listener.close();
        ::unlink(path.c_str());
    }

    bool accept_and_handshake() {
        auto sock = listener.accept();
        if (!sock) {
            return false;
        }
        link::SessionOptions opts{link::Role::Acceptor, 0, 512, &fake_now};
        session.emplace(std::move(*sock), opts);
        session->begin_handshake();

        std::array<std::byte, 512> rx{};
        auto frame = session->recv(rx);
        if (!frame || frame->header.msg_type != link::kMsgHello) {
            return false;
        }
        auto hello = link::decode_hello(frame->body);
        if (!hello || hello->proto_version != link::kControlProtoVersion) {
            return false;
        }

        link::HelloAck ack{
            ack_version, link::kCapUpData | link::kCapDownData | link::kCapHealth, "2027-V1.0.0"};
        std::array<std::byte, 128> body{};
        std::array<std::byte, 256> tx{};
        auto blen = link::encode_hello_ack(ack, body);
        if (!blen) {
            return false;
        }
        auto flen = session->prepare(link::kMsgHelloAck, {body.data(), *blen}, tx);
        if (!flen || !session->send_prepared({tx.data(), *flen})) {
            return false;
        }
        session->activate();
        return true;
    }

    void send_health(std::uint32_t state = 0b111U, std::uint32_t load_pct = 12U) {
        ASSERT_TRUE(session.has_value());
        link::Health health{state, load_pct};
        std::array<std::byte, 64> body{};
        std::array<std::byte, 128> tx{};
        auto blen = link::encode_health(health, body);
        ASSERT_TRUE(blen.has_value());
        auto flen = session->prepare(link::kMsgHealth, {body.data(), *blen}, tx);
        ASSERT_TRUE(flen.has_value());
        ASSERT_TRUE(session->send_prepared({tx.data(), *flen}).has_value());
    }

    bool recv_down(std::vector<std::byte>& out_payload) {
        if (!session) {
            return false;
        }
        std::array<std::byte, link::kHeaderBytes + link::kControlMaxBodyBytes> rx{};
        auto frame = session->recv(rx);
        if (!frame || frame->header.msg_type != link::kMsgDownData) {
            return false;
        }
        auto down = link::decode_down_data(frame->body);
        if (!down || down->channel != link::kChannelCustomByteBlock) {
            return false;
        }
        out_payload.assign(down->payload.begin(), down->payload.end());
        return true;
    }

    void send_up(std::span<const std::byte> payload) {
        ASSERT_TRUE(session.has_value());
        link::UpData up{link::kChannelCustomControl, g_now_ns, payload};
        std::array<std::byte, 256> body{};
        std::array<std::byte, 320> tx{};
        auto blen = link::encode_up_data(up, body);
        ASSERT_TRUE(blen.has_value());
        auto flen = session->prepare(link::kMsgUpData, {body.data(), *blen}, tx);
        ASSERT_TRUE(flen.has_value());
        ASSERT_TRUE(session->send_prepared({tx.data(), *flen}).has_value());
    }
};

TEST(IpClient, HandshakeUpDownHealthAndHotReconfigure) {
    g_now_ns = 1'000'000'000;
    const auto dir = std::filesystem::temp_directory_path()
                   / ("terminal-ipc-test-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    struct Guard {
        std::filesystem::path p;
        ~Guard() {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } guard{dir};
    const std::string sock1 = (dir / "bridge1.sock").string();
    const std::string sock2 = (dir / "bridge2.sock").string();

    FakeBridge b1{sock1};
    FakeBridge b2{sock2};

    ipc::Config cfg{};
    cfg.socket_path = sock1;
    cfg.now_ns = &fake_now;
    cfg.backoff_jitter_permille = 0;
    cfg.health_timeout_ns = 1'000'000'000;
    ipc::IpClient client{cfg};

    client.poll(g_now_ns);
    ASSERT_EQ(client.state(), ipc::IpClient::State::Handshaking);
    ASSERT_TRUE(b1.accept_and_handshake());

    client.poll(g_now_ns);
    ASSERT_EQ(client.state(), ipc::IpClient::State::Active);

    // Health 与超时检测
    b1.send_health(0b111U, 25U);
    client.poll(g_now_ns);
    EXPECT_TRUE(client.rmcs_alive());
    EXPECT_EQ(client.stats().last_health_load_pct, 25U);

    // 最大合法载荷（kMaxPayloadBytes = 480 B）下行编码与发送必须成功；超限（481 B）应拒绝
    std::vector<std::byte> max_down(ipc::kMaxPayloadBytes, std::byte{0x5A});
    std::vector<std::byte> too_big(ipc::kMaxPayloadBytes + 1, std::byte{0x5A});
    EXPECT_FALSE(client.queue_down(too_big, g_now_ns));
    EXPECT_TRUE(client.queue_down(max_down, g_now_ns));
    client.poll(g_now_ns);
    std::vector<std::byte> received_down;
    ASSERT_TRUE(b1.recv_down(received_down));
    EXPECT_EQ(received_down, max_down);

    g_now_ns += 1'500'000'000;
    client.poll(g_now_ns);
    EXPECT_FALSE(client.rmcs_alive());
    EXPECT_EQ(client.stats().health_timeouts, 1U);

    const std::array<std::byte, 3> p1{std::byte{0x0A}, std::byte{0x01}, std::byte{0x11}};
    b1.send_up(p1);
    client.poll(g_now_ns);
    ipc::UpFrame taken{};
    ASSERT_TRUE(client.try_take_up(taken));
    EXPECT_EQ(taken.size, 3U);
    EXPECT_EQ(taken.payload[2], std::byte{0x11});

    // 热切换至第二个 control.sock
    g_now_ns += 10'000'000;
    ASSERT_TRUE(client.reconfigure(sock2, g_now_ns).has_value());
    EXPECT_EQ(client.state(), ipc::IpClient::State::Disconnected);
    EXPECT_EQ(client.socket_path(), sock2);

    client.poll(g_now_ns);
    ASSERT_EQ(client.state(), ipc::IpClient::State::Handshaking);
    ASSERT_TRUE(b2.accept_and_handshake());
    client.poll(g_now_ns);
    ASSERT_EQ(client.state(), ipc::IpClient::State::Active);

    const std::array<std::byte, 3> p2{std::byte{0x0A}, std::byte{0x01}, std::byte{0x22}};
    b2.send_up(p2);
    client.poll(g_now_ns);
    ASSERT_TRUE(client.try_take_up(taken));
    EXPECT_EQ(taken.payload[2], std::byte{0x22});

    // 非法路径不破坏当前连接
    EXPECT_FALSE(client.reconfigure("", g_now_ns).has_value());
    EXPECT_EQ(client.state(), ipc::IpClient::State::Active);
    EXPECT_EQ(client.socket_path(), sock2);

    // 协议版本不匹配进入 Fatal，且 next_wakeup_ns() 不忙等（> now）
    const std::string sock_bad = (dir / "bad.sock").string();
    FakeBridge bad{sock_bad};
    bad.ack_version = 1;
    ASSERT_TRUE(client.reconfigure(sock_bad, g_now_ns).has_value());
    client.poll(g_now_ns);
    ASSERT_TRUE(bad.accept_and_handshake());
    client.poll(g_now_ns);
    EXPECT_EQ(client.state(), ipc::IpClient::State::Fatal);
    EXPECT_GT(client.next_wakeup_ns(), g_now_ns);
}

} // namespace
