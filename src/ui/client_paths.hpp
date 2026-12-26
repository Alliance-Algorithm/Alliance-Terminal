#pragma once

#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <unistd.h>

#include "core/config.hpp"

namespace terminal::ui {

struct ClientPaths {
    std::string home;
    std::string config_dir;
    std::string client_config_file;
    std::string layout_file;
    std::string state_dir;
    std::string run_dir;
    std::string lock_file;
    std::string wake_socket;
    std::string ui_socket;
    std::string video_socket;
    std::string data_dir;
    std::string mods_dir;
    std::string maps_dir;
    std::string sessions_dir;
};

inline ClientPaths default_client_paths() {
    std::string home = core::env_string("HOME");
    if (home.empty()) {
        home = ".";
    }

    std::string xdg_config = core::env_string("XDG_CONFIG_HOME");
    if (xdg_config.empty()) {
        xdg_config = home + "/.config";
    }
    std::string xdg_state = core::env_string("XDG_STATE_HOME");
    if (xdg_state.empty()) {
        xdg_state = home + "/.local/state";
    }
    std::string xdg_data = core::env_string("XDG_DATA_HOME");
    if (xdg_data.empty()) {
        xdg_data = home + "/.local/share";
    }

    ClientPaths paths{};
    paths.home = home;
    paths.config_dir = xdg_config + "/alliance-terminal";
    paths.client_config_file = paths.config_dir + "/client.json";
    paths.layout_file = paths.config_dir + "/layout.json";
    paths.state_dir = xdg_state + "/alliance-terminal";
    paths.run_dir = paths.state_dir + "/run";
    paths.lock_file = paths.state_dir + "/terminal-client.lock";
    paths.wake_socket = paths.run_dir + "/terminal-client.sock";
    paths.ui_socket = paths.run_dir + "/ui.sock";
    paths.video_socket = paths.run_dir + "/video.sock";
    paths.data_dir = xdg_data + "/alliance-terminal";
    paths.mods_dir = paths.data_dir + "/mods";
    paths.maps_dir = paths.data_dir + "/maps";
    paths.sessions_dir = paths.data_dir + "/sessions";
    return paths;
}

inline bool is_executable_file(const std::filesystem::path& path) {
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status)) {
        return false;
    }
    return ::access(path.c_str(), X_OK) == 0;
}

// 查找顺序：显式覆盖 -> 客户端同目录 -> 构建树 ../node/terminal-node -> PATH。
inline std::optional<std::string> find_node_binary(
    std::string_view explicit_path, std::string_view client_exe_dir,
    std::string_view path_env = {}) {
    if (!explicit_path.empty()) {
        const std::filesystem::path p{std::string{explicit_path}};
        if (is_executable_file(p)) {
            return p.string();
        }
        return std::nullopt;
    }

    if (!client_exe_dir.empty()) {
        const std::filesystem::path dir{std::string{client_exe_dir}};
        const auto sibling = dir / "terminal-node";
        if (is_executable_file(sibling)) {
            return sibling.lexically_normal().string();
        }
        const auto build_tree = dir / ".." / "node" / "terminal-node";
        if (is_executable_file(build_tree)) {
            return build_tree.lexically_normal().string();
        }
    }

    std::string env_copy;
    if (path_env.empty()) {
        env_copy = core::env_string("PATH");
        path_env = env_copy;
    }
    std::size_t pos = 0;
    while (pos <= path_env.size()) {
        const std::size_t colon = path_env.find(':', pos);
        const std::string_view entry = colon == std::string_view::npos
                                         ? path_env.substr(pos)
                                         : path_env.substr(pos, colon - pos);
        if (!entry.empty()) {
            const auto candidate = std::filesystem::path{std::string{entry}} / "terminal-node";
            if (is_executable_file(candidate)) {
                return candidate.string();
            }
        }
        if (colon == std::string_view::npos) {
            break;
        }
        pos = colon + 1;
    }
    return std::nullopt;
}

} // namespace terminal::ui
