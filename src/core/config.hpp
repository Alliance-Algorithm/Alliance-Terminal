#pragma once

#include <array>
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

template <typename T>
struct ReadResult {
    std::optional<T> value;
    bool wrong_type{false};
};

inline ReadResult<std::string>
    read_string(const toml::table& table, std::string_view section, std::string_view key) {
    const auto* section_node = table.get(section);
    if (section_node == nullptr) {
        return {};
    }
    if (!section_node->is_table()) {
        return {{}, true};
    }
    const auto* node = section_node->as_table()->get(key);
    if (node == nullptr) {
        return {};
    }
    if (!node->is_string()) {
        return {{}, true};
    }
    return {node->value<std::string>(), false};
}

inline ReadResult<std::int64_t>
    read_int(const toml::table& table, std::string_view section, std::string_view key) {
    const auto* section_node = table.get(section);
    if (section_node == nullptr) {
        return {};
    }
    if (!section_node->is_table()) {
        return {{}, true};
    }
    const auto* node = section_node->as_table()->get(key);
    if (node == nullptr) {
        return {};
    }
    if (!node->is_integer()) {
        return {{}, true};
    }
    return {node->value<std::int64_t>(), false};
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

        auto ipc_socket_path = detail::read_string(table, "ipc", "socket_path");
        if (ipc_socket_path.wrong_type) {
            detail::set_error(error_detail, "ipc.socket_path must be a string");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (ipc_socket_path.value) {
            config.ipc.socket_path = expand_home(*ipc_socket_path.value, paths.home);
        }
        auto ipc_allowed_peer_uid = detail::read_int(table, "ipc", "allowed_peer_uid");
        if (ipc_allowed_peer_uid.wrong_type) {
            detail::set_error(error_detail, "ipc.allowed_peer_uid must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (ipc_allowed_peer_uid.value) {
            if (!detail::in_range(*ipc_allowed_peer_uid.value, -1, 1'000'000)) {
                detail::set_error(error_detail, "ipc.allowed_peer_uid out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ipc.allowed_peer_uid = static_cast<int>(*ipc_allowed_peer_uid.value);
        }
        auto ipc_down_hz = detail::read_int(table, "ipc", "down_hz");
        if (ipc_down_hz.wrong_type) {
            detail::set_error(error_detail, "ipc.down_hz must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (ipc_down_hz.value) {
            if (!detail::in_range(*ipc_down_hz.value, 1, 1000)) {
                detail::set_error(error_detail, "ipc.down_hz out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ipc.down_hz = static_cast<int>(*ipc_down_hz.value);
        }
        auto ipc_health_timeout_ms = detail::read_int(table, "ipc", "health_timeout_ms");
        if (ipc_health_timeout_ms.wrong_type) {
            detail::set_error(error_detail, "ipc.health_timeout_ms must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (ipc_health_timeout_ms.value) {
            if (!detail::in_range(*ipc_health_timeout_ms.value, 100, 60'000)) {
                detail::set_error(error_detail, "ipc.health_timeout_ms out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ipc.health_timeout_ms = static_cast<int>(*ipc_health_timeout_ms.value);
        }

        auto mqtt_broker = detail::read_string(table, "mqtt", "broker");
        if (mqtt_broker.wrong_type) {
            detail::set_error(error_detail, "mqtt.broker must be a string");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (mqtt_broker.value) {
            config.mqtt.broker = *mqtt_broker.value;
        }
        auto mqtt_client_id = detail::read_string(table, "mqtt", "client_id");
        if (mqtt_client_id.wrong_type) {
            detail::set_error(error_detail, "mqtt.client_id must be a string");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (mqtt_client_id.value) {
            config.mqtt.client_id = *mqtt_client_id.value;
        }
        auto mqtt_keep_alive_s = detail::read_int(table, "mqtt", "keep_alive_s");
        if (mqtt_keep_alive_s.wrong_type) {
            detail::set_error(error_detail, "mqtt.keep_alive_s must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (mqtt_keep_alive_s.value) {
            if (!detail::in_range(*mqtt_keep_alive_s.value, 5, 3600)) {
                detail::set_error(error_detail, "mqtt.keep_alive_s out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.mqtt.keep_alive_s = static_cast<int>(*mqtt_keep_alive_s.value);
        }
        auto mqtt_connect_timeout_s = detail::read_int(table, "mqtt", "connect_timeout_s");
        if (mqtt_connect_timeout_s.wrong_type) {
            detail::set_error(error_detail, "mqtt.connect_timeout_s must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (mqtt_connect_timeout_s.value) {
            if (!detail::in_range(*mqtt_connect_timeout_s.value, 1, 120)) {
                detail::set_error(error_detail, "mqtt.connect_timeout_s out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.mqtt.connect_timeout_s = static_cast<int>(*mqtt_connect_timeout_s.value);
        }
        auto mqtt_max_buffered_messages = detail::read_int(table, "mqtt", "max_buffered_messages");
        if (mqtt_max_buffered_messages.wrong_type) {
            detail::set_error(error_detail, "mqtt.max_buffered_messages must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (mqtt_max_buffered_messages.value) {
            if (!detail::in_range(*mqtt_max_buffered_messages.value, 1, 65'536)) {
                detail::set_error(error_detail, "mqtt.max_buffered_messages out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.mqtt.max_buffered_messages = static_cast<int>(*mqtt_max_buffered_messages.value);
        }

        auto record_session_root = detail::read_string(table, "record", "session_root");
        if (record_session_root.wrong_type) {
            detail::set_error(error_detail, "record.session_root must be a string");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (record_session_root.value) {
            config.record.session_root = expand_home(*record_session_root.value, paths.home);
        }
        auto record_mode = detail::read_string(table, "record", "mode");
        if (record_mode.wrong_type) {
            detail::set_error(error_detail, "record.mode must be a string");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (record_mode.value) {
            const auto mode = parse_record_mode(*record_mode.value);
            if (!mode) {
                detail::set_error(error_detail, "record.mode must be off/ui/auto");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.record.mode = *mode;
        }
        auto record_flush_interval_ms = detail::read_int(table, "record", "flush_interval_ms");
        if (record_flush_interval_ms.wrong_type) {
            detail::set_error(error_detail, "record.flush_interval_ms must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (record_flush_interval_ms.value) {
            if (!detail::in_range(*record_flush_interval_ms.value, 10, 5000)) {
                detail::set_error(error_detail, "record.flush_interval_ms out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.record.flush_interval_ms = static_cast<int>(*record_flush_interval_ms.value);
        }
        auto record_queue_capacity = detail::read_int(table, "record", "queue_capacity");
        if (record_queue_capacity.wrong_type) {
            detail::set_error(error_detail, "record.queue_capacity must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (record_queue_capacity.value) {
            if (!detail::in_range(*record_queue_capacity.value, 16, 65'536)) {
                detail::set_error(error_detail, "record.queue_capacity out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.record.queue_capacity = static_cast<int>(*record_queue_capacity.value);
        }

        auto ui_socket_path = detail::read_string(table, "ui", "socket_path");
        if (ui_socket_path.wrong_type) {
            detail::set_error(error_detail, "ui.socket_path must be a string");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (ui_socket_path.value) {
            config.ui.socket_path = expand_home(*ui_socket_path.value, paths.home);
        }
        auto ui_allowed_peer_uid = detail::read_int(table, "ui", "allowed_peer_uid");
        if (ui_allowed_peer_uid.wrong_type) {
            detail::set_error(error_detail, "ui.allowed_peer_uid must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (ui_allowed_peer_uid.value) {
            if (!detail::in_range(*ui_allowed_peer_uid.value, -1, 1'000'000)) {
                detail::set_error(error_detail, "ui.allowed_peer_uid out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ui.allowed_peer_uid = static_cast<int>(*ui_allowed_peer_uid.value);
        }
        auto ui_health_hz = detail::read_int(table, "ui", "health_hz");
        if (ui_health_hz.wrong_type) {
            detail::set_error(error_detail, "ui.health_hz must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (ui_health_hz.value) {
            if (!detail::in_range(*ui_health_hz.value, 1, 10)) {
                detail::set_error(error_detail, "ui.health_hz out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.ui.health_hz = static_cast<int>(*ui_health_hz.value);
        }

        auto log_level = detail::read_string(table, "log", "level");
        if (log_level.wrong_type) {
            detail::set_error(error_detail, "log.level must be a string");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (log_level.value) {
            config.log.level = *log_level.value;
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
    std::string_view path, const DefaultPaths& paths, std::string* error_detail = nullptr,
    bool allow_missing = true) {
    std::error_code ec;
    const std::string file_path{path};
    if (!std::filesystem::exists(file_path, ec)) {
        if (ec) {
            detail::set_error(error_detail, "cannot stat config file");
            return config_fail(ErrorCode::Io, "config stat failed", ec.value());
        }
        if (!allow_missing) {
            detail::set_error(error_detail, "explicit config file does not exist");
            return config_fail(ErrorCode::InvalidArgument, "config missing");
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

// 运行期 clientID 回滚需要的原始文件快照（包含“原本不存在”）。
struct TextFileSnapshot {
    bool exists{false};
    std::string content;
};

inline Result<TextFileSnapshot> snapshot_text_file(std::string_view path) {
    if (path.empty()) {
        return tl::make_unexpected(make_error(ErrorCode::InvalidArgument, "snapshot path empty"));
    }
    std::error_code ec;
    const std::filesystem::path file_path{std::string{path}};
    if (!std::filesystem::exists(file_path, ec)) {
        if (ec) {
            return tl::make_unexpected(
                make_error(ErrorCode::Io, "snapshot stat failed", ec.value()));
        }
        return TextFileSnapshot{};
    }

    std::ifstream input{file_path, std::ios::binary};
    if (!input) {
        return tl::make_unexpected(make_error(ErrorCode::Io, "snapshot open failed", errno));
    }

    std::string content;
    std::array<char, 64 * 1024> buffer{};
    try {
        while (input) {
            input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto count = input.gcount();
            if (count > 0) {
                content.append(buffer.data(), static_cast<std::size_t>(count));
            }
        }
    } catch (const std::ios_base::failure&) {
        return tl::make_unexpected(make_error(ErrorCode::Io, "snapshot read failed"));
    }
    if (!input.eof() || input.bad()) {
        return tl::make_unexpected(make_error(ErrorCode::Io, "snapshot read failed"));
    }

    TextFileSnapshot snapshot;
    snapshot.exists = true;
    snapshot.content = std::move(content);
    return snapshot;
}

inline Result<void> restore_text_file(std::string_view path, const TextFileSnapshot& snapshot) {
    if (path.empty()) {
        return tl::make_unexpected(make_error(ErrorCode::InvalidArgument, "restore path empty"));
    }
    if (!snapshot.exists) {
        if (::unlink(std::string{path}.c_str()) != 0 && errno != ENOENT) {
            return tl::make_unexpected(make_error(ErrorCode::Io, "restore unlink failed", errno));
        }
        return {};
    }

    const std::filesystem::path file_path{std::string{path}};
    const auto parent = file_path.parent_path();
    std::error_code ec;
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return tl::make_unexpected(
                make_error(ErrorCode::Io, "restore mkdir failed", ec.value()));
        }
    }

    const std::string temp_path = file_path.string() + ".restore";
    const int fd = ::open(temp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return tl::make_unexpected(make_error(ErrorCode::Io, "restore open failed", errno));
    }

    std::size_t written = 0;
    while (written < snapshot.content.size()) {
        const auto result =
            ::write(fd, snapshot.content.data() + written, snapshot.content.size() - written);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            const int saved = errno;
            ::close(fd);
            ::unlink(temp_path.c_str());
            return tl::make_unexpected(make_error(ErrorCode::Io, "restore write failed", saved));
        }
        if (result == 0) {
            ::close(fd);
            ::unlink(temp_path.c_str());
            return tl::make_unexpected(make_error(ErrorCode::Io, "restore write returned zero"));
        }
        written += static_cast<std::size_t>(result);
    }
    if (::fsync(fd) != 0) {
        const int saved = errno;
        ::close(fd);
        ::unlink(temp_path.c_str());
        return tl::make_unexpected(make_error(ErrorCode::Io, "restore fsync failed", saved));
    }
    ::close(fd);

    if (::rename(temp_path.c_str(), file_path.string().c_str()) != 0) {
        const int saved = errno;
        ::unlink(temp_path.c_str());
        return tl::make_unexpected(make_error(ErrorCode::Io, "restore rename failed", saved));
    }
    if (!parent.empty()) {
        const int dir_fd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir_fd >= 0) {
            (void)::fsync(dir_fd);
            ::close(dir_fd);
        }
    }
    return {};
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
