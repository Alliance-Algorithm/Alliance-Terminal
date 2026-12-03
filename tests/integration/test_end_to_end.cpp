#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <gtest/gtest.h>

#include "record/reader.hpp"
#include "test_support.hpp"

namespace {

namespace record = teleop::record;

const char* g_node_bin = nullptr;
const char* g_teleop_bin = nullptr;
const char* g_referee_bin = nullptr;

std::optional<std::int64_t> metric(std::string_view line, std::string_view key) {
    const std::string needle = std::string{key} + "=";
    const auto position = line.find(needle);
    if (position == std::string_view::npos) {
        return std::nullopt;
    }
    const auto begin = position + needle.size();
    const auto end = line.find_first_of(" \n", begin);
    const std::string text{line.substr(begin, end == std::string_view::npos ? end : end - begin)};
    char* parsed_end = nullptr;
    errno = 0;
    const long long value = std::strtoll(text.c_str(), &parsed_end, 10);
    if (errno != 0 || parsed_end == text.c_str() || *parsed_end != '\0') {
        return std::nullopt;
    }
    return value;
}

bool wait_for_file_text(
    const std::filesystem::path& path, std::string_view needle, int timeout_ms) {
    const auto deadline =
        teleop::test::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (teleop::test::now_ns() < deadline) {
        if (teleop::test::read_file(path).find(needle) != std::string::npos) {
            return true;
        }
        teleop::test::wait_ms(10);
    }
    return false;
}

} // namespace

TEST(Integration, EndToEndChain) {
    ASSERT_NE(g_node_bin, nullptr);
    ASSERT_NE(g_teleop_bin, nullptr);
    ASSERT_NE(g_referee_bin, nullptr);

    teleop::test::Broker broker;
    ASSERT_TRUE(broker.start()) << "mosquitto unavailable";
    teleop::test::TempDir temp;

    const auto socket = temp.path() / "control.sock";
    const auto sessions = temp.path() / "sessions";
    const auto referee_log = temp.path() / "referee.log";
    const auto teleop_log = temp.path() / "teleop.log";
    const auto node_log = temp.path() / "node.log";

    teleop::test::Child referee;
    ASSERT_TRUE(
        referee.start(g_referee_bin, {"--broker", broker.uri(), "--duration", "5"}, referee_log));
    ASSERT_TRUE(wait_for_file_text(referee_log, "connected broker=", 5000));

    teleop::test::Child teleop;
    ASSERT_TRUE(
        teleop.start(g_teleop_bin, {"--socket", socket.string(), "--duration", "5"}, teleop_log));
    const auto socket_deadline =
        teleop::test::now_ns() + static_cast<std::int64_t>(5000) * 1'000'000;
    while (teleop::test::now_ns() < socket_deadline && !std::filesystem::exists(socket)) {
        teleop::test::wait_ms(10);
    }
    ASSERT_TRUE(std::filesystem::exists(socket));

    teleop::test::Child node;
    ASSERT_TRUE(node.start(
        g_node_bin,
        {"--socket", socket.string(), "--broker", broker.uri(), "--session-root", sessions.string(),
         "--record-mode", "auto", "--client-id", "1", "--duration", "3"},
        node_log));

    int node_status = 0;
    ASSERT_TRUE(node.wait(10000, node_status));
    ASSERT_TRUE(WIFEXITED(node_status));
    EXPECT_EQ(WEXITSTATUS(node_status), 0) << teleop::test::read_file(node_log);

    int status = 0;
    ASSERT_TRUE(teleop.wait(8000, status));
    ASSERT_TRUE(referee.wait(8000, status));

    const auto referee_text = teleop::test::read_file(referee_log);
    const auto teleop_text = teleop::test::read_file(teleop_log);
    const auto up_rx = metric(referee_text, "up_rx");
    const auto up_bad = metric(referee_text, "up_bad");
    const auto down_rx = metric(teleop_text, "down_rx");
    ASSERT_TRUE(up_rx.has_value());
    ASSERT_TRUE(up_bad.has_value());
    ASSERT_TRUE(down_rx.has_value());
    EXPECT_GT(*up_rx, 0) << referee_text;
    EXPECT_EQ(*up_bad, 0) << referee_text;
    EXPECT_GT(*down_rx, 0) << teleop_text;

    std::filesystem::path session;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(sessions, ec)) {
        if (entry.is_directory()) {
            session = entry.path();
            break;
        }
    }
    ASSERT_FALSE(session.empty());
    EXPECT_TRUE(std::filesystem::exists(session / "mqtt_up.pb.zst"));
    EXPECT_TRUE(std::filesystem::exists(session / "mqtt_down.pb.zst"));

    auto up = record::read_records((session / "mqtt_up.pb.zst").string());
    ASSERT_TRUE(up.has_value());
    EXPECT_FALSE(up->records.empty());
    auto down = record::read_records((session / "mqtt_down.pb.zst").string());
    ASSERT_TRUE(down.has_value());
    EXPECT_FALSE(down->records.empty());

    const auto manifest = teleop::test::read_file(session / "manifest.json");
    EXPECT_NE(manifest.find("\"state\": \"finalized\""), std::string::npos);
    EXPECT_NE(manifest.find("\"up_records\""), std::string::npos);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <teleop-node> <teleop-sim> <referee-sim>\n", argv[0]);
        return 2;
    }
    g_node_bin = argv[1];
    g_teleop_bin = argv[2];
    g_referee_bin = argv[3];
    return RUN_ALL_TESTS();
}
