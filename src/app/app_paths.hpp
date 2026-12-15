#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace teleop::app {

struct FrontendPaths {
    std::string home;
    std::string state_dir;
    std::string run_dir;
    std::string ui_socket;
    std::string lock_file;
    std::string wake_socket;
    std::string data_dir;
    std::string ui_data_dir;
    std::string source_ui_dir;
    std::string system_ui_dir;
};

inline std::string env_string(const char* name) {
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string{value};
}

inline FrontendPaths
    default_frontend_paths(std::string_view source_ui_dir, std::string_view system_ui_dir) {
    FrontendPaths paths{};
    paths.home = env_string("HOME");
    if (paths.home.empty()) {
        paths.home = ".";
    }

    std::string state_root = env_string("XDG_STATE_HOME");
    if (state_root.empty()) {
        state_root = paths.home + "/.local/state";
    }
    std::string data_root = env_string("XDG_DATA_HOME");
    if (data_root.empty()) {
        data_root = paths.home + "/.local/share";
    }

    paths.state_dir = state_root + "/teleop";
    paths.run_dir = paths.state_dir + "/run";
    paths.ui_socket = paths.run_dir + "/ui.sock";
    paths.lock_file = paths.state_dir + "/teleop-client.lock";
    paths.wake_socket = paths.run_dir + "/teleop-client.sock";
    paths.data_dir = data_root + "/teleop";
    paths.ui_data_dir = paths.data_dir + "/ui";
    paths.source_ui_dir.assign(source_ui_dir.begin(), source_ui_dir.end());
    paths.system_ui_dir.assign(system_ui_dir.begin(), system_ui_dir.end());
    return paths;
}

inline bool has_ui(const std::string& directory) {
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path{directory} / "main.qml", ec);
}

inline std::string resolve_ui_dir(const FrontendPaths& paths, std::string_view override_dir) {
    if (!override_dir.empty()) {
        return std::string{override_dir};
    }
    if (has_ui(paths.source_ui_dir)) {
        return paths.source_ui_dir;
    }
    if (has_ui(paths.ui_data_dir)) {
        return paths.ui_data_dir;
    }
    if (has_ui(paths.system_ui_dir)) {
        return paths.system_ui_dir;
    }
    return paths.source_ui_dir;
}

} // namespace teleop::app
