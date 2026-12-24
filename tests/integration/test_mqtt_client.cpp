#include <array>
#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "integration/test_support.hpp"
#include "mqtt/mqtt_client.hpp"

namespace {

namespace mqtt = terminal::mqtt;
namespace test = terminal::test;

struct TestSink final : mqtt::DownlinkSink {
    std::atomic<int> received{0};
    void on_mqtt_message(
        std::uint32_t /*topic_id*/, std::span<const std::byte> /*payload*/,
        std::int64_t /*t_recv_ns*/) override {
        received.fetch_add(1, std::memory_order_relaxed);
    }
};

template <typename Pred>
bool poll_until(mqtt::MqttClient& client, Pred&& pred, int timeout_ms) {
    const auto deadline = test::now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (test::now_ns() < deadline) {
        client.poll(terminal::core::now_ns());
        if (pred()) {
            return true;
        }
        test::wait_ms(10);
    }
    return false;
}

TEST(MqttClientIntegration, ConnectReconfigureBrokerAndClientId) {
    if (!test::mosquitto_available()) {
        GTEST_SKIP() << "mosquitto unavailable";
    }
    test::Broker b1;
    test::Broker b2;
    ASSERT_TRUE(b1.start());
    ASSERT_TRUE(b2.start());

    mqtt::TopicNames names{};
    names[10] = "GameStatus";
    std::vector<mqtt::Subscription> subs{{10, 0}};
    TestSink sink{};

    mqtt::ClientConfig cfg{};
    cfg.broker = b1.uri();
    cfg.client_id = "1";
    mqtt::MqttClient client{cfg, names, subs, sink};

    ASSERT_TRUE(poll_until(client, [&]() { return client.ready(); }, 5000));
    const auto gen1 = client.generation();

    // 同步热切换到 broker2 + client_id 107
    ASSERT_TRUE(client.reconfigure(b2.uri(), "107", terminal::core::now_ns()).has_value());
    ASSERT_TRUE(poll_until(
        client, [&]() { return client.ready() && !client.busy() && client.generation() > gen1; },
        5000));

    EXPECT_EQ(client.broker(), b2.uri());
    EXPECT_EQ(client.client_id(), "107");
    EXPECT_GE(client.stats().config_changes, 1U);
    EXPECT_GE(client.stats().client_id_changes, 1U);

    // 往 broker2 发一条消息验证自收成功
    const std::array<std::byte, 2> msg{std::byte{0x08}, std::byte{0x01}};
    ASSERT_TRUE(client.publish(10, msg, 0));
    ASSERT_TRUE(poll_until(client, [&]() { return sink.received.load() >= 1; }, 3000));
}

} // namespace
