#include <array>
#include <cstddef>

#include <gtest/gtest.h>

#include "mqtt/upstream_queue.hpp"

namespace {

namespace mqtt = terminal::mqtt;

TEST(UpstreamQueue, WhitelistRateLimitAndDisconnectClear) {
    mqtt::UpstreamQueue q;
    const std::array<std::byte, 2> payload{std::byte{0x08}, std::byte{0x01}};

    // 未连接拒绝
    EXPECT_EQ(q.enqueue(6, payload, 1'000'000'000), mqtt::EnqueueStatus::Disconnected);

    q.set_connected(true);
    // 非白名单拒绝（1=KeyboardMouse, 2=CustomControl, 10=GameStatus）
    EXPECT_EQ(q.enqueue(1, payload, 1'000'000'000), mqtt::EnqueueStatus::Invalid);
    EXPECT_EQ(q.enqueue(2, payload, 1'000'000'000), mqtt::EnqueueStatus::Invalid);
    EXPECT_EQ(q.enqueue(10, payload, 1'000'000'000), mqtt::EnqueueStatus::Invalid);

    // 正常通道 100ms 限速
    EXPECT_EQ(q.enqueue(6, payload, 1'000'000'000), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(q.enqueue(6, payload, 1'050'000'000), mqtt::EnqueueStatus::RateLimited);
    EXPECT_EQ(q.enqueue(6, payload, 1'100'000'000), mqtt::EnqueueStatus::Ok);

    // MapClickCmd (id=3) 500ms 限速
    EXPECT_EQ(q.enqueue(3, payload, 1'000'000'000), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(q.enqueue(3, payload, 1'400'000'000), mqtt::EnqueueStatus::RateLimited);
    EXPECT_EQ(q.enqueue(3, payload, 1'500'000'000), mqtt::EnqueueStatus::Ok);

    EXPECT_EQ(q.depth(), 4U);

    // 断连立即清空，重连后绝不补发旧指令
    q.set_connected(false);
    EXPECT_EQ(q.depth(), 0U);
    EXPECT_EQ(q.stats().cleared, 4U);

    q.set_connected(true);
    mqtt::Command cmd{};
    EXPECT_FALSE(q.try_take(cmd, 2'000'000'000));

    // 空载荷与超大载荷拒绝
    EXPECT_EQ(q.enqueue(6, {}, 2'000'000'000), mqtt::EnqueueStatus::Invalid);
    std::array<std::byte, mqtt::kMaxCommandPayloadBytes + 1> oversize{};
    EXPECT_EQ(q.enqueue(6, oversize, 2'000'000'000), mqtt::EnqueueStatus::Invalid);

    // FIFO 出队顺序 + 每通道发送间隔
    const std::array<std::byte, 2> p1{std::byte{0x11}, std::byte{0x22}};
    const std::array<std::byte, 2> p2{std::byte{0x33}, std::byte{0x44}};
    const std::array<std::byte, 2> p3{std::byte{0x55}, std::byte{0x66}};
    EXPECT_EQ(q.enqueue(6, p1, 3'000'000'000), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(q.enqueue(5, p2, 3'010'000'000), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(q.enqueue(6, p3, 3'100'000'000), mqtt::EnqueueStatus::Ok);

    ASSERT_TRUE(q.try_take(cmd, 3'100'000'000));
    EXPECT_EQ(cmd.topic_id, 6U);
    EXPECT_EQ(cmd.payload[0], std::byte{0x11});

    // 同刻通道 6 刚发完受限速，通道 5 可先发
    ASSERT_TRUE(q.try_take(cmd, 3'100'000'000));
    EXPECT_EQ(cmd.topic_id, 5U);
    EXPECT_EQ(cmd.payload[0], std::byte{0x33});

    EXPECT_FALSE(q.try_take(cmd, 3'150'000'000));
    ASSERT_TRUE(q.try_take(cmd, 3'200'000'000));
    EXPECT_EQ(cmd.topic_id, 6U);
    EXPECT_EQ(cmd.payload[0], std::byte{0x55});
    EXPECT_EQ(q.depth(), 0U);
    EXPECT_EQ(q.stats().sent, 3U);

    // 队列满拒绝
    mqtt::UpstreamQueue small{mqtt::UpstreamConfig{2, 100'000'000, 500'000'000}};
    small.set_connected(true);
    EXPECT_EQ(small.enqueue(4, p1, 4'000'000'000), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(small.enqueue(5, p2, 4'000'000'000), mqtt::EnqueueStatus::Ok);
    EXPECT_EQ(small.enqueue(6, p3, 4'000'000'000), mqtt::EnqueueStatus::QueueFull);
    EXPECT_EQ(small.stats().dropped_full, 1U);
}

} // namespace
