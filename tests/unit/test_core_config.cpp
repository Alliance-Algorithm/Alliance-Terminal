#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>
#include <unistd.h>

#include "core/config.hpp"
#include "core/latest_value_register.hpp"
#include "core/log.hpp"

namespace {

namespace core = terminal::core;

TEST(Core, LatestValueRegisterOverwriteAndClear) {
    core::LatestValueRegister<int> slot;
    EXPECT_FALSE(slot.has_value());
    int value = 0;
    EXPECT_FALSE(slot.try_take(value));

    slot.set(10);
    slot.set(20);
    slot.set(30);
    EXPECT_EQ(slot.overwritten(), 2U);
    ASSERT_TRUE(slot.try_take(value));
    EXPECT_EQ(value, 30);
    EXPECT_FALSE(slot.has_value());
}

TEST(Core, LogFormattingSanitizesNewlines) {
    const auto line = core::format_log_line(
        12'500'000'000LL, core::LogLevel::Warn, core::kLogConfig, "a=1\nb=2\r\n");
    EXPECT_EQ(line, "[0012][WARN][CFG] a=1 b=2");
    EXPECT_EQ(core::parse_log_level("DEBUG"), core::LogLevel::Debug);
    EXPECT_EQ(core::parse_log_level("invalid"), std::nullopt);
}

TEST(Config, ValidationAndTomlRoundTrip) {
    EXPECT_TRUE(core::valid_client_id("1"));
    EXPECT_TRUE(core::valid_client_id("blue_hero-01"));
    EXPECT_FALSE(core::valid_client_id(""));
    EXPECT_FALSE(core::valid_client_id("bad id"));

    EXPECT_TRUE(core::valid_mqtt_broker("tcp://127.0.0.1:1883"));
    EXPECT_TRUE(core::valid_mqtt_broker("ssl://broker.local:8883"));
    EXPECT_FALSE(core::valid_mqtt_broker("127.0.0.1:1883"));
    EXPECT_FALSE(core::valid_mqtt_broker("tcp://"));
    EXPECT_FALSE(core::valid_mqtt_broker("tcp://:1883"));
    EXPECT_FALSE(core::valid_mqtt_broker("tcp:///bad"));

    EXPECT_TRUE(core::valid_udp_port(3334));
    EXPECT_FALSE(core::valid_udp_port(0));
    EXPECT_FALSE(core::valid_udp_port(70000));

    core::DefaultPaths paths = core::default_paths();
    core::NodeConfig cfg = core::default_config(paths);
    cfg.mqtt.broker = "tcp://10.0.0.5:3333";
    cfg.mqtt.client_id = "103";
    cfg.video.udp_port = 4444;
    cfg.ipc.socket_path = "/tmp/custom-rmcs/control.sock";
    cfg.record.disk_warn_mib = 4096;
    cfg.record.disk_stop_mib = 512;

    const std::string text = core::serialize_config_toml(cfg);
    std::string detail;
    auto parsed = core::parse_config_text(text, paths, &detail);
    ASSERT_TRUE(parsed.has_value()) << detail;
    EXPECT_EQ(parsed->mqtt.broker, cfg.mqtt.broker);
    EXPECT_EQ(parsed->mqtt.client_id, cfg.mqtt.client_id);
    EXPECT_EQ(parsed->video.udp_port, 4444U);
    EXPECT_EQ(parsed->ipc.socket_path, "/tmp/custom-rmcs/control.sock");
    EXPECT_EQ(parsed->record.disk_warn_mib, 4096U);
    EXPECT_EQ(parsed->record.disk_stop_mib, 512U);
}

TEST(Config, AtomicSaveAndRollbackSnapshot) {
    const auto dir = std::filesystem::temp_directory_path()
                   / ("terminal-cfg-test-" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    const auto file = dir / "node.toml";

    auto snap_missing = core::snapshot_text_file(file.string());
    ASSERT_TRUE(snap_missing.has_value());
    EXPECT_FALSE(snap_missing->exists);

    core::DefaultPaths paths = core::default_paths();
    core::NodeConfig cfg = core::default_config(paths);
    cfg.mqtt.client_id = "7";
    ASSERT_TRUE(core::save_config_atomic(file.string(), cfg).has_value());
    ASSERT_TRUE(std::filesystem::exists(file));

    auto snap_v1 = core::snapshot_text_file(file.string());
    ASSERT_TRUE(snap_v1.has_value());
    EXPECT_TRUE(snap_v1->exists);

    cfg.mqtt.client_id = "107";
    ASSERT_TRUE(core::save_config_atomic(file.string(), cfg).has_value());

    // 回滚到 v1
    ASSERT_TRUE(core::restore_text_file(file.string(), *snap_v1).has_value());
    auto loaded = core::load_config_file(file.string(), paths, nullptr, false);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->mqtt.client_id, "7");

    // 回滚到最初不存在状态
    ASSERT_TRUE(core::restore_text_file(file.string(), *snap_missing).has_value());
    EXPECT_FALSE(std::filesystem::exists(file));

    std::filesystem::remove_all(dir);
}

TEST(Config, RejectsDirectoryInvalidLogLevelAndDuplicateSockets) {
    const auto dir =
        std::filesystem::temp_directory_path() / ("terminal-cfg-neg-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    struct Guard {
        std::filesystem::path p;
        ~Guard() {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } guard{dir};

    const core::DefaultPaths paths = core::default_paths();
    std::string detail;
    EXPECT_FALSE(core::load_config_file(dir.string(), paths, &detail, false).has_value());

    core::NodeConfig bad_log = core::default_config(paths);
    bad_log.log.level = "verbose";
    EXPECT_FALSE(core::validate_config(bad_log, &detail).has_value());

    core::NodeConfig dup_sock = core::default_config(paths);
    dup_sock.ui.socket_path = dup_sock.ipc.socket_path;
    EXPECT_FALSE(core::validate_config(dup_sock, &detail).has_value());

    core::NodeConfig bad_disk = core::default_config(paths);
    bad_disk.record.disk_warn_mib = 100;
    bad_disk.record.disk_stop_mib = 200;
    EXPECT_FALSE(core::validate_config(bad_disk, &detail).has_value());

    bad_disk.record.disk_warn_mib = 20'000'000;
    EXPECT_FALSE(core::validate_config(bad_disk, &detail).has_value());
}

} // namespace
