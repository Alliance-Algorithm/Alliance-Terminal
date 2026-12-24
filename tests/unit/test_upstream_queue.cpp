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
}

} // namespace
