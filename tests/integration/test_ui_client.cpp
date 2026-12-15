#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "core/clock.hpp"
#include "test_support.hpp"
#include "uilink/ui_client.hpp"

namespace {

namespace core = teleop::core;
namespace ui = teleop::ui;

const char* g_node_bin = nullptr;
const char* g_referee_bin = nullptr;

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

template <typename Predicate>
bool poll_until(ui::UiClient& client, Predicate predicate, int timeout_ms) {
    const auto deadline =
        teleop::test::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (teleop::test::now_ns() < deadline) {
        client.poll(core::now_ns());
        if (predicate()) {
            return true;
        }
        teleop::test::wait_ms(5);
    }
    return false;
}

} // namespace

TEST(Integration, UiClientConnectsAndControlsRecording) {
    ASSERT_NE(g_node_bin, nullptr);
    ASSERT_NE(g_referee_bin, nullptr);

    teleop::test::Broker broker;
    ASSERT_TRUE(broker.start()) << "mosquitto unavailable";
    teleop::test::TempDir temp;

    const auto socket = temp.path() / "control.sock";
    const auto ui_socket = temp.path() / "ui.sock";
    const auto sessions = temp.path() / "sessions";
    const auto referee_log = temp.path() / "referee.log";
    const auto node_log = temp.path() / "node.log";

    teleop::test::Child referee;
    ASSERT_TRUE(
        referee.start(g_referee_bin, {"--broker", broker.uri(), "--duration", "9"}, referee_log));
    ASSERT_TRUE(wait_for_file_text(referee_log, "connected broker=", 5000));

    teleop::test::Child node;
    ASSERT_TRUE(node.start(
        g_node_bin,
        {"--socket", socket.string(), "--broker", broker.uri(), "--ui-socket", ui_socket.string(),
         "--session-root", sessions.string(), "--record-mode", "ui", "--client-id", "1",
         "--duration", "8"},
        node_log));

    ui::UiClientConfig config{};
    config.socket_path = ui_socket.string();
    config.ui_version = "integration-ui-client";
    ui::UiClient client{std::move(config)};

    ASSERT_TRUE(poll_until(
        client, [&] { return client.state() == ui::UiClient::State::Active; }, 5000))
        << teleop::test::read_file(node_log);
    EXPECT_EQ(client.server_info().channels.size(), 32U);
    EXPECT_EQ(client.server_info().protocol_rev, "2027-V1.0.0");
    EXPECT_EQ(client.server_info().client_id, "1");

    ASSERT_TRUE(poll_until(
        client, [&] { return client.has_health() && client.stats().data_frames > 0; }, 5000));
    EXPECT_FALSE(client.health().ipc_connected());

    std::uint64_t acks_before = client.stats().command_acks;
    ASSERT_TRUE(client.start_record().has_value());
    ASSERT_TRUE(
        poll_until(client, [&] { return client.stats().command_acks > acks_before; }, 3000));
    ASSERT_TRUE(client.last_command_ack().has_value());
    EXPECT_EQ(client.last_command_ack()->result, static_cast<std::uint32_t>(ui::CommandResult::Ok));
    ASSERT_TRUE(poll_until(
        client, [&] { return client.record().active() && !client.record().session_dir().empty(); },
        4000));
    const auto session_dir = client.record().session_dir();
    EXPECT_FALSE(session_dir.empty());
    EXPECT_TRUE(std::filesystem::exists(session_dir));

    acks_before = client.stats().command_acks;
    ASSERT_TRUE(client.stop_record().has_value());
    ASSERT_TRUE(
        poll_until(client, [&] { return client.stats().command_acks > acks_before; }, 3000));
    ASSERT_TRUE(client.last_command_ack().has_value());
    EXPECT_EQ(client.last_command_ack()->result, static_cast<std::uint32_t>(ui::CommandResult::Ok));
    ASSERT_TRUE(poll_until(client, [&] { return !client.record().active(); }, 5000));
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <teleop-node> <referee-sim>\n", argv[0]);
        return 2;
    }
    g_node_bin = argv[1];
    g_referee_bin = argv[2];
    return RUN_ALL_TESTS();
}
