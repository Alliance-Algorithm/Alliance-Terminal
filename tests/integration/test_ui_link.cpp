#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <poll.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include "core/clock.hpp"
#include "teleop_ipc/seqpacket.hpp"
#include "teleop_ipc/session.hpp"
#include "test_support.hpp"
#include "ui_link.pb.h"
#include "uilink/ui_link.hpp"

namespace {

namespace core = teleop::core;
namespace link = teleop::link;
namespace ui = teleop::ui;

const char* g_node_bin = nullptr;
const char* g_referee_bin = nullptr;

void wait_ms(int milliseconds) { (void)::poll(nullptr, 0, milliseconds); }

bool wait_for_path(const std::filesystem::path& path, int timeout_ms) {
    const auto deadline =
        teleop::test::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (teleop::test::now_ns() < deadline) {
        if (std::filesystem::exists(path)) {
            return true;
        }
        wait_ms(10);
    }
    return false;
}

bool wait_for_file_text(
    const std::filesystem::path& path, std::string_view needle, int timeout_ms) {
    const auto deadline =
        teleop::test::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (teleop::test::now_ns() < deadline) {
        if (teleop::test::read_file(path).find(needle) != std::string::npos) {
            return true;
        }
        wait_ms(10);
    }
    return false;
}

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

    bool hello() {
        ::teleop::ui::UiHello hello;
        hello.set_proto_version(ui::kProtoVersion);
        hello.set_ui_version("integration-ui");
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

    bool send_set_client_id(std::uint32_t corr, std::string_view client_id) {
        ::teleop::ui::UiSetClientId request;
        request.set_client_id(std::string{client_id});
        const auto size = request.ByteSizeLong();
        if (size > body_.size()
            || !request.SerializeToArray(body_.data(), static_cast<int>(body_.size()))) {
            return false;
        }
        ::teleop::ui::UiCmd command;
        command.set_corr(corr);
        command.set_op(static_cast<std::uint32_t>(ui::CommandOp::SetClientId));
        command.set_payload(body_.data(), size);
        return send(ui::kMsgCmd, command);
    }

    bool send_publish(
        std::uint32_t corr, std::uint32_t channel, std::span<const std::byte> payload) {
        ::teleop::ui::UiCmd command;
        command.set_corr(corr);
        command.set_op(static_cast<std::uint32_t>(ui::CommandOp::Publish));
        command.set_channel(channel);
        command.set_payload(payload.data(), payload.size());
        return send(ui::kMsgCmd, command);
    }

    template <typename Message>
    bool recv_type(std::uint8_t type, Message& message, int timeout_ms = 1000) {
        const auto deadline = core::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
        while (core::now_ns() < deadline) {
            auto frame = session_->recv(rx_);
            if (!frame) {
                if (frame.error().code != link::ErrorCode::WouldBlock) {
                    return false;
                }
                wait_ms(2);
                continue;
            }
            if (frame->header.msg_type != type) {
                continue;
            }
            return message.ParseFromArray(frame->body.data(), static_cast<int>(frame->body.size()));
        }
        return false;
    }

    bool recv_ack(std::uint32_t corr, std::uint32_t& result, int timeout_ms = 5000) {
        const auto deadline = core::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
        while (core::now_ns() < deadline) {
            ::teleop::ui::UiCmdAck ack;
            if (!recv_type(ui::kMsgCmdAck, ack, 200)) {
                continue;
            }
            if (ack.corr() == corr) {
                result = ack.result();
                return true;
            }
        }
        return false;
    }

    bool recv_record_state(
        std::function<bool(const ::teleop::ui::UiRecordState&)> predicate, int timeout_ms) {
        const auto deadline = core::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
        while (core::now_ns() < deadline) {
            ::teleop::ui::UiRecordState state;
            if (!recv_type(ui::kMsgRecordState, state, 200)) {
                continue;
            }
            if (predicate(state)) {
                state_ = state;
                return true;
            }
        }
        return false;
    }

    bool recv_health(std::function<bool(const ::teleop::ui::UiHealth&)> predicate, int timeout_ms) {
        const auto deadline = core::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
        while (core::now_ns() < deadline) {
            ::teleop::ui::UiHealth health;
            if (!recv_type(ui::kMsgHealth, health, 200)) {
                continue;
            }
            if (predicate(health)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] const ::teleop::ui::UiRecordState& last_record_state() const { return state_; }

private:
    std::optional<link::Session> session_;
    std::array<std::byte, link::kMaxBodyBytes> body_{};
    std::array<std::byte, link::kMaxFrameBytes> frame_{};
    std::array<std::byte, link::kMaxFrameBytes> rx_{};
    ::teleop::ui::UiRecordState state_{};
};

} // namespace

TEST(Integration, UiLinkRecordAndClientId) {
    ASSERT_NE(g_node_bin, nullptr);
    ASSERT_NE(g_referee_bin, nullptr);

    teleop::test::Broker broker;
    ASSERT_TRUE(broker.start()) << "mosquitto unavailable";
    teleop::test::TempDir temp;

    const auto home = temp.path() / "home";
    const auto ui_socket = temp.path() / "ui.sock";
    const auto sessions = temp.path() / "sessions";
    const auto node_log = temp.path() / "node.log";
    const auto referee_log = temp.path() / "referee.log";
    const auto xdg_state = temp.path() / "xdg-state";
    const auto xdg_config = temp.path() / "xdg-config";
    const auto xdg_data = temp.path() / "xdg-data";
    std::filesystem::create_directories(home);
    std::filesystem::create_directories(xdg_state);
    std::filesystem::create_directories(xdg_config);
    std::filesystem::create_directories(xdg_data);

    teleop::test::Child referee;
    ASSERT_TRUE(
        referee.start(g_referee_bin, {"--broker", broker.uri(), "--duration", "12"}, referee_log));
    ASSERT_TRUE(wait_for_file_text(referee_log, "connected broker=", 5000));

    teleop::test::Child node;
    ASSERT_TRUE(node.start(
        "/usr/bin/env",
        {"HOME=" + home.string(), "XDG_STATE_HOME=" + xdg_state.string(),
         "XDG_CONFIG_HOME=" + xdg_config.string(), "XDG_DATA_HOME=" + xdg_data.string(), g_node_bin,
         "--ui-socket", ui_socket.string(), "--broker", broker.uri(), "--session-root",
         sessions.string(), "--record-mode", "ui", "--client-id", "1", "--duration", "12"},
        node_log));
    ASSERT_TRUE(wait_for_path(ui_socket, 5000)) << teleop::test::read_file(node_log);

    UiClient client{ui_socket.string()};
    ASSERT_TRUE(client.valid());
    ASSERT_TRUE(client.hello());

    ::teleop::ui::UiHelloAck hello_ack;
    ASSERT_TRUE(client.recv_type(ui::kMsgHelloAck, hello_ack, 3000));
    EXPECT_EQ(hello_ack.proto_version(), 1U);
    EXPECT_EQ(hello_ack.client_id(), "1");
    ASSERT_EQ(hello_ack.channels_size(), 32);

    ::teleop::ui::UiData downlink;
    ASSERT_TRUE(client.recv_type(ui::kMsgData, downlink, 5000));
    EXPECT_GE(downlink.channel(), 10U);
    EXPECT_LE(downlink.channel(), 32U);
    EXPECT_GT(downlink.payload().size(), 0U);

    std::uint32_t result = 99;
    ASSERT_TRUE(client.send_set_client_id(20, "bad/id"));
    ASSERT_TRUE(client.recv_ack(20, result));
    EXPECT_EQ(result, static_cast<std::uint32_t>(ui::CommandResult::InvalidClientId));

    ::teleop::ui::UiCmd command;
    command.set_corr(1);
    command.set_op(static_cast<std::uint32_t>(ui::CommandOp::StartRecord));
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ASSERT_TRUE(client.recv_ack(1, result));
    EXPECT_EQ(result, 0U);
    ASSERT_TRUE(client.recv_record_state(
        [](const ::teleop::ui::UiRecordState& state) { return state.active(); }, 5000));

    command.set_corr(10);
    command.set_op(static_cast<std::uint32_t>(ui::CommandOp::StopRecord));
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ASSERT_TRUE(client.recv_ack(10, result));
    EXPECT_EQ(result, 0U);
    ASSERT_TRUE(client.recv_record_state(
        [](const ::teleop::ui::UiRecordState& state) { return !state.active(); }, 5000));

    command.set_corr(11);
    command.set_op(static_cast<std::uint32_t>(ui::CommandOp::StartRecord));
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ASSERT_TRUE(client.recv_ack(11, result));
    EXPECT_EQ(result, 0U);
    ASSERT_TRUE(client.recv_record_state(
        [](const ::teleop::ui::UiRecordState& state) { return state.active(); }, 5000));

    ASSERT_TRUE(client.send_set_client_id(2, "7"));
    ASSERT_TRUE(client.recv_ack(2, result, 8000));
    EXPECT_EQ(result, 0U);
    ASSERT_TRUE(client.recv_health(
        [](const ::teleop::ui::UiHealth& health) {
            return health.client_id() == "7" && health.mqtt_connected();
        },
        10000));

    const std::array<std::byte, 2> payload{std::byte{0x08}, std::byte{0x01}};
    ASSERT_TRUE(client.send_publish(3, 3, payload));
    ASSERT_TRUE(client.recv_ack(3, result));
    EXPECT_EQ(result, 0U);
    ASSERT_TRUE(wait_for_file_text(referee_log, "rx topic=MapClickCmd", 5000))
        << teleop::test::read_file(referee_log);

    const auto client_id_file = xdg_state / "teleop/client_id";
    ASSERT_TRUE(wait_for_path(client_id_file, 5000));
    EXPECT_EQ(teleop::test::read_file(client_id_file), "7\n");

    (void)::kill(node.pid(), SIGTERM);
    int status = 0;
    ASSERT_TRUE(node.wait(10000, status)) << teleop::test::read_file(node_log);
    EXPECT_TRUE(WIFEXITED(status)) << teleop::test::read_file(node_log);
    EXPECT_EQ(WEXITSTATUS(status), 0) << teleop::test::read_file(node_log);
    referee.stop();

    std::filesystem::path session;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(sessions, ec)) {
        if (entry.is_directory()) {
            session = entry.path();
            break;
        }
    }
    ASSERT_FALSE(session.empty());
    const auto manifest = teleop::test::read_file(session / "manifest.json");
    EXPECT_NE(manifest.find("\"state\": \"finalized\""), std::string::npos) << manifest;
}

TEST(Integration, ClientIdPersistenceFailureKeepsOldId) {
    ASSERT_NE(g_node_bin, nullptr);

    teleop::test::Broker broker;
    ASSERT_TRUE(broker.start()) << "mosquitto unavailable";
    teleop::test::TempDir temp;

    const auto home = temp.path() / "home";
    const auto ui_socket = temp.path() / "ui.sock";
    const auto sessions = temp.path() / "sessions";
    const auto node_log = temp.path() / "node.log";
    const auto xdg_state = temp.path() / "xdg-state";
    const auto xdg_config = temp.path() / "xdg-config";
    const auto xdg_data = temp.path() / "xdg-data";
    const auto state_dir = xdg_state / "teleop";
    std::filesystem::create_directories(home);
    std::filesystem::create_directories(state_dir);
    std::filesystem::create_directories(xdg_config);
    std::filesystem::create_directories(xdg_data);
    // client_id.tmp 是目录，make save_persisted_client_id 的 open 失败。
    std::filesystem::create_directory(state_dir / "client_id.tmp");

    teleop::test::Child node;
    ASSERT_TRUE(node.start(
        "/usr/bin/env",
        {"HOME=" + home.string(), "XDG_STATE_HOME=" + xdg_state.string(),
         "XDG_CONFIG_HOME=" + xdg_config.string(), "XDG_DATA_HOME=" + xdg_data.string(), g_node_bin,
         "--ui-socket", ui_socket.string(), "--broker", broker.uri(), "--session-root",
         sessions.string(), "--record-mode", "off", "--client-id", "1", "--duration", "8"},
        node_log));
    ASSERT_TRUE(wait_for_path(ui_socket, 5000)) << teleop::test::read_file(node_log);

    UiClient client{ui_socket.string()};
    ASSERT_TRUE(client.valid());
    ASSERT_TRUE(client.hello());
    ::teleop::ui::UiHelloAck hello_ack;
    ASSERT_TRUE(client.recv_type(ui::kMsgHelloAck, hello_ack, 3000));
    EXPECT_EQ(hello_ack.client_id(), "1");
    EXPECT_EQ(hello_ack.capabilities() & ui::kCapRecord, 0U);

    std::uint32_t result = 99;
    ::teleop::ui::UiCmd command;
    command.set_corr(1);
    command.set_op(static_cast<std::uint32_t>(ui::CommandOp::StartRecord));
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ASSERT_TRUE(client.recv_ack(1, result));
    EXPECT_EQ(result, static_cast<std::uint32_t>(ui::CommandResult::RecordError));

    ASSERT_TRUE(client.send_set_client_id(2, "7"));
    ASSERT_TRUE(client.recv_ack(2, result));
    EXPECT_EQ(result, static_cast<std::uint32_t>(ui::CommandResult::Internal));
    ASSERT_TRUE(client.recv_health(
        [](const ::teleop::ui::UiHealth& health) { return health.client_id() == "1"; }, 3000));

    std::error_code ec;
    EXPECT_FALSE(std::filesystem::exists(state_dir / "client_id", ec));

    (void)::kill(node.pid(), SIGTERM);
    int status = 0;
    ASSERT_TRUE(node.wait(10000, status)) << teleop::test::read_file(node_log);
    EXPECT_TRUE(WIFEXITED(status)) << teleop::test::read_file(node_log);
    EXPECT_EQ(WEXITSTATUS(status), 0) << teleop::test::read_file(node_log);
}

TEST(Integration, ClientIdStopFailureRestoresOriginalStateFile) {
    ASSERT_NE(g_node_bin, nullptr);

    teleop::test::Broker broker;
    ASSERT_TRUE(broker.start()) << "mosquitto unavailable";
    teleop::test::TempDir temp;

    const auto home = temp.path() / "home";
    const auto ui_socket = temp.path() / "ui.sock";
    const auto sessions = temp.path() / "sessions";
    const auto node_log = temp.path() / "node.log";
    const auto xdg_state = temp.path() / "xdg-state";
    const auto xdg_config = temp.path() / "xdg-config";
    const auto xdg_data = temp.path() / "xdg-data";
    const auto state_dir = xdg_state / "teleop";
    std::filesystem::create_directories(home);
    std::filesystem::create_directories(state_dir);
    std::filesystem::create_directories(xdg_config);
    std::filesystem::create_directories(xdg_data);
    {
        std::ofstream state{state_dir / "client_id"};
        state << "2\n";
    }

    teleop::test::Child node;
    ASSERT_TRUE(node.start(
        "/usr/bin/env",
        {"HOME=" + home.string(), "XDG_STATE_HOME=" + xdg_state.string(),
         "XDG_CONFIG_HOME=" + xdg_config.string(), "XDG_DATA_HOME=" + xdg_data.string(), g_node_bin,
         "--ui-socket", ui_socket.string(), "--broker", broker.uri(), "--session-root",
         sessions.string(), "--record-mode", "ui", "--client-id", "1", "--duration", "12"},
        node_log));
    ASSERT_TRUE(wait_for_path(ui_socket, 5000)) << teleop::test::read_file(node_log);

    UiClient client{ui_socket.string()};
    ASSERT_TRUE(client.valid());
    ASSERT_TRUE(client.hello());
    ::teleop::ui::UiHelloAck hello_ack;
    ASSERT_TRUE(client.recv_type(ui::kMsgHelloAck, hello_ack, 3000));
    EXPECT_EQ(hello_ack.client_id(), "1");

    std::uint32_t result = 99;
    ::teleop::ui::UiCmd command;
    command.set_corr(1);
    command.set_op(static_cast<std::uint32_t>(ui::CommandOp::StartRecord));
    ASSERT_TRUE(client.send(ui::kMsgCmd, command));
    ASSERT_TRUE(client.recv_ack(1, result));
    EXPECT_EQ(result, 0U);
    ASSERT_TRUE(client.recv_record_state(
        [](const ::teleop::ui::UiRecordState& state) {
            return state.active() && !state.session_dir().empty();
        },
        5000));
    const std::filesystem::path session = client.last_record_state().session_dir();
    ASSERT_FALSE(session.empty());
    std::error_code remove_ec;
    std::filesystem::remove_all(session / "manifest.json.tmp", remove_ec);
    ASSERT_FALSE(remove_ec);
    ASSERT_TRUE(std::filesystem::create_directory(session / "manifest.json.tmp"));

    ASSERT_TRUE(client.send_set_client_id(2, "7"));
    ASSERT_TRUE(client.recv_ack(2, result, 8000));
    EXPECT_EQ(result, static_cast<std::uint32_t>(ui::CommandResult::RecordError));
    EXPECT_EQ(teleop::test::read_file(state_dir / "client_id"), "2\n");

    (void)::kill(node.pid(), SIGTERM);
    int status = 0;
    ASSERT_TRUE(node.wait(10000, status)) << teleop::test::read_file(node_log);
    EXPECT_TRUE(WIFEXITED(status)) << teleop::test::read_file(node_log);
    EXPECT_EQ(WEXITSTATUS(status), 0) << teleop::test::read_file(node_log);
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
