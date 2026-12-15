#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <gtest/gtest.h>

#include "rm_proto/codec.hpp"
#include "ui/telemetry_store.hpp"

namespace {

namespace ui = teleop::ui;

std::span<const std::byte> bytes_of(const std::vector<std::uint8_t>& input) {
    return std::span<const std::byte>{
        reinterpret_cast<const std::byte*>(input.data()), input.size()};
}

} // namespace

TEST(TelemetryStore, DecodesGameStatusAndDetectsMatch) {
    rm::terminal::GameStatus status;
    status.set_current_stage(4);
    const auto encoded = rm::proto::encode(status);
    ASSERT_EQ(encoded.topic_id, ui::TelemetryStore::kGameStatusTopic);

    ui::TelemetryStore store;
    store.update(ui::TelemetryStore::kGameStatusTopic, 7, 1234, 2, bytes_of(encoded.bytes));

    const auto& channel = store.channel(ui::TelemetryStore::kGameStatusTopic);
    EXPECT_TRUE(channel.has_data);
    EXPECT_EQ(channel.seq, 7U);
    EXPECT_EQ(channel.t_recv_ns, 1234);
    EXPECT_EQ(channel.drops_since_last, 2U);
    EXPECT_EQ(channel.payload_bytes, encoded.bytes.size());
    EXPECT_TRUE(channel.payload.has_value());
    EXPECT_EQ(channel.decode_errors, 0U);
    EXPECT_TRUE(store.in_match());
    EXPECT_EQ(store.decode_errors(), 0U);
    EXPECT_EQ(store.updates(), 1U);
}

TEST(TelemetryStore, LatestFrameWinsAndDecodeErrorsAreCounted) {
    rm::terminal::GameStatus status;
    status.set_current_stage(1);
    const auto encoded = rm::proto::encode(status);

    ui::TelemetryStore store;
    store.update(ui::TelemetryStore::kGameStatusTopic, 1, 100, 0, bytes_of(encoded.bytes));
    EXPECT_FALSE(store.in_match());

    status.set_current_stage(4);
    const auto match = rm::proto::encode(status);
    store.update(ui::TelemetryStore::kGameStatusTopic, 2, 200, 1, bytes_of(match.bytes));
    EXPECT_TRUE(store.in_match());
    EXPECT_EQ(store.channel(ui::TelemetryStore::kGameStatusTopic).seq, 2U);
    EXPECT_EQ(store.channel(ui::TelemetryStore::kGameStatusTopic).updates, 2U);

    std::vector<std::uint8_t> garbage{0xFF, 0xFF, 0xFF};
    store.update(ui::TelemetryStore::kGameStatusTopic, 3, 300, 0, bytes_of(garbage));
    EXPECT_EQ(store.decode_errors(), 1U);
    EXPECT_EQ(store.channel(ui::TelemetryStore::kGameStatusTopic).decode_errors, 1U);
    EXPECT_FALSE(store.channel(ui::TelemetryStore::kGameStatusTopic).payload.has_value());
    EXPECT_FALSE(store.in_match());
}

TEST(TelemetryStore, ResetClearsEverythingAndBumpsVersion) {
    rm::terminal::GameStatus status;
    status.set_current_stage(4);
    const auto encoded = rm::proto::encode(status);

    ui::TelemetryStore store;
    store.update(ui::TelemetryStore::kGameStatusTopic, 1, 100, 0, bytes_of(encoded.bytes));
    const auto version = store.version();
    EXPECT_TRUE(store.in_match());

    store.reset();
    EXPECT_GT(store.version(), version);
    EXPECT_FALSE(store.in_match());
    EXPECT_FALSE(store.channel(ui::TelemetryStore::kGameStatusTopic).has_data);
    EXPECT_EQ(store.updates(), 0U);
    EXPECT_EQ(store.decode_errors(), 0U);
}

TEST(TelemetryStore, IgnoresNonDownlinkChannels) {
    ui::TelemetryStore store;
    store.update(9, 1, 100, 0, {});
    EXPECT_FALSE(store.channel(9).has_data);
    EXPECT_EQ(store.updates(), 0U);
}
