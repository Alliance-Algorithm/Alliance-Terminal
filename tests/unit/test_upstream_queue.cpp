#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <gtest/gtest.h>

#include "mqtt/upstream_queue.hpp"

namespace {

namespace mqtt = teleop::mqtt;

constexpr std::int64_t kSecond = 1'000'000'000;
constexpr std::int64_t kMs = 1'000'000;

std::span<const std::byte> bytes_of(const std::array<std::byte, 4>& data) {
    return std::span<const std::byte>{data};
}

} // namespace

TEST(UpstreamQueue, AcceptsAndSendsInOrder) {
    mqtt::UpstreamQueue queue;
    queue.set_connected(true);

    const std::array<std::byte, 4> payload{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    EXPECT_EQ(queue.enqueue(4, bytes_of(payload), kSecond), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(queue.depth(), 1U);

    mqtt::Command command;
    ASSERT_TRUE(queue.try_take(command, kSecond));
    EXPECT_EQ(command.topic_id, 4U);
    EXPECT_EQ(command.size, 4U);
    EXPECT_EQ(command.seq, 1U);
    EXPECT_EQ(std::to_integer<int>(command.payload[2]), 3);
    EXPECT_FALSE(queue.try_take(command, kSecond));
    EXPECT_EQ(queue.depth(), 0U);
}

TEST(UpstreamQueue, RateLimitsEachChannel) {
    mqtt::UpstreamQueue queue;
    queue.set_connected(true);
    const std::array<std::byte, 1> payload{std::byte{0}};
    const auto bytes = std::span<const std::byte>{payload};

    EXPECT_EQ(queue.enqueue(4, bytes, kSecond), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(queue.enqueue(4, bytes, kSecond), mqtt::EnqueueStatus::RateLimited);
    EXPECT_EQ(queue.enqueue(4, bytes, kSecond + 99 * kMs), mqtt::EnqueueStatus::RateLimited);
    EXPECT_EQ(queue.enqueue(4, bytes, kSecond + 100 * kMs), mqtt::EnqueueStatus::Ok);

    EXPECT_EQ(queue.enqueue(5, bytes, kSecond), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(queue.enqueue(3, bytes, kSecond), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(queue.enqueue(3, bytes, kSecond + 499 * kMs), mqtt::EnqueueStatus::RateLimited);
    EXPECT_EQ(queue.enqueue(3, bytes, kSecond + 500 * kMs), mqtt::EnqueueStatus::Ok);
}

TEST(UpstreamQueue, MapClickIntervalIsConfigurable) {
    mqtt::UpstreamConfig config{};
    config.mapclick_interval_ns = 3'000 * kMs;
    mqtt::UpstreamQueue queue{config};
    queue.set_connected(true);
    const std::array<std::byte, 1> payload{std::byte{0}};
    const auto bytes = std::span<const std::byte>{payload};

    EXPECT_EQ(queue.enqueue(3, bytes, 0), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(queue.enqueue(3, bytes, 2'999 * kMs), mqtt::EnqueueStatus::RateLimited);
    EXPECT_EQ(queue.enqueue(3, bytes, 3'000 * kMs), mqtt::EnqueueStatus::Ok);
}

TEST(UpstreamQueue, RejectsInvalidCommands) {
    mqtt::UpstreamQueue queue;
    queue.set_connected(true);
    const std::array<std::byte, 1> payload{std::byte{0}};
    const auto bytes = std::span<const std::byte>{payload};
    const std::array<std::byte, mqtt::kMaxCommandPayloadBytes + 1> too_large{};

    EXPECT_EQ(queue.enqueue(2, bytes, 0), mqtt::EnqueueStatus::Invalid);
    EXPECT_EQ(queue.enqueue(10, bytes, 0), mqtt::EnqueueStatus::Invalid);
    EXPECT_EQ(queue.enqueue(4, std::span<const std::byte>{}, 0), mqtt::EnqueueStatus::Invalid);
    EXPECT_EQ(
        queue.enqueue(4, std::span<const std::byte>{too_large}, 0), mqtt::EnqueueStatus::Invalid);
}

TEST(UpstreamQueue, RejectsWhenDisconnectedAndClearsOnDisconnect) {
    mqtt::UpstreamQueue queue;
    const std::array<std::byte, 1> payload{std::byte{0}};
    const auto bytes = std::span<const std::byte>{payload};

    EXPECT_EQ(queue.enqueue(4, bytes, 0), mqtt::EnqueueStatus::Disconnected);

    queue.set_connected(true);
    EXPECT_EQ(queue.enqueue(4, bytes, 0), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(queue.enqueue(5, bytes, 0), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(queue.depth(), 2U);

    queue.set_connected(false);
    EXPECT_EQ(queue.depth(), 0U);
    EXPECT_EQ(queue.stats().cleared, 2U);

    mqtt::Command command;
    EXPECT_FALSE(queue.try_take(command, 0));
}

TEST(UpstreamQueue, QueueFullDropsNewest) {
    mqtt::UpstreamQueue queue;
    queue.set_connected(true);
    const std::array<std::byte, 1> payload{std::byte{0}};
    const auto bytes = std::span<const std::byte>{payload};

    std::int64_t now = 0;
    for (std::size_t i = 0; i < mqtt::kMaxCommandQueueDepth; ++i) {
        EXPECT_EQ(queue.enqueue(4, bytes, now), mqtt::EnqueueStatus::Ok);
        now += 100 * kMs;
    }
    EXPECT_EQ(queue.depth(), mqtt::kMaxCommandQueueDepth);
    EXPECT_EQ(queue.enqueue(4, bytes, now), mqtt::EnqueueStatus::QueueFull);
    EXPECT_EQ(queue.stats().dropped_full, 1U);
}

TEST(UpstreamQueue, SendsRespectWireSpacing) {
    mqtt::UpstreamQueue queue;
    queue.set_connected(true);
    const std::array<std::byte, 1> payload{std::byte{0}};
    const auto bytes = std::span<const std::byte>{payload};

    EXPECT_EQ(queue.enqueue(4, bytes, 0), mqtt::EnqueueStatus::Ok);
    mqtt::Command command;
    ASSERT_TRUE(queue.try_take(command, 0));

    EXPECT_EQ(queue.enqueue(4, bytes, 100 * kMs), mqtt::EnqueueStatus::Ok);
    EXPECT_FALSE(queue.try_take(command, 100 * kMs - 1));
    ASSERT_TRUE(queue.try_take(command, 100 * kMs));
}

TEST(UpstreamQueue, MapClickDoesNotBlockOtherChannels) {
    mqtt::UpstreamQueue queue;
    queue.set_connected(true);
    const std::array<std::byte, 1> payload{std::byte{0}};
    const auto bytes = std::span<const std::byte>{payload};

    EXPECT_EQ(queue.enqueue(mqtt::kMapClickTopicId, bytes, 0), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(queue.enqueue(4, bytes, 0), mqtt::EnqueueStatus::Ok);

    mqtt::Command command;
    ASSERT_TRUE(queue.try_take(command, 0));
    EXPECT_EQ(command.topic_id, mqtt::kMapClickTopicId);
    ASSERT_TRUE(queue.try_take(command, 0));
    EXPECT_EQ(command.topic_id, 4U);
    EXPECT_FALSE(queue.try_take(command, 0));
}

TEST(UpstreamQueue, ReconnectResetsRateWindow) {
    mqtt::UpstreamQueue queue;
    const std::array<std::byte, 1> payload{std::byte{0}};
    const auto bytes = std::span<const std::byte>{payload};

    queue.set_connected(true);
    EXPECT_EQ(queue.enqueue(4, bytes, 0), mqtt::EnqueueStatus::Ok);
    queue.set_connected(false);
    queue.set_connected(true);
    EXPECT_EQ(queue.enqueue(4, bytes, 0), mqtt::EnqueueStatus::Ok);
}
