#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/clock.hpp"
#include "integration/test_support.hpp"
#include "uilink/ui_client.hpp"

namespace {

namespace core = terminal::core;
namespace test = terminal::test;
namespace ui = terminal::ui;

std::string g_node_bin;
std::string g_rmcs_sim_bin;
std::string g_referee_sim_bin;

std::vector<std::pair<std::string, std::string>> isolated_env(const std::filesystem::path& root) {
    return {
        {"HOME", root.string()},
        {"XDG_CONFIG_HOME", (root / "config").string()},
        {"XDG_STATE_HOME", (root / "state").string()},
        {"XDG_DATA_HOME", (root / "data").string()},
    };
}

std::optional<std::uint64_t> parse_metric(std::string_view log, std::string_view key) {
    const std::string needle = std::string{key} + "=";
    const auto pos = log.find(needle);
    if (pos == std::string_view::npos) {
        return std::nullopt;
    }
    const auto start = pos + needle.size();
    auto end = start;
    while (end < log.size() && log[end] >= '0' && log[end] <= '9') {
        ++end;
    }
    if (end == start) {
        return std::nullopt;
    }
    return std::strtoull(std::string{log.substr(start, end - start)}.c_str(), nullptr, 10);
}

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

TEST(EndToEnd, BidirectionalControlAndDownlink) {
    if (!test::mosquitto_available()) {
        GTEST_SKIP() << "mosquitto unavailable";
    }
    test::Broker broker;
    ASSERT_TRUE(broker.start());

    test::TempDir dir;
    const auto control_sock = dir.path() / "control.sock";
    const auto ui_sock = dir.path() / "ui.sock";
    const auto env = isolated_env(dir.path());

    test::Child referee;
    ASSERT_TRUE(referee.start(
        g_referee_sim_bin, {"--broker", broker.uri(), "--duration", "4", "--stats-hz", "0"},
        dir.path() / "referee.log"));

    test::Child rmcs;
    ASSERT_TRUE(rmcs.start(
        g_rmcs_sim_bin, {"--socket", control_sock.string(), "--duration", "4", "--stats-hz", "0"},
        dir.path() / "rmcs.log"));
    ASSERT_TRUE(test::wait_for_file(control_sock, 3000));

    test::Child node;
    ASSERT_TRUE(node.start(
        g_node_bin,
        {"--socket", control_sock.string(), "--ui-socket", ui_sock.string(), "--broker",
         broker.uri(), "--client-id", "1", "--record-mode", "off", "--duration", "3"},
        dir.path() / "node.log", env));

    int node_status = 0;
    ASSERT_TRUE(node.wait(8000, node_status));
    EXPECT_TRUE(WIFEXITED(node_status) && WEXITSTATUS(node_status) == 0)
        << test::read_file(dir.path() / "node.log");

    int rmcs_status = 0;
    int ref_status = 0;
    ASSERT_TRUE(rmcs.wait(5000, rmcs_status));
    EXPECT_TRUE(WIFEXITED(rmcs_status) && WEXITSTATUS(rmcs_status) == 0);
    ASSERT_TRUE(referee.wait(5000, ref_status));
    EXPECT_TRUE(WIFEXITED(ref_status) && WEXITSTATUS(ref_status) == 0);

    const auto rmcs_log = test::read_file(dir.path() / "rmcs.log");
    const auto ref_log = test::read_file(dir.path() / "referee.log");
    EXPECT_NE(rmcs_log.find("SUMMARY rmcs_sim"), std::string::npos) << rmcs_log;
    EXPECT_GE(parse_metric(rmcs_log, "handshakes").value_or(0), 1U) << rmcs_log;
    EXPECT_GT(parse_metric(rmcs_log, "up_tx").value_or(0), 10U) << rmcs_log;
    EXPECT_GT(parse_metric(rmcs_log, "down_rx").value_or(0), 10U) << rmcs_log;
    EXPECT_EQ(parse_metric(rmcs_log, "down_bad").value_or(99), 0U) << rmcs_log;

    EXPECT_NE(ref_log.find("SUMMARY referee_sim"), std::string::npos) << ref_log;
    EXPECT_GT(parse_metric(ref_log, "down_tx").value_or(0), 10U) << ref_log;
    EXPECT_GT(parse_metric(ref_log, "up_rx").value_or(0), 10U) << ref_log;
    EXPECT_EQ(parse_metric(ref_log, "up_bad").value_or(99), 0U) << ref_log;
    EXPECT_EQ(parse_metric(ref_log, "up_unexpected").value_or(99), 0U) << ref_log;
}

TEST(NoRmcsDegradation, NodeRunsAndUiWorksWithoutRmcsThenRecovers) {
    if (!test::mosquitto_available()) {
        GTEST_SKIP() << "mosquitto unavailable";
    }
    test::Broker broker;
    ASSERT_TRUE(broker.start());

    test::TempDir dir;
    const auto control_sock = dir.path() / "missing_control.sock";
    const auto ui_sock = dir.path() / "ui.sock";
    const auto env = isolated_env(dir.path());

    test::Child node;
    ASSERT_TRUE(node.start(
        g_node_bin,
        {"--socket", control_sock.string(), "--ui-socket", ui_sock.string(), "--broker",
         broker.uri(), "--client-id", "3", "--record-mode", "off", "--duration", "5"},
        dir.path() / "node.log", env));
    ASSERT_TRUE(test::wait_for_file(ui_sock, 3000));

    // 无 RMCS 时 UI 仍可连接并观测到 mqtt_connected=true、ipc_connected=false
    ui::UiClientConfig ccfg{};
    ccfg.socket_path = ui_sock.string();
    auto client = std::make_unique<ui::UiClient>(ccfg);
    ASSERT_TRUE(poll_ui_until(
        *client,
        [&]() {
            return client->state() == ui::UiClient::State::Active && client->has_health()
                && client->health().mqtt_connected() && !client->health().ipc_connected();
        },
        4000))
        << test::read_file(dir.path() / "node.log");

    // 中途拉起 rmcs-sim 验证自动恢复并体现在 UI 健康度中
    test::Child rmcs;
    ASSERT_TRUE(rmcs.start(
        g_rmcs_sim_bin, {"--socket", control_sock.string(), "--duration", "6", "--stats-hz", "0"},
        dir.path() / "rmcs.log"));
    ASSERT_TRUE(poll_ui_until(
        *client, [&]() { return client->has_health() && client->health().ipc_connected(); }, 4000))
        << test::read_file(dir.path() / "node.log");

    client->close();
    node.stop();
    rmcs.stop();

    const auto node_log = test::read_file(dir.path() / "node.log");
    EXPECT_NE(node_log.find("active peer_uid="), std::string::npos) << node_log;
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
