#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <poll.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include "core/clock.hpp"
#include "rm_proto/topics.hpp"
#include "teleop_ipc/seqpacket.hpp"
#include "teleop_ipc/session.hpp"
#include "ui_link.pb.h"
#include "uilink/ui_server.hpp"

namespace {

namespace core = teleop::core;
namespace link = teleop::link;
namespace ui = teleop::ui;

void wait_ms(int milliseconds) { (void)::poll(nullptr, 0, milliseconds); }

class TempSocket {
public:
    TempSocket() {
        static int counter = 0;
        path_ = std::filesystem::temp_directory_path()
              / ("teleop-ui-test-" + std::to_string(::getpid()) + "-" + std::to_string(counter++));
        std::filesystem::create_directories(path_);
        socket_ = path_ / "ui.sock";
    }

    ~TempSocket() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    TempSocket(const TempSocket&) = delete;
    TempSocket& operator=(const TempSocket&) = delete;

    [[nodiscard]] std::string socket_path() const { return socket_.string(); }

private:
    std::filesystem::path path_;
    std::filesystem::path socket_;
};

ui::ServerConfig make_config(const TempSocket& temp) {
    ui::ServerConfig config{};
    config.socket_path = temp.socket_path();
    config.protocol_rev = "test-rev";
    config.client_id = "1";
    config.allowed_peer_uid = ::getuid();
    config.health_hz = 1;
    config.record_control = true;
    for (const auto& topic : rm::proto::topics()) {
        config.channels.push_back(ui::ChannelInfo{
            topic.id, std::string{topic.name}, topic.qos, topic.source == rm::proto::Source::Ui,
            topic.direction == rm::proto::Direction::Down});
    }
    return config;
}

class FakeSink final : public ui::CommandSink {
public:
    ui::CommandReply on_publish(
        std::uint32_t channel, std::span<const std::byte> payload, std::int64_t) override {
        publish_channel = channel;
        publish_payload.assign(payload.begin(), payload.end());
        ++publish_calls;
        return ui::reply(publish_result);
    }

    ui::CommandReply on_start_record(std::int64_t) override {
        ++start_calls;
        return ui::reply(start_result);
    }

    ui::CommandReply on_stop_record(std::int64_t) override {
        ++stop_calls;
        return ui::reply(stop_result);
    }

    ui::CommandReply on_set_client_id(std::string_view client_id, std::int64_t) override {
        requested_client_id.assign(client_id.begin(), client_id.end());
        ++set_client_id_calls;
        if (defer_set_client_id) {
            return ui::deferred_reply();
        }
        return ui::reply(set_client_id_result);
    }

    ui::CommandResult publish_result{ui::CommandResult::Ok};
    ui::CommandResult start_result{ui::CommandResult::Ok};
    ui::CommandResult stop_result{ui::CommandResult::Ok};
    ui::CommandResult set_client_id_result{ui::CommandResult::Ok};
    bool defer_set_client_id{false};
    int publish_calls{0};
    int start_calls{0};
    int stop_calls{0};
    int set_client_id_calls{0};
    std::uint32_t publish_channel{0};
    std::vector<std::byte> publish_payload;
    std::string requested_client_id;
};

class UiClient {
public:
    explicit UiClient(const std::string& socket_path) {
        auto address = link::UnixAddress::path(socket_path);
        if (!address) {
            return;
        }
        auto socket = link::Socket::connect(*address);
        if (!socket) {
            return;
        }
        link::SessionOptions options{};
        options.role = link::Role::Connector;
        session_.emplace(std::move(*socket), options);
    }

    [[nodiscard]] bool valid() const { return session_.has_value(); }

    bool send_hello(std::uint32_t version = ui::kProtoVersion) {
        ::teleop::ui::UiHello hello;
        hello.set_proto_version(version);
        hello.set_ui_version("test-ui");
        return send(ui::kMsgHello, hello);
    }

    template <typename Message>
    bool send(std::uint8_t type, const Message& message) {
        const auto size = message.ByteSizeLong();
        if (size > body_.size()
            || !message.SerializeToArray(body_.data(), static_cast<int>(body_.size()))) {
            return false;
        }
        auto prepared = session_->prepare(
            type, std::span<const std::byte>{body_.data(), static_cast<std::size_t>(size)}, frame_);
        if (!prepared) {
            return false;
        }
        return session_->send_prepared(std::span<const std::byte>{frame_.data(), *prepared})
            .has_value();
    }

    [[nodiscard]] bool send_set_client_id(std::uint32_t corr, std::string_view client_id) {
        ::teleop::ui::UiSetClientId request;
        request.set_client_id(std::string{client_id});
        ::teleop::ui::UiCmd command;
        command.set_corr(corr);
        command.set_op(static_cast<std::uint32_t>(ui::CommandOp::SetClientId));
        const auto size = request.ByteSizeLong();
        if (size > body_.size()
            || !request.SerializeToArray(body_.data(), static_cast<int>(body_.size()))) {
            return false;
        }
        command.set_payload(body_.data(), size);
        return send(ui::kMsgCmd, command);
    }

    template <typename Message>
    bool recv(
        ui::UiServer& server, std::uint8_t expected_type, Message& message, int timeout_ms = 1000) {
        const auto deadline = core::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
        while (core::now_ns() < deadline) {
            server.poll(core::now_ns());
            auto frame = session_->recv(rx_);
            if (!frame) {
                if (frame.error().code != link::ErrorCode::WouldBlock) {
                    return false;
                }
                wait_ms(1);
                continue;
            }
            if (frame->header.msg_type != expected_type) {
                continue;
            }
            return message.ParseFromArray(frame->body.data(), static_cast<int>(frame->body.size()));
        }
        return false;
    }

    bool recv_closed(ui::UiServer& server, int timeout_ms = 1000) {
        const auto deadline = core::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
        while (core::now_ns() < deadline) {
            server.poll(core::now_ns());
            auto frame = session_->recv(rx_);
            if (!frame) {
                if (frame.error().code != link::ErrorCode::WouldBlock) {
                    return true;
                }
                wait_ms(1);
                continue;
            }
        }
        return false;
    }

    [[nodiscard]] std::size_t queue_depth(ui::UiServer& server) {
        server.poll(core::now_ns());
        return server.queue_depth();
    }

private:
    std::optional<link::Session> session_;
    std::array<std::byte, link::kMaxBodyBytes> body_{};
    std::array<std::byte, link::kMaxFrameBytes> frame_{};
    std::array<std::byte, link::kMaxFrameBytes> rx_{};
};

TEST(UiServer, HandshakeCapabilitiesAndChannels) {
    TempSocket temp;
    FakeSink sink;
    ui::UiServer server{make_config(temp)};
    ASSERT_TRUE(server.open());
    server.set_command_sink(&sink);

    UiClient client{temp.socket_path()};
    ASSERT_TRUE(client.valid());
    ASSERT_TRUE(client.send_hello());

    ::teleop::ui::UiHelloAck ack;
    ASSERT_TRUE(client.recv(server, ui::kMsgHelloAck, ack));
    EXPECT_EQ(ack.proto_version(), 1U);
    EXPECT_EQ(ack.client_id(), "1");
    EXPECT_EQ(ack.protocol_rev(), "test-rev");
    ASSERT_EQ(ack.channels_size(), 32);
    EXPECT_EQ(ack.capabilities() & ui::kCapData, ui::kCapData);
    EXPECT_EQ(ack.capabilities() & ui::kCapHealth, ui::kCapHealth);
    EXPECT_EQ(ack.capabilities() & ui::kCapRecord, ui::kCapRecord);
    EXPECT_EQ(ack.capabilities() & ui::kCapPublish, ui::kCapPublish);
    EXPECT_EQ(ack.capabilities() & ui::kCapSetClientId, ui::kCapSetClientId);

    const auto* channel3 = ack.mutable_channels(2);
    EXPECT_EQ(channel3->id(), 3U);
    EXPECT_TRUE(channel3->sendable());
    EXPECT_FALSE(channel3->downlink());
    const auto* channel10 = ack.mutable_channels(9);
    EXPECT_EQ(channel10->id(), 10U);
    EXPECT_FALSE(channel10->sendable());
    EXPECT_TRUE(channel10->downlink());
    EXPECT_EQ(server.stats().handshakes, 1U);
}

TEST(UiServer, RejectsSecondUiWhileActive) {
    TempSocket temp;
    FakeSink sink;
    ui::UiServer server{make_config(temp)};
    ASSERT_TRUE(server.open());
    server.set_command_sink(&sink);

    UiClient first{temp.socket_path()};
    ASSERT_TRUE(first.valid());
    ASSERT_TRUE(first.send_hello());
    ::teleop::ui::UiHelloAck ack;
    ASSERT_TRUE(first.recv(server, ui::kMsgHelloAck, ack));

    UiClient second{temp.socket_path()};
    ASSERT_TRUE(second.valid());
    ASSERT_TRUE(second.recv_closed(server));
    EXPECT_GE(server.stats().rejected_connections, 1U);

    ::teleop::ui::UiHealth health;
    health.set_client_id("1");
    health.set_mqtt_connected(true);
    server.set_health(health);
    ::teleop::ui::UiHealth received;
    ASSERT_TRUE(first.recv(server, ui::kMsgHealth, received));
    EXPECT_TRUE(received.mqtt_connected());
}

TEST(UiServer, DataUsesLatestSlotAndCountsDrops) {
    TempSocket temp;
    FakeSink sink;
    ui::UiServer server{make_config(temp)};
    ASSERT_TRUE(server.open());
    server.set_command_sink(&sink);

    UiClient client{temp.socket_path()};
    ASSERT_TRUE(client.valid());
    ASSERT_TRUE(client.send_hello());
    ::teleop::ui::UiHelloAck ack;
    ASSERT_TRUE(client.recv(server, ui::kMsgHelloAck, ack));

    const std::array<std::byte, 2> first_payload{std::byte{0x01}, std::byte{0x02}};
    const std::array<std::byte, 3> second_payload{
        std::byte{0x03}, std::byte{0x04}, std::byte{0x05}};
    server.publish_downlink(10, first_payload, 100);
    server.publish_downlink(10, second_payload, 200);
    EXPECT_EQ(server.queue_depth(), 1U);

    ::teleop::ui::UiData data;
    ASSERT_TRUE(client.recv(server, ui::kMsgData, data));
    EXPECT_EQ(data.channel(), 10U);
    EXPECT_EQ(data.seq(), 1U);
    EXPECT_EQ(data.drops_since_last(), 1U);
    EXPECT_EQ(data.t_recv_ns(), 200);
    ASSERT_EQ(data.payload().size(), second_payload.size());
    EXPECT_EQ(static_cast<unsigned char>(data.payload()[0]), 0x03U);
    EXPECT_EQ(server.queue_depth(), 0U);

    server.publish_downlink(11, first_payload, 300);
    ASSERT_TRUE(client.recv(server, ui::kMsgData, data));
    EXPECT_EQ(data.channel(), 11U);
    EXPECT_EQ(data.seq(), 1U);
    EXPECT_EQ(data.drops_since_last(), 0U);
}

TEST(UiServer, CommandsRouteAndDeferredAck) {
    TempSocket temp;
    FakeSink sink;
    ui::UiServer server{make_config(temp)};
    ASSERT_TRUE(server.open());
    server.set_command_sink(&sink);

    UiClient client{temp.socket_path()};
    ASSERT_TRUE(client.valid());
    ASSERT_TRUE(client.send_hello());
    ::teleop::ui::UiHelloAck ack;
    ASSERT_TRUE(client.recv(server, ui::kMsgHelloAck, ack));

    ::teleop::ui::UiCmd command;
    command.set_corr(42);
    command.set_op(static_cast<std::uint32_t>(ui::CommandOp::Publish));
    command.set_channel(3);
    command.set_payload(std::string{"\x08\x01", 2});
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ::teleop::ui::UiCmdAck cmd_ack;
    ASSERT_TRUE(client.recv(server, ui::kMsgCmdAck, cmd_ack));
    EXPECT_EQ(cmd_ack.corr(), 42U);
    EXPECT_EQ(cmd_ack.result(), 0U);
    EXPECT_EQ(sink.publish_calls, 1);
    EXPECT_EQ(sink.publish_channel, 3U);
    ASSERT_EQ(sink.publish_payload.size(), 2U);

    command.set_corr(43);
    command.set_channel(1);
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ASSERT_TRUE(client.recv(server, ui::kMsgCmdAck, cmd_ack));
    EXPECT_EQ(cmd_ack.corr(), 43U);
    EXPECT_EQ(cmd_ack.result(), static_cast<std::uint32_t>(ui::CommandResult::NotSendable));

    command.set_corr(44);
    command.set_op(static_cast<std::uint32_t>(ui::CommandOp::StartRecord));
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ASSERT_TRUE(client.recv(server, ui::kMsgCmdAck, cmd_ack));
    EXPECT_EQ(cmd_ack.result(), 0U);
    EXPECT_EQ(sink.start_calls, 1);

    command.set_corr(45);
    command.set_op(static_cast<std::uint32_t>(ui::CommandOp::StopRecord));
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ASSERT_TRUE(client.recv(server, ui::kMsgCmdAck, cmd_ack));
    EXPECT_EQ(cmd_ack.result(), 0U);
    EXPECT_EQ(sink.stop_calls, 1);

    sink.defer_set_client_id = true;
    ASSERT_TRUE(client.send_set_client_id(46, "7"));
    EXPECT_FALSE(client.recv(server, ui::kMsgCmdAck, cmd_ack, 100));
    EXPECT_TRUE(server.has_deferred_ack());
    EXPECT_TRUE(server.finish_deferred_ack(ui::CommandResult::Ok));
    ASSERT_TRUE(client.recv(server, ui::kMsgCmdAck, cmd_ack));
    EXPECT_EQ(cmd_ack.corr(), 46U);
    EXPECT_EQ(cmd_ack.result(), 0U);
    EXPECT_EQ(sink.requested_client_id, "7");
}

TEST(UiServer, RecordStateAndHealthAreForwarded) {
    TempSocket temp;
    FakeSink sink;
    ui::UiServer server{make_config(temp)};
    ASSERT_TRUE(server.open());
    server.set_command_sink(&sink);

    UiClient client{temp.socket_path()};
    ASSERT_TRUE(client.valid());
    ASSERT_TRUE(client.send_hello());
    ::teleop::ui::UiHelloAck ack;
    ASSERT_TRUE(client.recv(server, ui::kMsgHelloAck, ack));

    ::teleop::ui::UiRecordState state;
    state.set_active(true);
    state.set_session_dir("/tmp/session");
    state.set_error(2);
    server.set_record_state(state);
    ::teleop::ui::UiRecordState received;
    ASSERT_TRUE(client.recv(server, ui::kMsgRecordState, received));
    EXPECT_TRUE(received.active());
    EXPECT_EQ(received.session_dir(), "/tmp/session");
    EXPECT_EQ(received.error(), 2U);

    ::teleop::ui::UiHealth health;
    health.set_ipc_connected(true);
    health.set_mqtt_connected(true);
    health.set_client_id("9");
    health.set_ipc_reconnects(3);
    health.set_record_queue_depth(4);
    health.set_record_dropped(5);
    health.set_ui_tx_dropped(6);
    server.set_health(health);
    ::teleop::ui::UiHealth health_out;
    ASSERT_TRUE(client.recv(server, ui::kMsgHealth, health_out));
    EXPECT_EQ(health_out.ipc_reconnects(), 3U);
    EXPECT_EQ(health_out.record_queue_depth(), 4U);
    EXPECT_EQ(health_out.record_dropped(), 5U);
    EXPECT_EQ(health_out.ui_tx_dropped(), 6U);
}

TEST(UiServer, RefusesToDeleteRegularFile) {
    TempSocket temp;
    {
        std::ofstream out{temp.socket_path()};
        out << "keep me";
    }
    FakeSink sink;
    ui::UiServer server{make_config(temp)};
    EXPECT_FALSE(server.open());
    std::ifstream in{temp.socket_path()};
    std::string content{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    EXPECT_EQ(content, "keep me");
}

TEST(UiServer, RefusesToStealLiveSocket) {
    TempSocket temp;
    FakeSink sink;
    ui::UiServer first{make_config(temp)};
    ASSERT_TRUE(first.open());

    ui::UiServer second{make_config(temp)};
    EXPECT_FALSE(second.open());
    first.close();
}

TEST(UiServer, VersionMismatchIsRejected) {
    TempSocket temp;
    FakeSink sink;
    ui::UiServer server{make_config(temp)};
    ASSERT_TRUE(server.open());
    server.set_command_sink(&sink);

    UiClient client{temp.socket_path()};
    ASSERT_TRUE(client.valid());
    ASSERT_TRUE(client.send_hello(2));
    ::teleop::ui::UiHelloAck ack;
    ASSERT_TRUE(client.recv(server, ui::kMsgHelloAck, ack));
    EXPECT_EQ(ack.proto_version(), 1U);
    EXPECT_TRUE(client.recv_closed(server));
    EXPECT_EQ(server.stats().handshakes, 0U);
}

} // namespace
