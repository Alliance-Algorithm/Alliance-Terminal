#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/error.hpp"
#include "core/log.hpp"
#include "node/node.hpp"
#include "record/recorder.hpp"
#include "video/video_receiver.hpp"

namespace {

namespace core = terminal::core;

struct CliOptions {
    std::optional<std::string> config_path;
    std::optional<std::string> socket_path;
    std::optional<std::string> ui_socket_path;
    std::optional<std::string> broker;
    std::optional<std::string> client_id;
    std::optional<std::uint32_t> video_port;
    std::optional<std::string> video_socket_path;
    std::optional<std::string> session_root;
    std::optional<std::string> record_mode;
    std::optional<std::uint64_t> disk_warn_mib;
    std::optional<std::uint64_t> disk_stop_mib;
    std::optional<std::string> log_level;
    std::optional<int> allowed_peer_uid;
    int duration_s{0};
    bool help{false};
    bool version{false};
};

void print_usage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "\n"
        "  --config PATH          TOML config (default: "
        "$XDG_CONFIG_HOME/alliance-terminal/node.toml)\n"
        "  --socket PATH          RMCS control socket\n"
        "  --ui-socket PATH       UI display/control socket\n"
        "  --broker URI           MQTT broker (default: tcp://192.168.12.1:3333)\n"
        "  --client-id ID         1..20 chars [A-Za-z0-9_-]\n"
        "  --video-port PORT      video UDP port 1..65535 (default: 3334)\n"
        "  --video-socket PATH    video UDS stream socket\n"
        "  --session-root DIR     session root (default: "
        "~/.local/share/alliance-terminal/sessions)\n"
        "  --record-mode MODE     off | ui | auto (default: auto)\n"
        "  --disk-warn-mib N      override low-disk warning threshold in MiB\n"
        "  --disk-stop-mib N      override low-disk stop threshold in MiB\n"
        "  --allowed-peer-uid N   expected control-socket uid, -1 disables\n"
        "  --log-level LEVEL      debug | info | warn | error\n"
        "  --duration SEC         stop after SEC seconds, 0 = until signal\n"
        "  --version              print version\n"
        "  --help                 show this help\n",
        argv0);
}

bool parse_int(const char* text, int& out, int min_value = -1'000'000, int max_value = 1'000'000) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < min_value || value > max_value) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

bool next_value(int& index, int argc, char** argv, std::string& out) {
    if (index + 1 >= argc) {
        return false;
    }
    ++index;
    out = argv[index];
    return true;
}

bool parse_args(int argc, char** argv, CliOptions& options, std::string& error) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        std::string value;
        if (arg == "--help" || arg == "-h") {
            options.help = true;
        } else if (arg == "--version") {
            options.version = true;
        } else if (arg == "--config") {
            if (!next_value(i, argc, argv, value)) {
                error = "--config needs a value";
                return false;
            }
            options.config_path = value;
        } else if (arg == "--socket") {
            if (!next_value(i, argc, argv, value)) {
                error = "--socket needs a value";
                return false;
            }
            options.socket_path = value;
        } else if (arg == "--ui-socket") {
            if (!next_value(i, argc, argv, value)) {
                error = "--ui-socket needs a value";
                return false;
            }
            options.ui_socket_path = value;
        } else if (arg == "--broker") {
            if (!next_value(i, argc, argv, value)) {
                error = "--broker needs a value";
                return false;
            }
            options.broker = value;
        } else if (arg == "--client-id") {
            if (!next_value(i, argc, argv, value)) {
                error = "--client-id needs a value";
                return false;
            }
            options.client_id = value;
        } else if (arg == "--video-port") {
            if (!next_value(i, argc, argv, value)) {
                error = "--video-port needs a value";
                return false;
            }
            int port = 0;
            if (!parse_int(value.c_str(), port) || port < 1 || port > 65535) {
                error = "invalid --video-port";
                return false;
            }
            options.video_port = static_cast<std::uint32_t>(port);
        } else if (arg == "--video-socket") {
            if (!next_value(i, argc, argv, value)) {
                error = "--video-socket needs a value";
                return false;
            }
            options.video_socket_path = value;
        } else if (arg == "--session-root") {
            if (!next_value(i, argc, argv, value)) {
                error = "--session-root needs a value";
                return false;
            }
            options.session_root = value;
        } else if (arg == "--record-mode") {
            if (!next_value(i, argc, argv, value)) {
                error = "--record-mode needs a value";
                return false;
            }
            options.record_mode = value;
        } else if (arg == "--disk-warn-mib") {
            if (!next_value(i, argc, argv, value)) {
                error = "--disk-warn-mib needs a value";
                return false;
            }
            char* end = nullptr;
            errno = 0;
            const unsigned long long v = std::strtoull(value.c_str(), &end, 10);
            if (errno != 0 || end == value.c_str() || *end != '\0') {
                error = "invalid --disk-warn-mib";
                return false;
            }
            options.disk_warn_mib = static_cast<std::uint64_t>(v);
        } else if (arg == "--disk-stop-mib") {
            if (!next_value(i, argc, argv, value)) {
                error = "--disk-stop-mib needs a value";
                return false;
            }
            char* end = nullptr;
            errno = 0;
            const unsigned long long v = std::strtoull(value.c_str(), &end, 10);
            if (errno != 0 || end == value.c_str() || *end != '\0') {
                error = "invalid --disk-stop-mib";
                return false;
            }
            options.disk_stop_mib = static_cast<std::uint64_t>(v);
        } else if (arg == "--log-level") {
            if (!next_value(i, argc, argv, value)) {
                error = "--log-level needs a value";
                return false;
            }
            options.log_level = value;
        } else if (arg == "--allowed-peer-uid") {
            if (!next_value(i, argc, argv, value)) {
                error = "--allowed-peer-uid needs a value";
                return false;
            }
            int uid = 0;
            if (!parse_int(value.c_str(), uid, -1, std::numeric_limits<int>::max())) {
                error = "invalid --allowed-peer-uid";
                return false;
            }
            options.allowed_peer_uid = uid;
        } else if (arg == "--duration") {
            if (!next_value(i, argc, argv, value)) {
                error = "--duration needs a value";
                return false;
            }
            int duration = 0;
            if (!parse_int(value.c_str(), duration) || duration < 0) {
                error = "invalid --duration";
                return false;
            }
            options.duration_s = duration;
        } else {
            error = "unknown option: " + std::string{arg};
            return false;
        }
    }
    return true;
}

void make_run_dirs(const core::DefaultPaths& paths) {
    std::error_code ec;
    const std::filesystem::path run = std::filesystem::path{paths.state_dir} / "run";
    const std::filesystem::path rmcs = run / "rmcs";
    std::filesystem::create_directories(run, ec);
    if (!ec) {
        (void)::chmod(run.c_str(), 0700);
    }
    ec.clear();
    std::filesystem::create_directories(rmcs, ec);
    if (!ec) {
        (void)::chmod(rmcs.c_str(), 0700);
    }
}

} // namespace

int main(int argc, char** argv) {
    (void)::signal(SIGPIPE, SIG_IGN);

    CliOptions cli{};
    std::string parse_error;
    if (!parse_args(argc, argv, cli, parse_error)) {
        std::fprintf(stderr, "%s\n", parse_error.c_str());
        print_usage(argv[0]);
        return 2;
    }
    if (cli.help) {
        print_usage(argv[0]);
        return 0;
    }
    if (cli.version) {
        std::printf(
            "terminal-node %.*s\n", static_cast<int>(terminal::node::kNodeVersion.size()),
            terminal::node::kNodeVersion.data());
        return 0;
    }

    // 必须在创建任何线程（spdlog / Paho）之前屏蔽，signalfd 才能收到。
    sigset_t signal_mask{};
    ::sigemptyset(&signal_mask);
    ::sigaddset(&signal_mask, SIGINT);
    ::sigaddset(&signal_mask, SIGTERM);
    if (::sigprocmask(SIG_BLOCK, &signal_mask, nullptr) != 0) {
        std::fprintf(stderr, "sigprocmask failed: %s\n", std::strerror(errno));
        return 2;
    }

    if (!core::init_logging(core::LogLevel::Info)) {
        std::fprintf(stderr, "log init failed\n");
        return 1;
    }

    auto shutdown = [](int code) {
        core::shutdown_logging();
        return code;
    };

    try {
        const auto paths = core::default_paths();
        const bool explicit_config = cli.config_path.has_value();
        const std::string config_path =
            explicit_config ? core::expand_home(*cli.config_path, paths.home) : paths.config_file;
        if (explicit_config && config_path.empty()) {
            core::log_error(core::kLogConfig, "load failed reason=empty_config_path");
            return shutdown(2);
        }

        std::string detail;
        auto loaded = core::load_config_file(config_path, paths, &detail, !explicit_config);
        if (!loaded) {
            core::log_error(core::kLogConfig, "load failed path={} reason={}", config_path, detail);
            return shutdown(2);
        }
        core::NodeConfig config = std::move(*loaded);

        if (cli.socket_path.has_value()) {
            config.ipc.socket_path = core::expand_home(*cli.socket_path, paths.home);
        }
        if (cli.ui_socket_path.has_value()) {
            config.ui.socket_path = core::expand_home(*cli.ui_socket_path, paths.home);
        }
        if (cli.broker.has_value()) {
            config.mqtt.broker = *cli.broker;
        }
        if (cli.client_id.has_value()) {
            config.mqtt.client_id = *cli.client_id;
        }
        if (cli.video_port.has_value()) {
            config.video.udp_port = *cli.video_port;
        }
        if (cli.video_socket_path.has_value()) {
            config.video.socket_path = core::expand_home(*cli.video_socket_path, paths.home);
        }
        if (cli.session_root.has_value()) {
            config.record.session_root = core::expand_home(*cli.session_root, paths.home);
        }
        if (cli.record_mode.has_value()) {
            const auto mode = core::parse_record_mode(*cli.record_mode);
            if (!mode) {
                core::log_error(core::kLogConfig, "invalid --record-mode");
                return shutdown(2);
            }
            config.record.mode = *mode;
        }
        if (cli.disk_warn_mib.has_value()) {
            config.record.disk_warn_mib = *cli.disk_warn_mib;
        }
        if (cli.disk_stop_mib.has_value()) {
            config.record.disk_stop_mib = *cli.disk_stop_mib;
        }
        if (cli.log_level.has_value()) {
            config.log.level = *cli.log_level;
        }
        if (cli.allowed_peer_uid.has_value()) {
            config.ipc.allowed_peer_uid = *cli.allowed_peer_uid;
        }

        if (!core::validate_config(config, &detail)) {
            core::log_error(core::kLogConfig, "config invalid reason={}", detail);
            return shutdown(2);
        }

        auto level = core::parse_log_level(config.log.level);
        if (!level) {
            core::log_warn(
                core::kLogConfig, "unknown log level={} fallback=info", config.log.level);
            level = core::LogLevel::Info;
        }
        core::set_log_level(*level);

        make_run_dirs(paths);
        core::log_info(
            core::kLogConfig, "config path={} source={}", config.config_file,
            explicit_config ? "cli" : "default");

        terminal::record::RecorderOptions rec_opts{};
        rec_opts.session_root = config.record.session_root;
        rec_opts.node_version = std::string{terminal::node::kNodeVersion};
        rec_opts.client_id = config.mqtt.client_id;
        rec_opts.protocol_rev = std::string{terminal::node::kProtocolRev};
        rec_opts.mode = config.record.mode;
        rec_opts.flush_interval_ms = config.record.flush_interval_ms;
        rec_opts.mqtt_queue_capacity =
            static_cast<std::size_t>(std::max(1, config.record.queue_capacity));
        rec_opts.disk_warn_mib = config.record.disk_warn_mib;
        rec_opts.disk_stop_mib = config.record.disk_stop_mib;
        auto recorder = std::make_unique<terminal::record::Recorder>(std::move(rec_opts));

        terminal::video::VideoReceiverConfig video_cfg{};
        video_cfg.udp_port = config.video.udp_port;
        video_cfg.rcvbuf_bytes = config.video.rcvbuf_bytes;
        video_cfg.video_socket_path = config.video.socket_path;
        video_cfg.allowed_peer_uid = config.ui.allowed_peer_uid;
        auto video_receiver = std::make_unique<terminal::video::VideoReceiver>(
            std::move(video_cfg),
            [rec = recorder.get()](const terminal::video::RecordedVideoFrame& f) {
                rec->on_video_frame(f);
            });
        if (auto vres = video_receiver->start(); !vres) {
            core::log_error(
                core::kLogVideo, "video receiver start failed port={} reason={} errno={}",
                config.video.udp_port, core::error_code_name(vres.error().code),
                vres.error().sys_errno);
            recorder->shutdown();
            return shutdown(1);
        }

        auto node = std::make_unique<terminal::node::Node>(
            std::move(config), cli.duration_s, paths.home, recorder.get(),
            [vr = video_receiver.get()](std::uint32_t port) { return vr->rebind_port(port); },
            [vr = video_receiver.get()]() { return vr->stats(); });
        const int result = node->run();
        node.reset();
        video_receiver->stop();
        video_receiver.reset();
        recorder->shutdown();
        recorder.reset();
        return shutdown(result);
    } catch (const std::exception& error) {
        core::log_error(core::kLogNode, "fatal exception={}", error.what());
        return shutdown(1);
    }
}
