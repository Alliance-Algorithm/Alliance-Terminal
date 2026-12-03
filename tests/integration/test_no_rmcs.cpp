#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

#include "record/reader.hpp"
#include "test_support.hpp"

namespace {

const char* g_node_bin = nullptr;
const char* g_teleop_bin = nullptr;

} // namespace

TEST(Integration, StartsWithoutRmcsAndRecovers) {
    ASSERT_NE(g_node_bin, nullptr);
    ASSERT_NE(g_teleop_bin, nullptr);

    teleop::test::Broker broker;
    ASSERT_TRUE(broker.start()) << "mosquitto unavailable";
    teleop::test::TempDir temp;

    const auto socket = temp.path() / "control.sock";
    const auto sessions = temp.path() / "sessions";
    const auto node_log = temp.path() / "node.log";
    const auto teleop_log = temp.path() / "teleop.log";

    teleop::test::Child node;
    ASSERT_TRUE(node.start(
        g_node_bin,
        {"--socket", socket.string(), "--broker", broker.uri(), "--session-root", sessions.string(),
         "--record-mode", "auto", "--client-id", "1", "--duration", "4"},
        node_log));

    // 先让 node 在无 RMCS 状态跑 1 s，再拉起假桥。
    teleop::test::wait_ms(1000);
    EXPECT_FALSE(std::filesystem::exists(socket));
    ASSERT_TRUE(node.pid() > 0);

    teleop::test::Child teleop;
    ASSERT_TRUE(
        teleop.start(g_teleop_bin, {"--socket", socket.string(), "--duration", "3"}, teleop_log));

    int status = 0;
    ASSERT_TRUE(node.wait(10000, status));
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0) << teleop::test::read_file(node_log);
    ASSERT_TRUE(teleop.wait(6000, status));

    std::filesystem::path session;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(sessions, ec)) {
        if (entry.is_directory()) {
            session = entry.path();
            break;
        }
    }
    ASSERT_FALSE(session.empty());

    auto up = teleop::record::read_records((session / "mqtt_up.pb.zst").string());
    ASSERT_TRUE(up.has_value());
    EXPECT_FALSE(up->records.empty());

    const auto node_text = teleop::test::read_file(node_log);
    EXPECT_NE(node_text.find("state=disconnected"), std::string::npos);
    EXPECT_NE(node_text.find("[INFO][UDS] active"), std::string::npos);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <teleop-node> <teleop-sim>\n", argv[0]);
        return 2;
    }
    g_node_bin = argv[1];
    g_teleop_bin = argv[2];
    return RUN_ALL_TESTS();
}
