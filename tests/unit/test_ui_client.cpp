#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <gtest/gtest.h>

#include "core/error.hpp"
#include "teleop_ipc/seqpacket.hpp"
#include "teleop_ipc/session.hpp"
#include "ui_link.pb.h"
#include "uilink/ui_client.hpp"

namespace {

namespace core = teleop::core;
namespace link = teleop::link;
namespace ui = teleop::ui;

class FakeServer {
public:
    explicit FakeServer(link::Socket socket)
        : session_{std::move(socket), options()} {
        session_.begin_handshake();
    }

    template <typename Message>
    bool recv_type(std::uint8_t type, Message& message) {
        auto frame = session_.recv(rx_);
        if (!frame || frame->header.msg_type != type) {
            return false;
        }
        return message.ParseFromArray(frame->body.data(), static_cast<int>(frame->body.size()));
    }

    template <typename Message>
    bool send(std::uint8_t type, const Message& message) {
        const auto size = message.ByteSizeLong();
        if (size > body_.size()
            || (size > 0 && !message.SerializeToArray(body_.data(), static_cast<int>(size)))) {
            return false;
        }
        auto prepared = session_.prepare(
            type, std::span<const std::byte>{body_.data(), static_cast<std::size_t>(size)}, frame_);
        if (!prepared) {
            return false;
        }
        return session_.send_prepared(std::span<const std::byte>{frame_.data(), *prepared})
            .has_value();
    }

    void activate() { session_.activate(); }
    void close() { session_.close(); }

private:
    static link::SessionOptions options() {
        link::SessionOptions out{};
        out.role = link::Role::Acceptor;
        return out;
    }

    link::Session session_;
    std::array<std::byte, link::kMaxBodyBytes> body_{};
    std::array<std::byte, link::kMaxFrameBytes> frame_{};
    std::array<std::byte, link::kMaxFrameBytes> rx_{};
};

void add_channels(::teleop::ui::UiHelloAck& ack) {
    for (std::uint32_t id = 1; id <= ui::kMaxChannelCount; ++id) {
        auto* channel = ack.add_channels();
        channel->set_id(id);
        channel->set_topic("topic_" + std::to_string(id));
        channel->set_qos(0);
        channel->set_sendable(id >= ui::kFirstCommandChannel && id <= ui::kLastCommandChannel);
        channel->set_downlink(id >= ui::kFirstDownlinkChannel && id <= ui::kLastDownlinkChannel);
    }
}

::teleop::ui::UiHelloAck make_hello_ack(std::uint32_t version = ui::kProtoVersion) {
    ::teleop::ui::UiHelloAck ack;
    ack.set_proto_version(version);
    ack.set_capabilities(ui::kCapData | ui::kCapHealth | ui::kCapRecord | ui::kCapPublish);
    ack.set_protocol_rev("2027-V1.0.0");
    ack.set_client_id("1");
    *ack.mutable_record() = teleop::ui::UiRecordState{};
    add_channels(ack);
    return ack;
}

struct Fixture {
    std::optional<link::Socket> client_socket;
    std::unique_ptr<FakeServer> server;
    bool consumed{false};
    std::unique_ptr<ui::UiClient> client;

    Fixture() {
        auto pair = link::Socket::pair();
        if (!pair) {
            return;
        }
        client_socket.emplace(std::move(pair->first));
        server = std::make_unique<FakeServer>(std::move(pair->second));

        ui::UiClientConfig config{};
        config.ui_version = "unit-test";
        config.connect = [this]() -> core::Result<link::Socket> {
            if (consumed || !client_socket.has_value()) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Closed, "no more sockets"));
            }
            consumed = true;
            return std::move(*client_socket);
        };
        client = std::make_unique<ui::UiClient>(std::move(config));
    }

    bool handshake(std::uint32_t version = ui::kProtoVersion) {
        client->poll(0);
        ::teleop::ui::UiHello hello;
        if (!server->recv_type(ui::kMsgHello, hello)
            || hello.proto_version() != ui::kProtoVersion) {
            return false;
        }
        auto ack = make_hello_ack(version);
        if (!server->send(ui::kMsgHelloAck, ack)) {
            return false;
        }
        server->activate();
        client->poll(1);
        return true;
    }
};

TEST(UiClient, HandshakePublishesServerInfo) {
    Fixture fixture;
    ASSERT_TRUE(fixture.client != nullptr);
    ASSERT_TRUE(fixture.handshake());
    EXPECT_EQ(fixture.client->state(), ui::UiClient::State::Active);
    EXPECT_EQ(fixture.client->server_info().protocol_version, ui::kProtoVersion);
    EXPECT_EQ(fixture.client->server_info().protocol_rev, "2027-V1.0.0");
    EXPECT_EQ(fixture.client->server_info().client_id, "1");
    EXPECT_EQ(fixture.client->server_info().channels.size(), 32U);
}

TEST(UiClient, VersionMismatchIsFatal) {
    Fixture fixture;
    ASSERT_TRUE(fixture.client != nullptr);
    ASSERT_TRUE(fixture.handshake(ui::kProtoVersion + 1));
    EXPECT_EQ(fixture.client->state(), ui::UiClient::State::Fatal);
    EXPECT_GE(fixture.client->stats().invalid_messages, 1U);
    fixture.client->poll(1'000'000'000);
    EXPECT_EQ(fixture.client->stats().connect_attempts, 1U);
}

TEST(UiClient, HandshakeTimeoutRetries) {
    Fixture fixture;
    ASSERT_TRUE(fixture.client != nullptr);
    fixture.client->poll(0);
    ::teleop::ui::UiHello hello;
    ASSERT_TRUE(fixture.server->recv_type(ui::kMsgHello, hello));
    fixture.client->poll(1);
    EXPECT_EQ(fixture.client->state(), ui::UiClient::State::Handshaking);
    fixture.client->poll(2'000'000'001);
    EXPECT_EQ(fixture.client->state(), ui::UiClient::State::Disconnected);
    EXPECT_EQ(fixture.client->stats().handshake_timeouts, 1U);
}

TEST(UiClient, DataHealthRecordAndAckAreDispatched) {
    Fixture fixture;
    ASSERT_TRUE(fixture.client != nullptr);
    ASSERT_TRUE(fixture.handshake());

    ::teleop::ui::UiData data;
    data.set_channel(10);
    data.set_seq(1);
    data.set_t_recv_ns(1234);
    data.set_drops_since_last(2);
    data.set_payload("abc");
    ASSERT_TRUE(fixture.server->send(ui::kMsgData, data));

    ::teleop::ui::UiData second;
    second.set_channel(10);
    second.set_seq(3);
    second.set_t_recv_ns(2345);
    second.set_payload("de");
    ASSERT_TRUE(fixture.server->send(ui::kMsgData, second));

    ::teleop::ui::UiHealth health;
    health.set_ipc_connected(true);
    health.set_mqtt_connected(true);
    health.set_dropped_total(7);
    ASSERT_TRUE(fixture.server->send(ui::kMsgHealth, health));

    ::teleop::ui::UiRecordState record;
    record.set_active(true);
    record.set_session_dir("/tmp/session");
    ASSERT_TRUE(fixture.server->send(ui::kMsgRecordState, record));

    ::teleop::ui::UiCmdAck ack;
    ack.set_corr(9);
    ack.set_result(0);
    ASSERT_TRUE(fixture.server->send(ui::kMsgCmdAck, ack));

    fixture.client->poll(2);
    EXPECT_TRUE(fixture.client->data(10).has_data);
    EXPECT_EQ(fixture.client->data(10).seq, 3U);
    EXPECT_EQ(fixture.client->data(10).updates, 2U);
    EXPECT_EQ(fixture.client->data(10).payload_bytes, 2U);
    EXPECT_EQ(fixture.client->stats().data_seq_gaps, 1U);
    EXPECT_TRUE(fixture.client->has_health());
    EXPECT_EQ(fixture.client->health().dropped_total(), 7U);
    EXPECT_TRUE(fixture.client->has_record());
    EXPECT_TRUE(fixture.client->record().active());
    EXPECT_EQ(fixture.client->record().session_dir(), "/tmp/session");
    ASSERT_TRUE(fixture.client->last_command_ack().has_value());
    EXPECT_EQ(fixture.client->last_command_ack()->corr, 9U);
    EXPECT_EQ(fixture.client->last_command_ack()->result, 0U);

    ::teleop::ui::UiData invalid;
    invalid.set_channel(9);
    invalid.set_seq(1);
    ASSERT_TRUE(fixture.server->send(ui::kMsgData, invalid));
    fixture.client->poll(3);
    EXPECT_GE(fixture.client->stats().invalid_messages, 1U);
}

TEST(UiClient, CommandsUseCorrelationAndPayload) {
    Fixture fixture;
    ASSERT_TRUE(fixture.client != nullptr);
    ASSERT_TRUE(fixture.handshake());

    ASSERT_TRUE(fixture.client->start_record().has_value());
    fixture.client->poll(2);
    ::teleop::ui::UiCmd command;
    ASSERT_TRUE(fixture.server->recv_type(ui::kMsgCmd, command));
    EXPECT_EQ(command.corr(), 1U);
    EXPECT_EQ(command.op(), static_cast<std::uint32_t>(ui::CommandOp::StartRecord));
    ::teleop::ui::UiCmdAck ack;
    ack.set_corr(command.corr());
    ack.set_result(0);
    ASSERT_TRUE(fixture.server->send(ui::kMsgCmdAck, ack));
    fixture.client->poll(3);
    ASSERT_TRUE(fixture.client->last_command_ack().has_value());
    EXPECT_EQ(fixture.client->last_command_ack()->corr, 1U);

    ASSERT_TRUE(fixture.client->set_client_id("103").has_value());
    fixture.client->poll(4);
    ASSERT_TRUE(fixture.server->recv_type(ui::kMsgCmd, command));
    EXPECT_EQ(command.corr(), 2U);
    EXPECT_EQ(command.op(), static_cast<std::uint32_t>(ui::CommandOp::SetClientId));
    ::teleop::ui::UiSetClientId request;
    ASSERT_TRUE(request.ParseFromArray(
        command.payload().data(), static_cast<int>(command.payload().size())));
    EXPECT_EQ(request.client_id(), "103");

    std::array<std::byte, 3> payload{std::byte{1}, std::byte{2}, std::byte{3}};
    ASSERT_TRUE(fixture.client->publish(3, payload).has_value());
    fixture.client->poll(5);
    ASSERT_TRUE(fixture.server->recv_type(ui::kMsgCmd, command));
    EXPECT_EQ(command.op(), static_cast<std::uint32_t>(ui::CommandOp::Publish));
    EXPECT_EQ(command.channel(), 3U);
    EXPECT_EQ(command.payload().size(), payload.size());

    EXPECT_FALSE(fixture.client->publish(10, payload).has_value());
}

TEST(UiClient, ConnectFailuresBackOff) {
    ui::UiClientConfig config{};
    config.ui_version = "unit-test";
    config.connect = []() -> core::Result<link::Socket> {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "connect refused", ECONNREFUSED));
    };
    ui::UiClient client{std::move(config)};
    client.poll(0);
    EXPECT_EQ(client.stats().connect_attempts, 1U);
    EXPECT_EQ(client.stats().connect_failures, 1U);
    client.poll(50'000'000);
    EXPECT_EQ(client.stats().connect_attempts, 1U);
    client.poll(100'000'000);
    EXPECT_EQ(client.stats().connect_attempts, 2U);
    EXPECT_EQ(client.state(), ui::UiClient::State::Disconnected);
}

} // namespace
