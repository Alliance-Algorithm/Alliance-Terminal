#include <array>
#include <cstddef>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>
#include <unistd.h>

#include "core/log.hpp"
#include "rm_proto/topics.hpp"
#include "uilink/ui_client.hpp"
#include "uilink/ui_server.hpp"

namespace {

namespace ui = terminal::ui;

std::int64_t g_now_ns = 1'000'000'000;
std::int64_t fake_now() noexcept { return g_now_ns; }

class FakeSink final : public ui::CommandSink {
public:
    ui::UiServer* server{nullptr};
    ui::ConfigPatch last_patch{};
    int update_calls{0};
    int publish_calls{0};

    ui::CommandReply
        on_publish(std::uint32_t /*channel*/, std::span<const std::byte>, std::int64_t) override {
        ++publish_calls;
        return ui::reply(ui::CommandResult::Ok);
    }

    ui::CommandReply on_start_record(std::int64_t) override {
        return ui::reply(ui::CommandResult::RecordError);
    }

    ui::CommandReply on_stop_record(std::int64_t) override {
        return ui::reply(ui::CommandResult::Ok);
    }

    ui::CommandReply on_update_config(const ui::ConfigPatch& patch, std::int64_t) override {
        ++update_calls;
        last_patch = patch;
        if (server != nullptr) {
            ui::ConfigSnapshot snap = server->config().config_state;
            if (patch.mqtt_broker) {
                snap.mqtt_broker = *patch.mqtt_broker;
            }
            if (patch.client_id) {
                snap.client_id = *patch.client_id;
            }
            if (patch.video_udp_port) {
                snap.video_udp_port = *patch.video_udp_port;
            }
            if (patch.ipc_socket_path) {
                snap.ipc_socket_path = *patch.ipc_socket_path;
            }
            server->set_config_state(snap);
        }
        return ui::reply(ui::CommandResult::Ok);
    }
};

TEST(UiLink, HandshakeDownlinkAndConfigUpdateRoundTrip) {
    (void)terminal::core::init_logging(terminal::core::LogLevel::Warn);
    const auto dir =
        std::filesystem::temp_directory_path() / ("terminal-ui-test-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    const std::string sock = (dir / "ui.sock").string();

    ui::ServerConfig scfg{};
    scfg.socket_path = sock;
    scfg.protocol_rev = "2027-V1.0.0";
    scfg.config_state = {"tcp://127.0.0.1:1883", "1", 3334, "/tmp/old.sock"};
    scfg.now_ns = &fake_now;
    for (const auto& t : rm::proto::topics()) {
        scfg.channels.push_back(ui::ChannelInfo{
            t.id, std::string{t.name}, t.qos, t.source == rm::proto::Source::Ui,
            t.direction == rm::proto::Direction::Down});
    }

    ui::UiServer server{scfg};
    FakeSink sink{};
    sink.server = &server;
    server.set_command_sink(&sink);
    ASSERT_TRUE(server.open());

    ui::UiClientConfig ccfg{};
    ccfg.socket_path = sock;
    ccfg.now_ns = &fake_now;
    ui::UiClient client{ccfg};

    // 握手
    client.poll(g_now_ns);
    server.poll(g_now_ns);
    client.poll(g_now_ns);
    ASSERT_EQ(client.state(), ui::UiClient::State::Active);
    EXPECT_EQ(client.config_state().client_id, "1");
    EXPECT_EQ(client.config_state().video_udp_port, 3334U);

    // 单槽覆盖 + 下行接收
    const std::array<std::byte, 2> d1{std::byte{1}, std::byte{2}};
    const std::array<std::byte, 2> d2{std::byte{3}, std::byte{4}};
    server.publish_downlink(10, d1, g_now_ns);
    server.publish_downlink(10, d2, g_now_ns + 1);
    server.poll(g_now_ns + 2);
    client.poll(g_now_ns + 2);
    EXPECT_TRUE(client.data(10).has_data);
    EXPECT_EQ(client.data(10).drops_since_last, 1U);
    EXPECT_EQ(client.data(10).payload[0], std::byte{3});

    // UpdateConfig 往返
    ui::ConfigPatch patch{};
    patch.mqtt_broker = "tcp://10.0.0.9:3333";
    patch.client_id = "103";
    patch.video_udp_port = 5555;
    patch.ipc_socket_path = "/tmp/new.sock";
    auto corr = client.update_config(patch);
    ASSERT_TRUE(corr.has_value());

    client.poll(g_now_ns + 10);
    server.poll(g_now_ns + 10);
    client.poll(g_now_ns + 10);

    EXPECT_EQ(sink.update_calls, 1);
    ASSERT_TRUE(client.last_command_ack().has_value());
    EXPECT_EQ(client.last_command_ack()->corr, *corr);
    EXPECT_EQ(client.last_command_ack()->result, static_cast<std::uint32_t>(ui::CommandResult::Ok));
    EXPECT_EQ(client.config_state().mqtt_broker, "tcp://10.0.0.9:3333");
    EXPECT_EQ(client.config_state().client_id, "103");
    EXPECT_EQ(client.config_state().video_udp_port, 5555U);
    EXPECT_EQ(client.config_state().ipc_socket_path, "/tmp/new.sock");

    client.close();
    server.close();
    std::filesystem::remove_all(dir);
    terminal::core::shutdown_logging();
}

} // namespace
