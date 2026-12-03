#include <cstdint>
#include <optional>
#include <string>

#include <gtest/gtest.h>

#include "core/log.hpp"

namespace {

namespace core = teleop::core;

} // namespace

TEST(Log, FormatsElapsedSeconds) {
    EXPECT_EQ(
        core::format_log_line(0, core::LogLevel::Info, "NODE", "start"),
        "[0000][INFO][NODE] start");
    EXPECT_EQ(
        core::format_log_line(1'234'567'890, core::LogLevel::Warn, "UDS", "retry"),
        "[0001][WARN][UDS] retry");
    EXPECT_EQ(
        core::format_log_line(12'000'000'000, core::LogLevel::Err, "CFG", "bad"),
        "[0012][ERROR][CFG] bad");
}

TEST(Log, KeepsFourDigitMinimum) {
    EXPECT_EQ(
        core::format_log_line(10'000'000'000'000, core::LogLevel::Info, "IPC", "long"),
        "[10000][INFO][IPC] long");
}

TEST(Log, ClampsNegativeElapsedToZero) {
    EXPECT_EQ(core::format_log_line(-1, core::LogLevel::Debug, "UI", "x"), "[0000][DEBUG][UI] x");
}

TEST(Log, FlattensNewlinesAndTrailingSpaces) {
    EXPECT_EQ(
        core::format_log_line(0, core::LogLevel::Info, "MQTT", "a\nb\r\n"),
        "[0000][INFO][MQTT] a b");
}

TEST(Log, EmptyMessageHasNoTrailingSpace) {
    EXPECT_EQ(core::format_log_line(0, core::LogLevel::Info, "REC", ""), "[0000][INFO][REC]");
}

TEST(Log, ParsesLevels) {
    EXPECT_EQ(core::parse_log_level("debug"), core::LogLevel::Debug);
    EXPECT_EQ(core::parse_log_level("INFO"), core::LogLevel::Info);
    EXPECT_EQ(core::parse_log_level("Warn"), core::LogLevel::Warn);
    EXPECT_EQ(core::parse_log_level(""), std::nullopt);
}
