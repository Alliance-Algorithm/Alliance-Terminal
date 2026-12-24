#include <array>
#include <cstddef>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/clock.hpp"
#include "core/config.hpp"
#include "integration/test_support.hpp"
#include "rm/terminal.pb.h"
#include "rm_proto/codec.hpp"
#include "uilink/ui_client.hpp"

namespace {

namespace core = terminal::core;
namespace test = terminal::test;
namespace ui = terminal::ui;

std::string g_node_bin;
std::string g_rmcs_sim_bin;
std::string g_referee_sim_bin;

template <typename Pred>
bool poll_ui_until(ui::UiClient& client, Pred&& pred, int timeout_ms) {
    const auto deadline = test::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (test::now_ns() < deadline) {
        client.poll(core::now_ns());
        if (pred()) {
            return true;
        }
        test::wait_ms(10);
    }
    return false;
}

TEST(UiHotConfig, InvalidRejectedValidHotReconnectsAndPersistsAcrossRestart) {
    if (!test::mosquitto_available()) {
        GTEST_SKIP() << "mosquitto unavailable";
    }
    test::Broker broker1;
    test::Broker broker2;
    ASSERT_TRUE(broker1.start());
    ASSERT_TRUE(broker2.start());

    test::TempDir dir;
    const auto sock1 = dir.path() / "rmcs1.sock";
    const auto sock2 = dir.path() / "rmcs2.sock";
    const auto ui_sock = dir.path() / "ui.sock";
    const auto cfg_file = dir.path() / "node.toml";
    const std::vector<std::pair<std::string, std::string>> env{
        {"HOME", dir.path().string()},
        {"XDG_CONFIG_HOME", (dir.path() / "config").string()},
        {"XDG_STATE_HOME", (dir.path() / "state").string()},
        {"XDG_DATA_HOME", (dir.path() / "data").string()},
    };

    // 写入初始 node.toml
    {
        std::ofstream out{cfg_file};
        out << "[ipc]\n"
            << "socket_path = \"" << sock1.string() << "\"\n"
            << "[mqtt]\n"
            << "broker = \"" << broker1.uri() << "\"\n"
            << "client_id = \"1\"\n"
            << "[video]\n"
            << "udp_port = 3334\n"
            << "socket_path = \"" << (dir.path() / "video.sock").string() << "\"\n"
            << "[record]\n"
            << "mode = \"off\"\n"
            << "session_root = \"" << (dir.path() / "sessions").string() << "\"\n"
            << "[ui]\n"
            << "socket_path = \"" << ui_sock.string() << "\"\n"
            << "health_hz = 5\n";
    }

    test::Child rmcs1;
    test::Child rmcs2;
    ASSERT_TRUE(rmcs1.start(
        g_rmcs_sim_bin, {"--socket", sock1.string(), "--stats-hz", "0"}, dir.path() / "rmcs1.log"));
    ASSERT_TRUE(rmcs2.start(
        g_rmcs_sim_bin, {"--socket", sock2.string(), "--stats-hz", "0"}, dir.path() / "rmcs2.log"));
    ASSERT_TRUE(test::wait_for_file(sock1, 3000));
    ASSERT_TRUE(test::wait_for_file(sock2, 3000));

    test::Child ref1;
    test::Child ref2;
    ASSERT_TRUE(ref1.start(
        g_referee_sim_bin, {"--broker", broker1.uri(), "--stats-hz", "0"},
        dir.path() / "ref1.log"));
    ASSERT_TRUE(ref2.start(
        g_referee_sim_bin, {"--broker", broker2.uri(), "--stats-hz", "0"},
        dir.path() / "ref2.log"));

    test::Child node;
    ASSERT_TRUE(
        node.start(g_node_bin, {"--config", cfg_file.string()}, dir.path() / "node1.log", env));
    ASSERT_TRUE(test::wait_for_file(ui_sock, 3000));

    ui::UiClientConfig ccfg{};
    ccfg.socket_path = ui_sock.string();
    auto client = std::make_unique<ui::UiClient>(ccfg);

    ASSERT_TRUE(poll_ui_until(
        *client,
        [&]() {
            return client->state() == ui::UiClient::State::Active && client->has_health()
                && client->health().mqtt_connected() && client->health().ipc_connected()
                && client->data(10).has_data;
        },
        6000))
        << test::read_file(dir.path() / "node1.log");

    EXPECT_EQ(client->config_state().mqtt_broker, broker1.uri());
    EXPECT_EQ(client->config_state().client_id, "1");
    EXPECT_EQ(client->config_state().video_udp_port, 3334U);
    EXPECT_EQ(client->config_state().ipc_socket_path, sock1.string());

    // 1. 非法配置应被拒绝且不落盘
    const std::string cfg_before = test::read_file(cfg_file);
    ui::ConfigPatch bad_patch{};
    bad_patch.client_id = "bad id!";
    bad_patch.video_udp_port = 0;
    auto bad_corr = client->update_config(bad_patch);
    ASSERT_TRUE(bad_corr.has_value());
    ASSERT_TRUE(poll_ui_until(
        *client,
        [&]() {
            return client->last_command_ack().has_value()
                && client->last_command_ack()->corr == *bad_corr;
        },
        3000));
    EXPECT_EQ(
        client->last_command_ack()->result,
        static_cast<std::uint32_t>(ui::CommandResult::InvalidConfig));
    EXPECT_EQ(client->config_state().client_id, "1");
    EXPECT_EQ(test::read_file(cfg_file), cfg_before);

    // 2. 合法热修改 4 项连接参数 → 原子写盘 + 立即自动重连生效
    ui::ConfigPatch good_patch{};
    good_patch.mqtt_broker = broker2.uri();
    good_patch.client_id = "107";
    good_patch.video_udp_port = 4334;
    good_patch.ipc_socket_path = sock2.string();

    auto ok_corr = client->update_config(good_patch);
    ASSERT_TRUE(ok_corr.has_value());
    ASSERT_TRUE(poll_ui_until(
        *client,
        [&]() {
            return client->last_command_ack().has_value()
                && client->last_command_ack()->corr == *ok_corr;
        },
        3000));
    EXPECT_EQ(
        client->last_command_ack()->result, static_cast<std::uint32_t>(ui::CommandResult::Ok));

    // 停掉旧 broker1 上的 ref1，确保后续收到的下行必然来自新 broker2
    ref1.stop();
    const auto updates_after_stop = client->data(10).updates;

    ASSERT_TRUE(poll_ui_until(
        *client,
        [&]() {
            return client->config_state().mqtt_broker == broker2.uri()
                && client->config_state().client_id == "107"
                && client->config_state().video_udp_port == 4334U
                && client->config_state().ipc_socket_path == sock2.string()
                && client->health().client_id() == "107" && client->health().mqtt_connected()
                && client->health().ipc_connected()
                && client->data(10).updates > updates_after_stop;
        },
        6000))
        << test::read_file(dir.path() / "node1.log");

    // 确认在新的 broker2 上 UI 上行指令可用且确实到达 ref2
    rm::terminal::CommonCommand cmd;
    cmd.set_cmd_type(1);
    cmd.set_param(100);
    const auto encoded = rm::proto::encode(cmd);
    const auto* raw = reinterpret_cast<const std::byte*>(encoded.bytes.data());
    auto pub_corr = client->publish(6, {raw, encoded.bytes.size()});
    ASSERT_TRUE(pub_corr.has_value());
    ASSERT_TRUE(poll_ui_until(
        *client,
        [&]() {
            return client->last_command_ack().has_value()
                && client->last_command_ack()->corr == *pub_corr;
        },
        3000));
    EXPECT_EQ(
        client->last_command_ack()->result, static_cast<std::uint32_t>(ui::CommandResult::Ok));

    // 等待 ref2 日志记录到 CommonCommand（证明消息确实落在 broker2）
    const auto deadline = test::now_ns() + 3'000'000'000LL;
    bool ref2_got_cmd = false;
    while (test::now_ns() < deadline) {
        if (test::read_file(dir.path() / "ref2.log").find("rx topic=CommonCommand")
            != std::string::npos) {
            ref2_got_cmd = true;
            break;
        }
        test::wait_ms(20);
    }
    EXPECT_TRUE(ref2_got_cmd) << test::read_file(dir.path() / "ref2.log");

    client->close();
    node.stop();
    EXPECT_FALSE(std::filesystem::exists(ui_sock));

    // 3. 仅加载持久化后的 node.toml 重启 terminal-node，验证配置保持持久化
    test::Child node2;
    ASSERT_TRUE(
        node2.start(g_node_bin, {"--config", cfg_file.string()}, dir.path() / "node2.log", env));
    ASSERT_TRUE(test::wait_for_file(ui_sock, 3000));

    auto client2 = std::make_unique<ui::UiClient>(ccfg);
    ASSERT_TRUE(poll_ui_until(
        *client2, [&]() { return client2->state() == ui::UiClient::State::Active; }, 4000))
        << test::read_file(dir.path() / "node2.log");

    EXPECT_EQ(client2->config_state().mqtt_broker, broker2.uri());
    EXPECT_EQ(client2->config_state().client_id, "107");
    EXPECT_EQ(client2->config_state().video_udp_port, 4334U);
    EXPECT_EQ(client2->config_state().ipc_socket_path, sock2.string());

    client2->close();
    node2.stop();
    rmcs2.stop();
    EXPECT_NE(test::read_file(dir.path() / "rmcs2.log").find("handshake ok"), std::string::npos)
        << test::read_file(dir.path() / "rmcs2.log");
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    if (argc < 4) {
        return 2;
    }
    g_node_bin = argv[1];
    g_rmcs_sim_bin = argv[2];
    g_referee_sim_bin = argv[3];
    return RUN_ALL_TESTS();
}
