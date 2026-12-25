#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include "core/clock.hpp"
#include "integration/test_support.hpp"
#include "ui/video/hevc_decoder.hpp"
#include "ui/video/video_client.hpp"
#include "uilink/ui_client.hpp"

namespace {

namespace core = terminal::core;
namespace test = terminal::test;
namespace ui = terminal::ui;
namespace uivideo = terminal::ui::video;

std::string g_node_bin;
std::string g_video_sim_bin;
std::string g_record_dump_bin;

int free_udp_port() {
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return 0;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return 0;
    }
    socklen_t len = sizeof(addr);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        ::close(fd);
        return 0;
    }
    ::close(fd);
    return static_cast<int>(ntohs(addr.sin_port));
}

std::vector<std::pair<std::string, std::string>> isolated_env(const std::filesystem::path& root) {
    return {
        {"HOME", root.string()},
        {"XDG_CONFIG_HOME", (root / "config").string()},
        {"XDG_STATE_HOME", (root / "state").string()},
        {"XDG_DATA_HOME", (root / "data").string()},
    };
}

template <typename Pred>
bool poll_ui_until(ui::UiClient& client, Pred&& pred, int timeout_ms) {
    const auto deadline = test::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (test::now_ns() < deadline) {
        client.poll(core::now_ns());
        if (pred()) {
            return true;
        }
        test::wait_ms(15);
    }
    return false;
}

template <typename Pred>
bool wait_until(Pred&& pred, int timeout_ms) {
    const auto deadline = test::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (test::now_ns() < deadline) {
        if (pred()) {
            return true;
        }
        test::wait_ms(15);
    }
    return false;
}

int run_record_dump(
    const std::string& session_dir, bool require_video, const std::filesystem::path& log_path) {
    test::Child dump;
    std::vector<std::string> args{session_dir, "--verify"};
    if (require_video) {
        args.push_back("--require-video");
    }
    if (!dump.start(g_record_dump_bin, args, log_path)) {
        return -1;
    }
    int status = 0;
    if (!dump.wait(8000, status)) {
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

TEST(VideoRecordIntegration, LiveStreamReconnectHotPortRebindAndRecord) {
    const int port1 = free_udp_port();
    int port2 = free_udp_port();
    while (port2 == port1) {
        port2 = free_udp_port();
    }
    ASSERT_GT(port1, 0);
    ASSERT_GT(port2, 0);

    test::TempDir dir;
    const auto ui_sock = dir.path() / "ui.sock";
    const auto video_sock = dir.path() / "video.sock";
    const auto cfg_file = dir.path() / "node.toml";
    const auto session_root = dir.path() / "sessions";
    const auto env = isolated_env(dir.path());

    {
        std::ofstream out{cfg_file};
        out << "[ipc]\n"
            << "socket_path = \"" << (dir.path() / "missing_rmcs.sock").string() << "\"\n"
            << "[mqtt]\n"
            << "broker = \"tcp://127.0.0.1:1\"\n"
            << "client_id = \"1\"\n"
            << "[video]\n"
            << "udp_port = " << port1 << "\n"
            << "socket_path = \"" << video_sock.string() << "\"\n"
            << "[record]\n"
            << "mode = \"auto\"\n"
            << "session_root = \"" << session_root.string() << "\"\n"
            << "flush_interval_ms = 50\n"
            << "[ui]\n"
            << "socket_path = \"" << ui_sock.string() << "\"\n"
            << "health_hz = 5\n";
    }

    test::Child node;
    ASSERT_TRUE(
        node.start(g_node_bin, {"--config", cfg_file.string()}, dir.path() / "node.log", env));
    ASSERT_TRUE(test::wait_for_file(ui_sock, 4000)) << test::read_file(dir.path() / "node.log");
    ASSERT_TRUE(test::wait_for_file(video_sock, 4000)) << test::read_file(dir.path() / "node.log");

    // 启动 video-sim（含 16 位帧号回绕、分片乱序与剥离后续参数集）。
    test::Child sim1;
    ASSERT_TRUE(sim1.start(
        g_video_sim_bin,
        {"--host", "127.0.0.1", "--port", std::to_string(port1), "--width", "640", "--height",
         "360", "--fps", "30", "--keyint", "15", "--cache-frames", "30", "--initial-frame-id",
         "65520", "--reorder-rate", "0.15", "--strip-param-sets-after-first"},
        dir.path() / "sim1.log"));

    ui::UiClientConfig ucfg{};
    ucfg.socket_path = ui_sock.string();
    ui::UiClient ui_client{ucfg};
    ASSERT_TRUE(poll_ui_until(
        ui_client, [&]() { return ui_client.state() == ui::UiClient::State::Active; }, 4000));

    // 启动后台录制。
    auto start_corr = ui_client.start_record();
    ASSERT_TRUE(start_corr.has_value());
    ASSERT_TRUE(poll_ui_until(
        ui_client,
        [&]() {
            return ui_client.has_record() && ui_client.record().active()
                && !ui_client.record().session_dir().empty();
        },
        4000));
    const std::string session_dir = ui_client.record().session_dir();

    // 1. 前端客户端 #1 连接 video.sock 并解码验证出画。
    std::atomic<int> decoded_c1{0};
    {
        uivideo::VideoClientConfig vcfg{};
        vcfg.socket_path = video_sock.string();
        uivideo::DecoderConfig dcfg{};
        dcfg.prefer_vaapi = false;
        uivideo::AsyncVideoPipeline pipe1{vcfg, dcfg, [&](uivideo::DecodedFrame&& frame) {
                                              if (frame.width == 640 && frame.height == 360) {
                                                  ++decoded_c1;
                                              }
                                          }};
        pipe1.start();
        ASSERT_TRUE(wait_until([&]() { return decoded_c1.load() >= 10; }, 6000))
            << test::read_file(dir.path() / "node.log") << "\n"
            << test::read_file(dir.path() / "sim1.log");
        // pipe1 析构模拟前端强杀断连。
    }

    // 确认前端断开期间后台录制完全不中断且视频健康度非零。
    ASSERT_TRUE(poll_ui_until(
        ui_client,
        [&]() {
            return ui_client.has_health() && ui_client.health().video_fps_x10() > 0
                && ui_client.record().active() && ui_client.record().session_dir() == session_dir;
        },
        4000));

    // 2. 前端客户端 #2 重连（此时 sim1 已剥离参数集，验证后端 ParamSetCache
    // 自动补发使前端秒出画）。
    std::atomic<int> decoded_c2{0};
    uivideo::VideoClientConfig vcfg2{};
    vcfg2.socket_path = video_sock.string();
    uivideo::DecoderConfig dcfg2{};
    dcfg2.prefer_vaapi = false;
    uivideo::AsyncVideoPipeline pipe2{vcfg2, dcfg2, [&](uivideo::DecodedFrame&& frame) {
                                          if (frame.width == 640 && frame.height == 360) {
                                              ++decoded_c2;
                                          }
                                      }};
    pipe2.start();
    ASSERT_TRUE(wait_until([&]() { return decoded_c2.load() >= 10; }, 6000));

    // 3. 运行期热改 video_udp_port 到 port2，切换 sim 到 port2，验证不断录且继续出画。
    sim1.stop();
    ui::ConfigPatch patch{};
    patch.video_udp_port = static_cast<std::uint32_t>(port2);
    auto upd_corr = ui_client.update_config(patch);
    ASSERT_TRUE(upd_corr.has_value());
    ASSERT_TRUE(poll_ui_until(
        ui_client,
        [&]() {
            return ui_client.config_state().video_udp_port == static_cast<std::uint32_t>(port2);
        },
        4000));

    test::Child sim2;
    ASSERT_TRUE(sim2.start(
        g_video_sim_bin,
        {"--host", "127.0.0.1", "--port", std::to_string(port2), "--width", "640", "--height",
         "360", "--fps", "30", "--keyint", "15", "--cache-frames", "30"},
        dir.path() / "sim2.log"));

    const int before_port2 = decoded_c2.load();
    ASSERT_TRUE(wait_until([&]() { return decoded_c2.load() >= before_port2 + 10; }, 6000));
    EXPECT_TRUE(ui_client.record().active());
    EXPECT_EQ(ui_client.record().session_dir(), session_dir);

    pipe2.stop();
    sim2.stop();

    // 停止录制并验证落盘产物。
    ASSERT_TRUE(ui_client.stop_record().has_value());
    ASSERT_TRUE(poll_ui_until(
        ui_client, [&]() { return ui_client.has_record() && !ui_client.record().active(); }, 4000));

    node.stop();

    const int dump_rc = run_record_dump(session_dir, true, dir.path() / "dump1.log");
    EXPECT_EQ(dump_rc, 0) << test::read_file(dir.path() / "dump1.log");
}

TEST(VideoRecordIntegration, SigkillResilienceAndLowDiskStop) {
    const int port = free_udp_port();
    ASSERT_GT(port, 0);

    test::TempDir dir;
    const auto ui_sock = dir.path() / "ui.sock";
    const auto video_sock = dir.path() / "video.sock";
    const auto session_root = dir.path() / "sessions";
    const auto env = isolated_env(dir.path());

    // 场景 A：SIGKILL 强杀 terminal-node 后，已落盘的 video.mkv 与 .pb.zst 仍可读。
    test::Child node;
    ASSERT_TRUE(node.start(
        g_node_bin,
        {"--socket", (dir.path() / "none.sock").string(), "--ui-socket", ui_sock.string(),
         "--video-socket", video_sock.string(), "--video-port", std::to_string(port), "--broker",
         "tcp://127.0.0.1:1", "--session-root", session_root.string(), "--record-mode", "auto"},
        dir.path() / "node_kill.log", env));
    ASSERT_TRUE(test::wait_for_file(ui_sock, 4000));

    test::Child sim;
    ASSERT_TRUE(sim.start(
        g_video_sim_bin,
        {"--host", "127.0.0.1", "--port", std::to_string(port), "--width", "640", "--height", "360",
         "--fps", "30", "--keyint", "15", "--cache-frames", "30"},
        dir.path() / "sim_kill.log"));

    ui::UiClientConfig ucfg{};
    ucfg.socket_path = ui_sock.string();
    ui::UiClient ui_client{ucfg};
    ASSERT_TRUE(poll_ui_until(
        ui_client, [&]() { return ui_client.state() == ui::UiClient::State::Active; }, 4000));
    ASSERT_TRUE(ui_client.start_record().has_value());
    ASSERT_TRUE(poll_ui_until(
        ui_client,
        [&]() {
            return ui_client.has_record() && ui_client.record().active()
                && !ui_client.record().session_dir().empty();
        },
        4000));
    const std::string session_dir = ui_client.record().session_dir();

    // 等 video.mkv 真正落盘并刷出至少一个 Cluster（> 0 字节且超过 1.2s）。
    ASSERT_TRUE(wait_until(
        [&]() {
            std::error_code ec;
            const auto mkv = std::filesystem::path{session_dir} / "video.mkv";
            return std::filesystem::exists(mkv, ec) && std::filesystem::file_size(mkv, ec) > 4096;
        },
        6000));
    test::wait_ms(800);

    // 直接 SIGKILL 强杀 terminal-node，不走任何析构/封盘！
    ASSERT_GT(node.pid(), 0);
    ASSERT_EQ(::kill(node.pid(), SIGKILL), 0);
    int status = 0;
    ASSERT_TRUE(node.wait(4000, status));
    EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);

    sim.stop();
    ui_client.close();

    const int dump_rc = run_record_dump(session_dir, true, dir.path() / "dump_kill.log");
    EXPECT_EQ(dump_rc, 0) << test::read_file(dir.path() / "dump_kill.log");

    // 场景 B：超高磁盘红线阈值触发低磁盘预警与安全拒绝开录（DiskFull）。
    const auto ui_sock2 = dir.path() / "ui2.sock";
    const auto video_sock2 = dir.path() / "video2.sock";
    const int port2 = free_udp_port();
    ASSERT_GT(port2, 0);

    test::Child node2;
    ASSERT_TRUE(node2.start(
        g_node_bin,
        {"--socket", (dir.path() / "none2.sock").string(), "--ui-socket", ui_sock2.string(),
         "--video-socket", video_sock2.string(), "--video-port", std::to_string(port2), "--broker",
         "tcp://127.0.0.1:1", "--session-root", session_root.string(), "--record-mode", "auto",
         "--disk-warn-mib", "9999999", "--disk-stop-mib", "9999998"},
        dir.path() / "node_disk.log", env));
    ASSERT_TRUE(test::wait_for_file(ui_sock2, 4000))
        << test::read_file(dir.path() / "node_disk.log");

    ui::UiClientConfig ucfg2{};
    ucfg2.socket_path = ui_sock2.string();
    ui::UiClient ui_client2{ucfg2};
    ASSERT_TRUE(poll_ui_until(
        ui_client2, [&]() { return ui_client2.state() == ui::UiClient::State::Active; }, 4000));
    ASSERT_TRUE(ui_client2.start_record().has_value());
    ASSERT_TRUE(poll_ui_until(
        ui_client2,
        [&]() {
            return ui_client2.has_record() && !ui_client2.record().active()
                && ui_client2.record().error() == 3U && ui_client2.record().disk_warning();
        },
        4000))
        << test::read_file(dir.path() / "node_disk.log");

    node2.stop();
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <terminal-node> <video-sim> <record-dump>\n", argv[0]);
        return 2;
    }
    g_node_bin = argv[1];
    g_video_sim_bin = argv[2];
    g_record_dump_bin = argv[3];
    return RUN_ALL_TESTS();
}
