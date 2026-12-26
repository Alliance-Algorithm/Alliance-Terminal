#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <span>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "rm_proto/codec.hpp"
#include "ui/client_paths.hpp"
#include "ui/telemetry_store.hpp"

namespace {

using namespace terminal::ui;

TEST(TelemetryStore, DecodesGameStatusAndTracksInMatch) {
    TelemetryStore store;
    EXPECT_FALSE(store.in_match());
    EXPECT_EQ(store.active_channels(), 0);

    rm::terminal::GameStatus game;
    game.set_current_stage(4);
    game.set_stage_countdown_sec(180);

    std::string raw;
    ASSERT_TRUE(game.SerializeToString(&raw));
    const auto* bytes = reinterpret_cast<const std::byte*>(raw.data());
    store.update(10, 1, 1000, 0, std::span<const std::byte>{bytes, raw.size()});

    EXPECT_TRUE(store.in_match());
    EXPECT_EQ(store.game_stage(), 4U);
    EXPECT_EQ(store.stage_countdown_sec(), 180);
    EXPECT_EQ(store.active_channels(), 1);
    EXPECT_EQ(store.decode_errors(), 0U);

    // 切到结算阶段（stage=5）应退出比赛中状态。
    game.set_current_stage(5);
    ASSERT_TRUE(game.SerializeToString(&raw));
    bytes = reinterpret_cast<const std::byte*>(raw.data());
    store.update(10, 2, 2000, 0, std::span<const std::byte>{bytes, raw.size()});
    EXPECT_FALSE(store.in_match());

    // 非法 protobuf 载荷计入解码错误，不崩溃。
    const std::array<std::byte, 4> garbage{
        std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}};
    store.update(10, 3, 3000, 0, garbage);
    EXPECT_EQ(store.decode_errors(), 1U);
    EXPECT_FALSE(store.in_match());

    store.reset();
    EXPECT_EQ(store.active_channels(), 0);
    EXPECT_EQ(store.decode_errors(), 0U);
}

TEST(ClientPaths, RedPerspectiveAndBinaryDiscovery) {
    EXPECT_TRUE(is_red_client_id("1"));
    EXPECT_TRUE(is_red_client_id("3"));
    EXPECT_TRUE(is_red_client_id("4"));
    EXPECT_TRUE(is_red_client_id("6"));
    EXPECT_FALSE(is_red_client_id("101"));
    EXPECT_FALSE(is_red_client_id("103"));

    const auto tmp =
        std::filesystem::temp_directory_path() / ("at_paths_test_" + std::to_string(::getpid()));
    std::filesystem::remove_all(tmp);
    const auto client_dir = tmp / "src" / "client";
    const auto node_dir = tmp / "src" / "node";
    std::filesystem::create_directories(client_dir);
    std::filesystem::create_directories(node_dir);

    const auto fake_node = node_dir / "terminal-node";
    {
        std::ofstream out{fake_node};
        out << "#!/bin/sh\nexit 0\n";
    }
    ASSERT_EQ(::chmod(fake_node.c_str(), 0755), 0);

    // 构建树相对路径 ../node/terminal-node 发现。
    const auto found_build = find_node_binary({}, client_dir.string(), "/nonexistent");
    ASSERT_TRUE(found_build.has_value());
    EXPECT_EQ(std::filesystem::path{*found_build}.filename(), "terminal-node");

    // 显式路径覆盖。
    const auto found_explicit = find_node_binary(fake_node.string(), {}, "/nonexistent");
    ASSERT_TRUE(found_explicit.has_value());
    EXPECT_EQ(*found_explicit, fake_node.string());

    // 显式路径不存在时不回退，返回空。
    EXPECT_FALSE(find_node_binary((tmp / "missing").string(), client_dir.string(), {}).has_value());

    std::filesystem::remove_all(tmp);
}

} // namespace
