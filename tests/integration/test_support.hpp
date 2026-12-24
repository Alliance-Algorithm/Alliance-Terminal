#pragma once

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace terminal::test {

// 让出 CPU 等异步子进程就绪，不用于计时断言。
inline void wait_ms(int milliseconds) { (void)::poll(nullptr, 0, milliseconds); }

inline std::int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

inline void stop_process(pid_t pid, int grace_ms = 1500) {
    if (pid <= 0) {
        return;
    }
    (void)::kill(pid, SIGTERM);
    const auto deadline = now_ns() + static_cast<std::int64_t>(grace_ms) * 1'000'000;
    while (now_ns() < deadline) {
        int status = 0;
        const pid_t result = ::waitpid(pid, &status, WNOHANG);
        if (result == pid) {
            return;
        }
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        wait_ms(5);
    }
    (void)::kill(pid, SIGKILL);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
}

inline int free_tcp_port() {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return 0;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
        ::close(fd);
        return 0;
    }
    socklen_t length = sizeof address;
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
        ::close(fd);
        return 0;
    }
    ::close(fd);
    return static_cast<int>(ntohs(address.sin_port));
}

inline bool tcp_port_open(int port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<std::uint16_t>(port));
    const bool open =
        ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
    ::close(fd);
    return open;
}

inline bool command_in_path(std::string_view name) {
    const char* path_env = std::getenv("PATH");
    if (path_env == nullptr || *path_env == '\0') {
        return false;
    }
    std::string_view remaining{path_env};
    while (!remaining.empty()) {
        const auto colon = remaining.find(':');
        const auto segment =
            colon == std::string_view::npos ? remaining : remaining.substr(0, colon);
        if (!segment.empty()) {
            const auto candidate = std::filesystem::path{segment} / std::string{name};
            if (::access(candidate.c_str(), X_OK) == 0) {
                return true;
            }
        }
        if (colon == std::string_view::npos) {
            break;
        }
        remaining.remove_prefix(colon + 1);
    }
    return false;
}

inline bool mosquitto_available() { return command_in_path("mosquitto"); }

inline bool wait_for_tcp_port(int port, int timeout_ms, pid_t watch_pid = -1) {
    const auto deadline = now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (now_ns() < deadline) {
        if (watch_pid > 0) {
            int status = 0;
            const pid_t exited = ::waitpid(watch_pid, &status, WNOHANG);
            if (exited == watch_pid) {
                return false;
            }
        }
        if (tcp_port_open(port)) {
            return true;
        }
        wait_ms(10);
    }
    return false;
}

inline bool wait_for_file(const std::filesystem::path& path, int timeout_ms) {
    const auto deadline = now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
    while (now_ns() < deadline) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec)) {
            return true;
        }
        wait_ms(10);
    }
    return false;
}

class Child {
public:
    Child() = default;
    ~Child() { stop(); }

    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;

    bool start(
        const std::string& executable, const std::vector<std::string>& args,
        const std::filesystem::path& log_path,
        const std::vector<std::pair<std::string, std::string>>& env_overrides = {}) {
        stop();

        // 在 fork() 之前完成所有内存分配，保证子进程严格 async-signal-safe。
        std::vector<std::string> storage;
        storage.reserve(args.size() + 1);
        storage.push_back(executable);
        storage.insert(storage.end(), args.begin(), args.end());
        std::vector<char*> argv;
        argv.reserve(storage.size() + 1);
        for (auto& arg : storage) {
            argv.push_back(arg.data());
        }
        argv.push_back(nullptr);
        const std::string log_path_str = log_path.string();

        pid_ = ::fork();
        if (pid_ < 0) {
            return false;
        }
        if (pid_ == 0) {
            const int log_fd =
                ::open(log_path_str.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
            if (log_fd >= 0) {
                (void)::dup2(log_fd, STDOUT_FILENO);
                (void)::dup2(log_fd, STDERR_FILENO);
            }
            for (const auto& [key, val] : env_overrides) {
                (void)::setenv(key.c_str(), val.c_str(), 1);
            }
            ::execv(storage[0].c_str(), argv.data());
            ::_exit(127);
        }
        return true;
    }

    bool wait(int timeout_ms, int& status) {
        if (pid_ <= 0) {
            return true;
        }
        const auto deadline = now_ns() + static_cast<std::int64_t>(timeout_ms) * 1'000'000;
        while (now_ns() < deadline) {
            const pid_t result = ::waitpid(pid_, &status, WNOHANG);
            if (result == pid_) {
                pid_ = -1;
                return true;
            }
            if (result < 0) {
                if (errno == EINTR) {
                    continue;
                }
                pid_ = -1;
                return false;
            }
            wait_ms(5);
        }
        return false;
    }

    void stop() {
        stop_process(pid_);
        pid_ = -1;
    }

    [[nodiscard]] pid_t pid() const { return pid_; }

private:
    pid_t pid_{-1};
};

inline std::string read_file(const std::filesystem::path& path) {
    std::ifstream input{path};
    if (!input) {
        return {};
    }
    std::string text;
    text.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
    return text;
}

class TempDir {
public:
    TempDir() {
        static std::atomic<int> counter{0};
        auto base = std::filesystem::temp_directory_path();
        if (base.string().size() > 48) {
            base = std::filesystem::path{"/tmp"};
        }
        path_ = base
              / ("terminal-test-" + std::to_string(::getpid()) + "-"
                 + std::to_string(counter.fetch_add(1, std::memory_order_relaxed)));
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

// 启动临时本地 mosquitto；若未安装 mosquitto 则 start() 返回 false，由测试跳过。
class Broker {
public:
    Broker() = default;
    ~Broker() { stop(); }

    Broker(const Broker&) = delete;
    Broker& operator=(const Broker&) = delete;

    bool start() {
        if (pid_ > 0) {
            return true;
        }
        if (!mosquitto_available()) {
            return false;
        }

        for (int attempt = 0; attempt < 3; ++attempt) {
            port_ = free_tcp_port();
            if (port_ <= 0) {
                return false;
            }

            const std::string config_path = (dir_.path() / "mosquitto.conf").string();
            const std::string log_path = (dir_.path() / "mosquitto.log").string();
            {
                std::ofstream config{config_path, std::ios::trunc};
                config << "listener " << port_ << " 127.0.0.1\n"
                       << "allow_anonymous true\n"
                       << "persistence false\n"
                       << "log_dest stdout\n";
            }

            pid_ = ::fork();
            if (pid_ < 0) {
                return false;
            }
            if (pid_ == 0) {
                const int log_fd =
                    ::open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
                if (log_fd >= 0) {
                    (void)::dup2(log_fd, STDOUT_FILENO);
                    (void)::dup2(log_fd, STDERR_FILENO);
                }
                ::execlp(
                    "mosquitto", "mosquitto", "-c", config_path.c_str(),
                    static_cast<char*>(nullptr));
                ::_exit(127);
            }

            if (wait_for_tcp_port(port_, 5000, pid_)) {
                return true;
            }
            stop();
        }
        return false;
    }

    void stop() {
        stop_process(pid_);
        pid_ = -1;
    }

    [[nodiscard]] int port() const { return port_; }
    [[nodiscard]] std::string uri() const { return "tcp://127.0.0.1:" + std::to_string(port_); }

private:
    int port_{0};
    pid_t pid_{-1};
    TempDir dir_{};
};

} // namespace terminal::test
