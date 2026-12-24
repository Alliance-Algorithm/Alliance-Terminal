#include <string>

#include <gtest/gtest.h>

#include "integration/test_support.hpp"

namespace {

namespace test = terminal::test;

std::string g_node_bin;
std::string g_rmcs_sim_bin;
std::string g_referee_sim_bin;

TEST(EndToEnd, BidirectionalControlAndDownlink) {
    test::Broker broker;
    if (!broker.start()) {
        GTEST_SKIP() << "mosquitto unavailable";
    }

    test::TempDir dir;
    const auto control_sock = dir.path() / "control.sock";
    const auto ui_sock = dir.path() / "ui.sock";
    const auto cfg_file = dir.path() / "node.toml";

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
        dir.path() / "node.log"));

    int status = 0;
    ASSERT_TRUE(node.wait(8000, status));
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
        << test::read_file(dir.path() / "node.log");

    ASSERT_TRUE(rmcs.wait(5000, status));
    ASSERT_TRUE(referee.wait(5000, status));

    const auto rmcs_log = test::read_file(dir.path() / "rmcs.log");
    const auto ref_log = test::read_file(dir.path() / "referee.log");
    EXPECT_NE(rmcs_log.find("SUMMARY rmcs_sim"), std::string::npos) << rmcs_log;
    EXPECT_EQ(rmcs_log.find("handshakes=0 "), std::string::npos) << rmcs_log;
    EXPECT_EQ(rmcs_log.find("down_rx=0 "), std::string::npos) << rmcs_log;
    EXPECT_NE(rmcs_log.find("down_bad=0"), std::string::npos) << rmcs_log;

    EXPECT_NE(ref_log.find("SUMMARY referee_sim"), std::string::npos) << ref_log;
    EXPECT_EQ(ref_log.find("up_rx=0 "), std::string::npos) << ref_log;
    EXPECT_NE(ref_log.find("up_bad=0"), std::string::npos) << ref_log;
    (void)cfg_file;
}

TEST(NoRmcsDegradation, NodeRunsAndUiWorksWithoutRmcsThenRecovers) {
    test::Broker broker;
    if (!broker.start()) {
        GTEST_SKIP() << "mosquitto unavailable";
    }

    test::TempDir dir;
    const auto control_sock = dir.path() / "missing_control.sock";
    const auto ui_sock = dir.path() / "ui.sock";

    test::Child node;
    ASSERT_TRUE(node.start(
        g_node_bin,
        {"--socket", control_sock.string(), "--ui-socket", ui_sock.string(), "--broker",
         broker.uri(), "--client-id", "3", "--record-mode", "off", "--duration", "3"},
        dir.path() / "node.log"));
    ASSERT_TRUE(test::wait_for_file(ui_sock, 3000));

    // 中途拉起 rmcs-sim 验证自动恢复
    test::wait_ms(400);
    test::Child rmcs;
    ASSERT_TRUE(rmcs.start(
        g_rmcs_sim_bin, {"--socket", control_sock.string(), "--duration", "4", "--stats-hz", "0"},
        dir.path() / "rmcs.log"));

    int status = 0;
    ASSERT_TRUE(node.wait(8000, status));
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
        << test::read_file(dir.path() / "node.log");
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
