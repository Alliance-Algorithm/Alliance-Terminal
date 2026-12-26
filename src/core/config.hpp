#pragma once

#include <array>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <sys/un.h>
#include <unistd.h>

#include <toml++/toml.hpp>

#include "core/error.hpp"

namespace terminal::core {

// MQTT clientID：官方约定为机器人编号；此处校验通用合法字符集。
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

inline bool valid_mqtt_broker(std::string_view broker) {
    if (broker.empty() || broker.size() > 256) {
        return false;
    }
    for (const char ch : broker) {
        const auto uch = static_cast<unsigned char>(ch);
        if (std::isspace(uch) != 0 || std::iscntrl(uch) != 0) {
            return false;
        }
    }
    const std::array<std::string_view, 4> schemes{"tcp://", "ssl://", "ws://", "wss://"};
    for (const auto scheme : schemes) {
        if (broker.starts_with(scheme)) {
            const auto rest = broker.substr(scheme.size());
            return !rest.empty() && rest.front() != '/' && rest.front() != ':';
        }
    }
    return false;
}

inline bool valid_log_level_name(std::string_view text) {
    std::string lowered;
    lowered.reserve(text.size());
    for (const char ch : text) {
        lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return lowered == "debug" || lowered == "info" || lowered == "warn" || lowered == "error";
}

inline bool valid_udp_port(std::uint32_t port) noexcept { return port >= 1 && port <= 65535; }

inline bool valid_socket_path(std::string_view path) noexcept {
    return !path.empty() && path.find('\0') == std::string_view::npos
        && path.size() + 1 <= sizeof(sockaddr_un::sun_path);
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
    return "auto";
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
    std::string control_socket;
    std::string ui_socket;
    std::string video_socket;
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

struct VideoConfig {
    std::uint32_t udp_port{3334};
    std::size_t rcvbuf_bytes{8 * 1024 * 1024};
    std::string socket_path;
};

struct RecordConfig {
    std::string session_root;
    RecordMode mode{RecordMode::Auto};
    int flush_interval_ms{100};
    int queue_capacity{512};
    std::uint64_t disk_warn_mib{2048};
    std::uint64_t disk_stop_mib{200};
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
    VideoConfig video;
    RecordConfig record;
    UiConfig ui;
    LogConfig log;
    // 单一真源配置文件路径（运行期热修改后原子写回该文件）。
    std::string config_file;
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
    paths.config_file = xdg_config + "/alliance-terminal/node.toml";
    paths.state_dir = xdg_state + "/alliance-terminal";
    paths.control_socket = paths.state_dir + "/run/rmcs/control.sock";
    paths.ui_socket = paths.state_dir + "/run/ui.sock";
    paths.video_socket = paths.state_dir + "/run/video.sock";
    paths.session_root = xdg_data + "/alliance-terminal/sessions";
    return paths;
}

inline NodeConfig default_config(const DefaultPaths& paths) {
    NodeConfig config{};
    config.ipc.socket_path = paths.control_socket;
    config.video.socket_path = paths.video_socket;
    config.record.session_root = paths.session_root;
    config.ui.socket_path = paths.ui_socket;
    config.config_file = paths.config_file;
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

inline void set_error(std::string* detail, std::string message) {
    if (detail != nullptr) {
        *detail = std::move(message);
    }
}

inline bool in_range(std::int64_t value, std::int64_t low, std::int64_t high) {
    return value >= low && value <= high;
}

inline void fsync_parent_dir(const std::filesystem::path& file_path) noexcept {
    const auto parent = file_path.parent_path();
    const std::string dir_path = parent.empty() ? std::string{"."} : parent.string();
    const int dir_fd = ::open(dir_path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir_fd >= 0) {
        (void)::fsync(dir_fd);
        ::close(dir_fd);
    }
}

inline Result<void> write_text_file_atomic(
    std::string_view path, std::string_view content, std::string_view temp_suffix) {
    if (path.empty()) {
        return tl::make_unexpected(make_error(ErrorCode::InvalidArgument, "file path empty"));
    }

    const std::filesystem::path file_path{std::string{path}};
    const auto parent = file_path.parent_path();
    std::error_code ec;
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return tl::make_unexpected(make_error(ErrorCode::Io, "mkdir failed", ec.value()));
        }
    }

    // 使用 mkostemp 保证 O_CREAT | O_EXCL | 0600，防止符号链接覆写与并发写冲突。
    std::string temp_path = file_path.string() + std::string{temp_suffix} + ".XXXXXX";
    const int fd = ::mkostemp(temp_path.data(), O_CLOEXEC);
    if (fd < 0) {
        return tl::make_unexpected(make_error(ErrorCode::Io, "temp open failed", errno));
    }

    std::size_t written = 0;
    while (written < content.size()) {
        const auto result = ::write(fd, content.data() + written, content.size() - written);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            const int saved = errno;
            ::close(fd);
            ::unlink(temp_path.c_str());
            return tl::make_unexpected(make_error(ErrorCode::Io, "write failed", saved));
        }
        if (result == 0) {
            ::close(fd);
            ::unlink(temp_path.c_str());
            return tl::make_unexpected(make_error(ErrorCode::Io, "write returned zero"));
        }
        written += static_cast<std::size_t>(result);
    }
    if (::fsync(fd) != 0) {
        const int saved = errno;
        ::close(fd);
        ::unlink(temp_path.c_str());
        return tl::make_unexpected(make_error(ErrorCode::Io, "fsync failed", saved));
    }
    if (::close(fd) != 0) {
        const int saved = errno;
        ::unlink(temp_path.c_str());
        return tl::make_unexpected(make_error(ErrorCode::Io, "close failed", saved));
    }

    if (::rename(temp_path.c_str(), file_path.c_str()) != 0) {
        const int saved = errno;
        ::unlink(temp_path.c_str());
        return tl::make_unexpected(make_error(ErrorCode::Io, "rename failed", saved));
    }

    fsync_parent_dir(file_path);
    return {};
}

} // namespace detail

[[nodiscard]] inline tl::unexpected<Error>
    config_fail(ErrorCode code, std::string_view context, int sys_errno = 0) {
    return tl::make_unexpected(make_error(code, context, sys_errno));
}

inline Result<void> validate_config(const NodeConfig& config, std::string* error_detail = nullptr) {
    if (!valid_socket_path(config.ipc.socket_path)) {
        detail::set_error(error_detail, "ipc.socket_path invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.ipc.allowed_peer_uid, -1, std::numeric_limits<int>::max())) {
        detail::set_error(error_detail, "ipc.allowed_peer_uid out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.ipc.down_hz, 1, 1000)) {
        detail::set_error(error_detail, "ipc.down_hz out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.ipc.health_timeout_ms, 100, 60'000)) {
        detail::set_error(error_detail, "ipc.health_timeout_ms out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!valid_mqtt_broker(config.mqtt.broker)) {
        detail::set_error(error_detail, "mqtt.broker invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!valid_client_id(config.mqtt.client_id)) {
        detail::set_error(error_detail, "mqtt.client_id invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.mqtt.keep_alive_s, 5, 3600)) {
        detail::set_error(error_detail, "mqtt.keep_alive_s out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.mqtt.connect_timeout_s, 1, 120)) {
        detail::set_error(error_detail, "mqtt.connect_timeout_s out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.mqtt.max_buffered_messages, 1, 65'536)) {
        detail::set_error(error_detail, "mqtt.max_buffered_messages out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!valid_udp_port(config.video.udp_port)) {
        detail::set_error(error_detail, "video.udp_port out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (config.video.rcvbuf_bytes < 65'536 || config.video.rcvbuf_bytes > 64U * 1024U * 1024U) {
        detail::set_error(error_detail, "video.rcvbuf_bytes out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!valid_socket_path(config.video.socket_path)) {
        detail::set_error(error_detail, "video.socket_path invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (config.record.session_root.empty()
        || config.record.session_root.find('\0') != std::string::npos) {
        detail::set_error(error_detail, "record.session_root invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.record.flush_interval_ms, 10, 5000)) {
        detail::set_error(error_detail, "record.flush_interval_ms out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.record.queue_capacity, 16, 65'536)) {
        detail::set_error(error_detail, "record.queue_capacity out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (config.record.disk_stop_mib == 0 || config.record.disk_stop_mib > 10'000'000
        || config.record.disk_warn_mib > 10'000'000
        || config.record.disk_warn_mib < config.record.disk_stop_mib) {
        detail::set_error(error_detail, "record disk thresholds invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!valid_socket_path(config.ui.socket_path)) {
        detail::set_error(error_detail, "ui.socket_path invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (config.ipc.socket_path == config.ui.socket_path
        || config.ipc.socket_path == config.video.socket_path
        || config.ui.socket_path == config.video.socket_path) {
        detail::set_error(error_detail, "socket paths must be distinct");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.ui.allowed_peer_uid, -1, std::numeric_limits<int>::max())) {
        detail::set_error(error_detail, "ui.allowed_peer_uid out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!detail::in_range(config.ui.health_hz, 1, 10)) {
        detail::set_error(error_detail, "ui.health_hz out of range");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    if (!valid_log_level_name(config.log.level)) {
        detail::set_error(error_detail, "log.level invalid");
        return config_fail(ErrorCode::InvalidArgument, "config invalid");
    }
    return {};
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
            if (!detail::in_range(
                    *ipc_allowed_peer_uid.value, -1, std::numeric_limits<int>::max())) {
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

        auto video_udp_port = detail::read_int(table, "video", "udp_port");
        if (video_udp_port.wrong_type) {
            detail::set_error(error_detail, "video.udp_port must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (video_udp_port.value) {
            if (!detail::in_range(*video_udp_port.value, 1, 65535)) {
                detail::set_error(error_detail, "video.udp_port out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.video.udp_port = static_cast<std::uint32_t>(*video_udp_port.value);
        }

        auto video_rcvbuf_bytes = detail::read_int(table, "video", "rcvbuf_bytes");
        if (video_rcvbuf_bytes.wrong_type) {
            detail::set_error(error_detail, "video.rcvbuf_bytes must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (video_rcvbuf_bytes.value) {
            if (!detail::in_range(*video_rcvbuf_bytes.value, 65'536, 64LL * 1024LL * 1024LL)) {
                detail::set_error(error_detail, "video.rcvbuf_bytes out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.video.rcvbuf_bytes = static_cast<std::size_t>(*video_rcvbuf_bytes.value);
        }

        auto video_socket_path = detail::read_string(table, "video", "socket_path");
        if (video_socket_path.wrong_type) {
            detail::set_error(error_detail, "video.socket_path must be a string");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (video_socket_path.value) {
            config.video.socket_path = expand_home(*video_socket_path.value, paths.home);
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

        auto record_disk_warn_mib = detail::read_int(table, "record", "disk_warn_mib");
        if (record_disk_warn_mib.wrong_type) {
            detail::set_error(error_detail, "record.disk_warn_mib must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (record_disk_warn_mib.value) {
            if (!detail::in_range(*record_disk_warn_mib.value, 1, 10'000'000)) {
                detail::set_error(error_detail, "record.disk_warn_mib out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.record.disk_warn_mib = static_cast<std::uint64_t>(*record_disk_warn_mib.value);
        }

        auto record_disk_stop_mib = detail::read_int(table, "record", "disk_stop_mib");
        if (record_disk_stop_mib.wrong_type) {
            detail::set_error(error_detail, "record.disk_stop_mib must be an integer");
            return config_fail(ErrorCode::InvalidArgument, "config invalid");
        }
        if (record_disk_stop_mib.value) {
            if (!detail::in_range(*record_disk_stop_mib.value, 1, 10'000'000)) {
                detail::set_error(error_detail, "record.disk_stop_mib out of range");
                return config_fail(ErrorCode::InvalidArgument, "config invalid");
            }
            config.record.disk_stop_mib = static_cast<std::uint64_t>(*record_disk_stop_mib.value);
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
            if (!detail::in_range(
                    *ui_allowed_peer_uid.value, -1, std::numeric_limits<int>::max())) {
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

    if (auto valid = validate_config(config, error_detail); !valid) {
        return tl::make_unexpected(valid.error());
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
        NodeConfig config = default_config(paths);
        config.config_file = file_path;
        return config;
    }

    const auto status = std::filesystem::status(file_path, ec);
    if (ec) {
        detail::set_error(error_detail, "cannot stat config file");
        return config_fail(ErrorCode::Io, "config stat failed", ec.value());
    }
    if (!std::filesystem::is_regular_file(status)) {
        detail::set_error(error_detail, "config path is not a regular file");
        return config_fail(ErrorCode::InvalidArgument, "config not regular file");
    }

    std::ifstream input{file_path, std::ios::binary};
    if (!input) {
        detail::set_error(error_detail, "cannot open config file");
        return config_fail(ErrorCode::Io, "config open failed", errno);
    }
    std::string text;
    text.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
    if (input.bad()) {
        detail::set_error(error_detail, "cannot read config file");
        return config_fail(ErrorCode::Io, "config read failed", errno);
    }
    auto parsed = parse_config_text(text, paths, error_detail);
    if (parsed) {
        parsed->config_file = file_path;
    }
    return parsed;
}

inline std::string serialize_config_toml(const NodeConfig& config) {
    toml::table ipc;
    ipc.insert("socket_path", config.ipc.socket_path);
    ipc.insert("allowed_peer_uid", static_cast<std::int64_t>(config.ipc.allowed_peer_uid));
    ipc.insert("down_hz", static_cast<std::int64_t>(config.ipc.down_hz));
    ipc.insert("health_timeout_ms", static_cast<std::int64_t>(config.ipc.health_timeout_ms));

    toml::table mqtt;
    mqtt.insert("broker", config.mqtt.broker);
    mqtt.insert("client_id", config.mqtt.client_id);
    mqtt.insert("keep_alive_s", static_cast<std::int64_t>(config.mqtt.keep_alive_s));
    mqtt.insert("connect_timeout_s", static_cast<std::int64_t>(config.mqtt.connect_timeout_s));
    mqtt.insert(
        "max_buffered_messages", static_cast<std::int64_t>(config.mqtt.max_buffered_messages));

    toml::table video;
    video.insert("udp_port", static_cast<std::int64_t>(config.video.udp_port));
    video.insert("rcvbuf_bytes", static_cast<std::int64_t>(config.video.rcvbuf_bytes));
    video.insert("socket_path", config.video.socket_path);

    toml::table record;
    record.insert("session_root", config.record.session_root);
    record.insert("mode", std::string{record_mode_name(config.record.mode)});
    record.insert("flush_interval_ms", static_cast<std::int64_t>(config.record.flush_interval_ms));
    record.insert("queue_capacity", static_cast<std::int64_t>(config.record.queue_capacity));
    record.insert("disk_warn_mib", static_cast<std::int64_t>(config.record.disk_warn_mib));
    record.insert("disk_stop_mib", static_cast<std::int64_t>(config.record.disk_stop_mib));

    toml::table ui;
    ui.insert("socket_path", config.ui.socket_path);
    ui.insert("allowed_peer_uid", static_cast<std::int64_t>(config.ui.allowed_peer_uid));
    ui.insert("health_hz", static_cast<std::int64_t>(config.ui.health_hz));

    toml::table log;
    log.insert("level", config.log.level);

    toml::table root;
    root.insert("ipc", std::move(ipc));
    root.insert("mqtt", std::move(mqtt));
    root.insert("video", std::move(video));
    root.insert("record", std::move(record));
    root.insert("ui", std::move(ui));
    root.insert("log", std::move(log));

    std::ostringstream out;
    out << "# Alliance-Terminal node configuration (managed atomically by terminal-node)\n\n";
    out << root << '\n';
    return out.str();
}

// 运行期热更新失败回滚所需的原始文件快照（包含“原本不存在”）。
struct TextFileSnapshot {
    bool exists{false};
    std::string content;
};

inline Result<TextFileSnapshot> snapshot_text_file(std::string_view path) {
    if (path.empty()) {
        return config_fail(ErrorCode::InvalidArgument, "snapshot path empty");
    }
    std::error_code ec;
    const std::filesystem::path file_path{std::string{path}};
    if (!std::filesystem::exists(file_path, ec)) {
        if (ec) {
            return config_fail(ErrorCode::Io, "snapshot stat failed", ec.value());
        }
        return TextFileSnapshot{};
    }

    const auto status = std::filesystem::status(file_path, ec);
    if (ec) {
        return config_fail(ErrorCode::Io, "snapshot stat failed", ec.value());
    }
    if (!std::filesystem::is_regular_file(status)) {
        return config_fail(ErrorCode::InvalidArgument, "snapshot path not regular file");
    }

    std::ifstream input{file_path, std::ios::binary};
    if (!input) {
        return config_fail(ErrorCode::Io, "snapshot open failed", errno);
    }

    static constexpr std::size_t kMaxConfigFileBytes = 1024 * 1024;
    std::string content;
    std::array<char, 64 * 1024> buffer{};
    try {
        while (input) {
            input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto count = input.gcount();
            if (count > 0) {
                if (content.size() + static_cast<std::size_t>(count) > kMaxConfigFileBytes) {
                    return config_fail(ErrorCode::TooLarge, "config file too large");
                }
                content.append(buffer.data(), static_cast<std::size_t>(count));
            }
        }
    } catch (const std::ios_base::failure&) {
        return config_fail(ErrorCode::Io, "snapshot read failed");
    } catch (const std::bad_alloc&) {
        return config_fail(ErrorCode::Io, "snapshot out of memory");
    }
    if (!input.eof() || input.bad()) {
        return config_fail(ErrorCode::Io, "snapshot read failed");
    }

    TextFileSnapshot snapshot;
    snapshot.exists = true;
    snapshot.content = std::move(content);
    return snapshot;
}

inline Result<void> restore_text_file(std::string_view path, const TextFileSnapshot& snapshot) {
    if (path.empty()) {
        return config_fail(ErrorCode::InvalidArgument, "restore path empty");
    }
    if (!snapshot.exists) {
        const std::filesystem::path file_path{std::string{path}};
        if (::unlink(file_path.c_str()) != 0 && errno != ENOENT) {
            return config_fail(ErrorCode::Io, "restore unlink failed", errno);
        }
        detail::fsync_parent_dir(file_path);
        return {};
    }
    return detail::write_text_file_atomic(path, snapshot.content, ".restore");
}

inline Result<void> write_text_file_atomic(
    std::string_view path, std::string_view content, std::string_view temp_suffix = ".tmp") {
    return detail::write_text_file_atomic(path, content, temp_suffix);
}

inline Result<void> save_config_atomic(
    std::string_view path, const NodeConfig& config, std::string* error_detail = nullptr) {
    if (auto valid = validate_config(config, error_detail); !valid) {
        return valid;
    }
    const std::string text = serialize_config_toml(config);
    return write_text_file_atomic(path, text, ".tmp");
}

} // namespace terminal::core
