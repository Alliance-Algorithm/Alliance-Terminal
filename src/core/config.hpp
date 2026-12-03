#pragma once

#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

#include <toml++/toml.hpp>

#include "core/error.hpp"

namespace teleop::core {

// MQTT clientID：官方约定是机器人编号；这里只做通用格式校验，业务白名单由 UI 负责。
inline bool valid_client_id(std::string_view client_id) {
    if (client_id.empty() || client_id.size() > 20) {
        return false;
    }
    for (const char ch : client_id) {
        const auto uch = static_cast<unsigned char>(ch);
        if (std::isalnum(uch) == 0 && ch != '_' && ch != '-') {
            return false;
        }
    }
    return true;
}

enum class RecordMode : std::uint8_t {
    Off,
    Ui,
    Auto,
};

inline std::string_view record_mode_name(RecordMode mode) {
    switch (mode) {
    case RecordMode::Off: return "off";
    case RecordMode::Ui: return "ui";
    case RecordMode::Auto: return "auto";
    }
    return "ui";
}

inline std::optional<RecordMode> parse_record_mode(std::string_view text) {
    if (text == "off") {
        return RecordMode::Off;
    }
    if (text == "ui") {
        return RecordMode::Ui;
    }
    if (text == "auto") {
        return RecordMode::Auto;
    }
    return std::nullopt;
}

struct DefaultPaths {
    std::string home;
    std::string config_file;
    std::string state_dir;
    std::string client_id_file;
    std::string control_socket;
    std::string ui_socket;
    std::string session_root;
};

struct IpcConfig {
    std::string socket_path;
    int allowed_peer_uid{-1};
    int down_hz{50};
    int health_timeout_ms{3000};
};

struct MqttConfig {
    std::string broker{"tcp://192.168.12.1:3333"};
    std::string client_id{"1"};
    int keep_alive_s{30};
    int connect_timeout_s{5};
    int max_buffered_messages{64};
};

struct RecordConfig {
    std::string session_root;
    RecordMode mode{RecordMode::Ui};
    int flush_interval_ms{100};
    int queue_capacity{512};
};

struct UiConfig {
    std::string socket_path;
    int allowed_peer_uid{-1};
    int health_hz{1};
};

struct LogConfig {
    std::string level{"info"};
};

struct NodeConfig {
    IpcConfig ipc;
    MqttConfig mqtt;
    RecordConfig record;
    UiConfig ui;
    LogConfig log;
    // 运行期 UI 修改 clientID 的持久化位置；由 main 从 DefaultPaths 填入。
    std::string client_id_file;
};

inline std::string env_string(const char* name) {
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string{value};
}

inline std::string expand_home(std::string_view path, std::string_view home) {
    if (path == "~") {
        return std::string{home};
    }
    if (path.size() >= 2 && path[0] == '~' && path[1] == '/') {
        return std::string{home} + std::string{path.substr(1)};
    }
    return std::string{path};
}

inline DefaultPaths default_paths() {
    std::string home = env_string("HOME");
    if (home.empty()) {
        home = ".";
    }

    std::string xdg_config = env_string("XDG_CONFIG_HOME");
    if (xdg_config.empty()) {
        xdg_config = home + "/.config";
    }
    std::string xdg_state = env_string("XDG_STATE_HOME");
    if (xdg_state.empty()) {
        xdg_state = home + "/.local/state";
    }
    std::string xdg_data = env_string("XDG_DATA_HOME");
    if (xdg_data.empty()) {
        xdg_data = home + "/.local/share";
    }

    DefaultPaths paths{};
    paths.home = home;
    paths.config_file = xdg_config + "/teleop/node.toml";
    paths.state_dir = xdg_state + "/teleop";
    paths.client_id_file = paths.state_dir + "/client_id";
    paths.control_socket = paths.state_dir + "/run/rmcs/control.sock";
    paths.ui_socket = paths.state_dir + "/run/ui.sock";
    paths.session_root = xdg_data + "/teleop/sessions";
    return paths;
}

inline NodeConfig default_config(const DefaultPaths& paths) {
    NodeConfig config{};
    config.ipc.socket_path = paths.control_socket;
    config.record.session_root = paths.session_root;
    config.ui.socket_path = paths.ui_socket;
    config.client_id_file = paths.client_id_file;
    return config;
}

namespace detail {

inline std::optional<std::string>
    read_string(const toml::table& table, std::string_view section, std::string_view key) {
    if (auto value = table[section][key].value<std::string>()) {
        return *value;
    }
    return std::nullopt;
}

inline std::optional<std::int64_t>
    read_int(const toml::table& table, std::string_view section, std::string_view key) {
    if (auto value = table[section][key].value<std::int64_t>()) {
        return *value;
    }
    return std::nullopt;
}

inline bool set_error(std::string* detail, std::string message) {
    if (detail != nullptr) {
        *detail = std::move(message);
    }
    return false;
}

inline bool in_range(std::int64_t value, std::int64_t low, std::int64_t high) {
    return value >= low && value <= high;
}

} // namespace detail

[[nodiscard]] inline tl::unexpected<Error>
    config_fail(ErrorCode code, std::string_view context, int sys_errno = 0) {
    return tl::make_unexpected(make_error(code, context, sys_errno));
}

inline Result<NodeConfig> parse_config_text(
    std::string_view text, const DefaultPaths& paths, std::string* error_detail = nullptr) {
    NodeConfig config = default_config(paths);

    try {
        const toml::table table = toml::parse(text);

        if (auto value = detail::read_string(table, "ipc", "socket_path")) {
            config.ipc.socket_path = expand_home(*value, paths.home);
        }
        if (auto value = detail::read_int(table, "ipc", "allowed_peer_uid")) {
            if (!detail::in_range(*value, -1, 1'000'000)) {
                detail::set_error(error_detail, "ipc.allowed_peer_uid out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ipc.allowed_peer_uid = static_cast<int>(*value);
        }
        if (auto value = detail::read_int(table, "ipc", "down_hz")) {
            if (!detail::in_range(*value, 1, 1000)) {
                detail::set_error(error_detail, "ipc.down_hz out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ipc.down_hz = static_cast<int>(*value);
        }
        if (auto value = detail::read_int(table, "ipc", "health_timeout_ms")) {
            if (!detail::in_range(*value, 100, 60'000)) {
                detail::set_error(error_detail, "ipc.health_timeout_ms out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ipc.health_timeout_ms = static_cast<int>(*value);
        }

        if (auto value = detail::read_string(table, "mqtt", "broker")) {
            config.mqtt.broker = *value;
        }
        if (auto value = detail::read_string(table, "mqtt", "client_id")) {
            config.mqtt.client_id = *value;
        }
        if (auto value = detail::read_int(table, "mqtt", "keep_alive_s")) {
            if (!detail::in_range(*value, 5, 3600)) {
                detail::set_error(error_detail, "mqtt.keep_alive_s out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.mqtt.keep_alive_s = static_cast<int>(*value);
        }
        if (auto value = detail::read_int(table, "mqtt", "connect_timeout_s")) {
            if (!detail::in_range(*value, 1, 120)) {
                detail::set_error(error_detail, "mqtt.connect_timeout_s out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.mqtt.connect_timeout_s = static_cast<int>(*value);
        }
        if (auto value = detail::read_int(table, "mqtt", "max_buffered_messages")) {
            if (!detail::in_range(*value, 1, 65'536)) {
                detail::set_error(error_detail, "mqtt.max_buffered_messages out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.mqtt.max_buffered_messages = static_cast<int>(*value);
        }

        if (auto value = detail::read_string(table, "record", "session_root")) {
            config.record.session_root = expand_home(*value, paths.home);
        }
        if (auto value = detail::read_string(table, "record", "mode")) {
            const auto mode = parse_record_mode(*value);
            if (!mode) {
                detail::set_error(error_detail, "record.mode must be off/ui/auto");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.record.mode = *mode;
        }
        if (auto value = detail::read_int(table, "record", "flush_interval_ms")) {
            if (!detail::in_range(*value, 10, 5000)) {
                detail::set_error(error_detail, "record.flush_interval_ms out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.record.flush_interval_ms = static_cast<int>(*value);
        }
        if (auto value = detail::read_int(table, "record", "queue_capacity")) {
            if (!detail::in_range(*value, 16, 65'536)) {
                detail::set_error(error_detail, "record.queue_capacity out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.record.queue_capacity = static_cast<int>(*value);
        }

        if (auto value = detail::read_string(table, "ui", "socket_path")) {
            config.ui.socket_path = expand_home(*value, paths.home);
        }
        if (auto value = detail::read_int(table, "ui", "allowed_peer_uid")) {
            if (!detail::in_range(*value, -1, 1'000'000)) {
                detail::set_error(error_detail, "ui.allowed_peer_uid out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ui.allowed_peer_uid = static_cast<int>(*value);
        }
        if (auto value = detail::read_int(table, "ui", "health_hz")) {
            if (!detail::in_range(*value, 1, 10)) {
                detail::set_error(error_detail, "ui.health_hz out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ui.health_hz = static_cast<int>(*value);
        }

        if (auto value = detail::read_string(table, "log", "level")) {
            config.log.level = *value;
        }
    } catch (const toml::parse_error& error) {
        if (error_detail != nullptr) {
            *error_detail = std::string{error.description()};
        }
        return config_fail(ErrorCode::InvalidArgument, "toml parse failed");
    }

    if (config.ipc.socket_path.empty()) {
        detail::set_error(error_detail, "ipc.socket_path must not be empty");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (config.ui.socket_path.empty()) {
        detail::set_error(error_detail, "ui.socket_path must not be empty");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (config.record.session_root.empty()) {
        detail::set_error(error_detail, "record.session_root must not be empty");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (config.mqtt.broker.empty()) {
        detail::set_error(error_detail, "mqtt.broker must not be empty");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!valid_client_id(config.mqtt.client_id)) {
        detail::set_error(error_detail, "mqtt.client_id invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }

    return config;
}

inline Result<NodeConfig> load_config_file(
    std::string_view path, const DefaultPaths& paths, std::string* error_detail = nullptr) {
    std::error_code ec;
    const std::string file_path{path};
    if (!std::filesystem::exists(file_path, ec)) {
        if (ec) {
            detail::set_error(error_detail, "cannot stat config file");
            return config_fail(ErrorCode::Io, "config stat failed", ec.value());
        }
        return default_config(paths);
    }

    std::ifstream input{file_path, std::ios::binary};
    if (!input) {
        detail::set_error(error_detail, "cannot open config file");
        return config_fail(ErrorCode::Io, "config open failed", errno);
    }
    std::string text;
    text.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
    return parse_config_text(text, paths, error_detail);
}

// 文件不存在返回空 optional；内容非法或读失败返回 Error。
inline Result<std::optional<std::string>> load_persisted_client_id(std::string_view path) {
    std::error_code ec;
    const std::string file_path{path};
    if (!std::filesystem::exists(file_path, ec)) {
        if (ec) {
            return config_fail(ErrorCode::Io, "client id stat failed", ec.value());
        }
        return std::optional<std::string>{};
    }

    std::ifstream input{file_path, std::ios::binary};
    if (!input) {
        return config_fail(ErrorCode::Io, "client id open failed", errno);
    }
    std::string client_id;
    std::getline(input, client_id);
    while (!client_id.empty()
           && (client_id.back() == '\r' || client_id.back() == ' ' || client_id.back() == '\t')) {
        client_id.pop_back();
    }
    if (!valid_client_id(client_id)) {
        return config_fail(ErrorCode::InvalidArgument, "client id file invalid");
    }
    return std::optional<std::string>{std::move(client_id)};
}

inline Result<void> save_persisted_client_id(std::string_view path, std::string_view client_id) {
    if (path.empty()) {
        return config_fail(ErrorCode::InvalidArgument, "client id path empty");
    }
    if (!valid_client_id(client_id)) {
        return config_fail(ErrorCode::InvalidArgument, "client id invalid");
    }

    const std::filesystem::path file_path{std::string{path}};
    const auto parent = file_path.parent_path();
    std::error_code ec;
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return config_fail(ErrorCode::Io, "client id mkdir failed", ec.value());
        }
    }

    const std::string temp_path = file_path.string() + ".tmp";
    const int fd = ::open(temp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return config_fail(ErrorCode::Io, "client id temp open failed", errno);
    }

    std::string line{client_id};
    line.push_back('\n');
    std::size_t written = 0;
    while (written < line.size()) {
        const auto result = ::write(fd, line.data() + written, line.size() - written);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            const int saved_errno = errno;
            ::close(fd);
            ::unlink(temp_path.c_str());
            return config_fail(ErrorCode::Io, "client id write failed", saved_errno);
        }
        if (result == 0) {
            ::close(fd);
            ::unlink(temp_path.c_str());
            return config_fail(ErrorCode::Io, "client id write returned zero");
        }
        written += static_cast<std::size_t>(result);
    }
    if (::fsync(fd) != 0) {
        const int saved_errno = errno;
        ::close(fd);
        ::unlink(temp_path.c_str());
        return config_fail(ErrorCode::Io, "client id fsync failed", saved_errno);
    }
    ::close(fd);

    if (::rename(temp_path.c_str(), file_path.c_str()) != 0) {
        const int saved_errno = errno;
        ::unlink(temp_path.c_str());
        return config_fail(ErrorCode::Io, "client id rename failed", saved_errno);
    }

    const std::string dir_path = parent.empty() ? std::string{"."} : parent.string();
    const int dir_fd = ::open(dir_path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir_fd >= 0) {
        (void)::fsync(dir_fd);
        ::close(dir_fd);
    }
    return {};
}

} // namespace teleop::core
