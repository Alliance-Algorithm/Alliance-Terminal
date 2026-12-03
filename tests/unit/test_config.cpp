#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

#include <unistd.h>

#include <gtest/gtest.h>

#include "core/config.hpp"

namespace {

namespace core = teleop::core;

core::DefaultPaths make_paths() {
    core::DefaultPaths paths{};
    paths.home = "/home/test";
    paths.config_file = paths.home + "/.config/teleop/node.toml";
    paths.state_dir = paths.home + "/.local/state/teleop";
    paths.client_id_file = paths.state_dir + "/client_id";
    paths.control_socket = paths.state_dir + "/run/rmcs/control.sock";
    paths.ui_socket = paths.state_dir + "/run/ui.sock";
    paths.session_root = paths.home + "/.local/share/teleop/sessions";
    return paths;
}

class TempDir {
public:
    TempDir() {
        static int counter = 0;
        path_ = std::filesystem::temp_directory_path()
              / ("teleop-config-" + std::to_string(::getpid()) + "-" + std::to_string(counter++));
        std::filesystem::create_directories(path_);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

constexpr std::string_view kValidConfig = R"(
[ipc]
socket_path = "/tmp/control.sock"
allowed_peer_uid = 0
down_hz = 75
health_timeout_ms = 2500

[mqtt]
broker = "tcp://127.0.0.1:1883"
client_id = "103"

[record]
session_root = "/tmp/sessions"
mode = "auto"
flush_interval_ms = 50
queue_capacity = 256

[ui]
socket_path = "/tmp/ui.sock"
health_hz = 2

[log]
level = "debug"
)";

} // namespace

TEST(Config, ValidClientId) {
    EXPECT_TRUE(core::valid_client_id("1"));
    EXPECT_TRUE(core::valid_client_id("101"));
    EXPECT_TRUE(core::valid_client_id("robot_7"));
    EXPECT_TRUE(core::valid_client_id("Alpha-9"));
    EXPECT_FALSE(core::valid_client_id(""));
    EXPECT_FALSE(core::valid_client_id("a b"));
    EXPECT_FALSE(core::valid_client_id("a/b"));
    EXPECT_FALSE(core::valid_client_id("机器人"));
    EXPECT_FALSE(core::valid_client_id(std::string(21, 'a')));
}

TEST(Config, RecordModeNames) {
    EXPECT_EQ(core::record_mode_name(core::RecordMode::Off), "off");
    EXPECT_EQ(core::record_mode_name(core::RecordMode::Ui), "ui");
    EXPECT_EQ(core::record_mode_name(core::RecordMode::Auto), "auto");
    EXPECT_EQ(core::parse_record_mode("auto"), core::RecordMode::Auto);
    EXPECT_EQ(core::parse_record_mode("ui"), core::RecordMode::Ui);
    EXPECT_EQ(core::parse_record_mode("off"), core::RecordMode::Off);
    EXPECT_EQ(core::parse_record_mode("always"), std::nullopt);
}

TEST(Config, ExpandsHome) {
    EXPECT_EQ(core::expand_home("~/x", "/home/u"), "/home/u/x");
    EXPECT_EQ(core::expand_home("~", "/home/u"), "/home/u");
    EXPECT_EQ(core::expand_home("/abs", "/home/u"), "/abs");
    EXPECT_EQ(core::expand_home("rel", "/home/u"), "rel");
}

TEST(Config, ParsesValidToml) {
    const auto paths = make_paths();
    auto result = core::parse_config_text(kValidConfig, paths);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->ipc.socket_path, "/tmp/control.sock");
    EXPECT_EQ(result->ipc.allowed_peer_uid, 0);
    EXPECT_EQ(result->ipc.down_hz, 75);
    EXPECT_EQ(result->ipc.health_timeout_ms, 2500);
    EXPECT_EQ(result->mqtt.broker, "tcp://127.0.0.1:1883");
    EXPECT_EQ(result->mqtt.client_id, "103");
    EXPECT_EQ(result->record.session_root, "/tmp/sessions");
    EXPECT_EQ(result->record.mode, core::RecordMode::Auto);
    EXPECT_EQ(result->record.flush_interval_ms, 50);
    EXPECT_EQ(result->record.queue_capacity, 256);
    EXPECT_EQ(result->ui.socket_path, "/tmp/ui.sock");
    EXPECT_EQ(result->ui.health_hz, 2);
    EXPECT_EQ(result->log.level, "debug");
}

TEST(Config, MissingFileUsesDefaults) {
    TempDir temp;
    const auto paths = make_paths();
    auto result = core::load_config_file((temp.path() / "missing.toml").string(), paths);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->ipc.socket_path, paths.control_socket);
    EXPECT_EQ(result->ui.socket_path, paths.ui_socket);
    EXPECT_EQ(result->record.session_root, paths.session_root);
    EXPECT_EQ(result->mqtt.client_id, "1");
    EXPECT_EQ(result->record.mode, core::RecordMode::Ui);
}

TEST(Config, RejectsInvalidValues) {
    const auto paths = make_paths();
    std::string detail;

    auto bad_mode = core::parse_config_text("[record]\nmode = \"always\"\n", paths, &detail);
    EXPECT_FALSE(bad_mode.has_value());
    EXPECT_FALSE(detail.empty());

    detail.clear();
    auto bad_rate = core::parse_config_text("[ipc]\ndown_hz = 0\n", paths, &detail);
    EXPECT_FALSE(bad_rate.has_value());
    EXPECT_FALSE(detail.empty());

    detail.clear();
    auto bad_client = core::parse_config_text("[mqtt]\nclient_id = \"bad id\"\n", paths, &detail);
    EXPECT_FALSE(bad_client.has_value());
    EXPECT_FALSE(detail.empty());

    detail.clear();
    auto empty_socket = core::parse_config_text("[ipc]\nsocket_path = \"\"\n", paths, &detail);
    EXPECT_FALSE(empty_socket.has_value());
    EXPECT_FALSE(detail.empty());
}

TEST(Config, RejectsWrongValueTypes) {
    const auto paths = make_paths();
    std::string detail;

    auto wrong_id = core::parse_config_text("[mqtt]\nclient_id = 2\n", paths, &detail);
    EXPECT_FALSE(wrong_id.has_value());
    EXPECT_NE(detail.find("mqtt.client_id"), std::string::npos);

    detail.clear();
    auto wrong_rate = core::parse_config_text("[ipc]\ndown_hz = \"75\"\n", paths, &detail);
    EXPECT_FALSE(wrong_rate.has_value());
    EXPECT_NE(detail.find("ipc.down_hz"), std::string::npos);

    detail.clear();
    auto wrong_section = core::parse_config_text("mqtt = 1\n", paths, &detail);
    EXPECT_FALSE(wrong_section.has_value());
}

TEST(Config, ExplicitMissingFileFails) {
    TempDir temp;
    const auto paths = make_paths();

    auto optional =
        core::load_config_file((temp.path() / "missing.toml").string(), paths, nullptr, true);
    ASSERT_TRUE(optional.has_value());

    auto explicit_path =
        core::load_config_file((temp.path() / "missing.toml").string(), paths, nullptr, false);
    EXPECT_FALSE(explicit_path.has_value());
}

TEST(Config, SnapshotAndRestoreTextFile) {
    TempDir temp;
    const auto path = (temp.path() / "state" / "client_id").string();

    std::filesystem::create_directories(temp.path() / "state");
    auto missing = core::snapshot_text_file(path);
    ASSERT_TRUE(missing.has_value());
    EXPECT_FALSE(missing->exists);
    {
        std::ofstream out{path};
        out << "7\n";
    }
    ASSERT_TRUE(core::restore_text_file(path, *missing).has_value());
    EXPECT_FALSE(std::filesystem::exists(path));

    {
        std::ofstream out{path};
        out << "2\n";
    }
    auto original = core::snapshot_text_file(path);
    ASSERT_TRUE(original.has_value());
    ASSERT_TRUE(original->exists);
    EXPECT_EQ(original->content, "2\n");

    ASSERT_TRUE(core::restore_text_file(path, core::TextFileSnapshot{true, "1\n"}).has_value());
    std::ifstream in{path};
    std::string restored{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    EXPECT_EQ(restored, "1\n");
}

TEST(Config, RejectsMalformedToml) {
    const auto paths = make_paths();
    std::string detail;
    auto result = core::parse_config_text("[ipc\n", paths, &detail);

    EXPECT_FALSE(result.has_value());
    EXPECT_FALSE(detail.empty());
}

TEST(Config, PersistsClientId) {
    TempDir temp;
    const auto file = (temp.path() / "state" / "client_id").string();

    auto missing = core::load_persisted_client_id(file);
    ASSERT_TRUE(missing.has_value());
    EXPECT_FALSE(missing->has_value());

    auto saved = core::save_persisted_client_id(file, "103");
    ASSERT_TRUE(saved.has_value());

    auto loaded = core::load_persisted_client_id(file);
    ASSERT_TRUE(loaded.has_value());
    ASSERT_TRUE(loaded->has_value());
    EXPECT_EQ(**loaded, "103");
}

TEST(Config, RejectsInvalidPersistedClientId) {
    TempDir temp;
    const auto file = temp.path() / "client_id";
    {
        std::ofstream out{file};
        out << "bad id!\n";
    }

    auto loaded = core::load_persisted_client_id(file.string());
    EXPECT_FALSE(loaded.has_value());

    auto saved = core::save_persisted_client_id(file.string(), "bad id");
    EXPECT_FALSE(saved.has_value());
}
