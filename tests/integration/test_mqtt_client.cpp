#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "core/clock.hpp"
#include "mqtt/mqtt_client.hpp"
#include "test_support.hpp"

namespace {

namespace mqtt = teleop::mqtt;

struct Received {
    std::uint32_t topic_id{0};
    std::vector<std::byte> payload;
    std::int64_t t_recv_ns{0};
};

class RecordingSink final : public mqtt::DownlinkSink {
public:
    void on_mqtt_message(
        std::uint32_t topic_id, std::span<const std::byte> payload,
        std::int64_t t_recv_ns) override {
        std::lock_guard lock{mutex_};
        received_.push_back(Received{topic_id, {payload.begin(), payload.end()}, t_recv_ns});
    }

    [[nodiscard]] std::size_t count() const {
        std::lock_guard lock{mutex_};
        return received_.size();
    }

    [[nodiscard]] Received last() const {
        std::lock_guard lock{mutex_};
        return received_.empty() ? Received{} : received_.back();
    }

private:
    mutable std::mutex mutex_;
    std::vector<Received> received_;
};

bool wait_until_ready(mqtt::MqttClient& client, int timeout_ms) {
    const auto deadline =
        teleop::core::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (teleop::core::now_ns() < deadline) {
        client.poll(teleop::core::now_ns());
        if (client.ready()) {
            return true;
        }
        teleop::test::wait_ms(1);
    }
    return false;
}

bool wait_for_count(RecordingSink& sink, std::size_t expected, int timeout_ms) {
    const auto deadline =
        teleop::core::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (teleop::core::now_ns() < deadline) {
        if (sink.count() >= expected) {
            return true;
        }
        teleop::test::wait_ms(1);
    }
    return false;
}

} // namespace

TEST(MqttClientIntegration, ConnectsSubscribesPublishesAndSwitchesClientId) {
    teleop::test::Broker broker;
    if (!broker.start()) {
        GTEST_SKIP() << "mosquitto not available";
    }

    mqtt::TopicNames names{};
    names[2] = "CustomControl";
    names[10] = "GameStatus";
    names[11] = "GlobalUnitStatus";

    RecordingSink sink;
    std::vector<mqtt::Subscription> subscriptions{
        {.topic_id = 10, .qos = 0},
        {.topic_id = 11, .qos = 1},
    };

    mqtt::ClientConfig config{};
    config.broker = broker.uri();
    config.client_id = "test-node";
    mqtt::MqttClient client{config, names, subscriptions, sink};

    const std::array<std::byte, 1> payload{std::byte{0x5a}};
    EXPECT_FALSE(client.publish(2, std::span<const std::byte>{payload}, 0));

    ASSERT_TRUE(wait_until_ready(client, 5000));
    EXPECT_TRUE(client.connected());
    EXPECT_EQ(client.client_id(), "test-node");

    ASSERT_TRUE(client.publish(10, std::span<const std::byte>{payload}, 0));
    ASSERT_TRUE(wait_for_count(sink, 1, 3000));
    EXPECT_EQ(sink.last().topic_id, 10U);
    ASSERT_EQ(sink.last().payload.size(), 1U);
    EXPECT_EQ(std::to_integer<int>(sink.last().payload[0]), 0x5a);

    ASSERT_TRUE(client.set_client_id("test-node-2", teleop::core::now_ns()).has_value());
    EXPECT_EQ(client.client_id(), "test-node-2");
    EXPECT_FALSE(client.ready());

    ASSERT_TRUE(wait_until_ready(client, 5000));
    ASSERT_TRUE(client.publish(10, std::span<const std::byte>{payload}, 0));
    ASSERT_TRUE(wait_for_count(sink, 2, 3000));
    EXPECT_EQ(sink.last().topic_id, 10U);
    EXPECT_EQ(client.stats().client_id_changes, 1U);
    EXPECT_GE(client.stats().connects, 2U);
}
