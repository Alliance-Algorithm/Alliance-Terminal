#pragma once

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <spdlog/async.h>
#include <spdlog/fmt/fmt.h>
#include <spdlog/sinks/stdout_sinks.h>
#include <spdlog/spdlog.h>

#include "core/clock.hpp"
#include "core/error.hpp"

namespace teleop::core {

// 模块名进日志行；日志规范见 docs/logging.md，新增模块要先改文档。
inline constexpr std::string_view kLogNode{"NODE"};
inline constexpr std::string_view kLogUds{"UDS"};
inline constexpr std::string_view kLogIpc{"IPC"};
inline constexpr std::string_view kLogMqtt{"MQTT"};
inline constexpr std::string_view kLogRec{"REC"};
inline constexpr std::string_view kLogUi{"UI"};
inline constexpr std::string_view kLogVideo{"VIDEO"};
inline constexpr std::string_view kLogConfig{"CFG"};

enum class LogLevel : std::uint8_t {
    Debug,
    Info,
    Warn,
    Err,
};

inline std::string_view log_level_name(LogLevel level) {
    switch (level) {
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info: return "INFO";
    case LogLevel::Warn: return "WARN";
    case LogLevel::Err: return "ERROR";
    }
    return "INFO";
}

inline std::optional<LogLevel> parse_log_level(std::string_view text) {
    std::string lowered;
    lowered.reserve(text.size());
    for (const char ch : text) {
        lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (lowered == "debug") {
        return LogLevel::Debug;
    }
    if (lowered == "info") {
        return LogLevel::Info;
    }
    if (lowered == "warn") {
        return LogLevel::Warn;
    }
    if (lowered == "error") {
        return LogLevel::Err;
    }
    return std::nullopt;
}

namespace detail {

inline std::shared_ptr<spdlog::logger> g_logger;
inline std::int64_t g_start_ns = 0;

inline spdlog::level::level_enum to_spdlog(LogLevel level) {
    switch (level) {
    case LogLevel::Debug: return spdlog::level::debug;
    case LogLevel::Info: return spdlog::level::info;
    case LogLevel::Warn: return spdlog::level::warn;
    case LogLevel::Err: return spdlog::level::err;
    }
    return spdlog::level::info;
}

} // namespace detail

// 纯格式化，供单测与异步日志线程以外的地方复用；不返回行尾换行。
inline std::string format_log_line(
    std::int64_t elapsed_ns, LogLevel level, std::string_view module, std::string_view message) {
    const std::int64_t seconds = elapsed_ns > 0 ? elapsed_ns / 1'000'000'000 : 0;
    std::string line = fmt::format("[{:04d}][{}][{}] ", seconds, log_level_name(level), module);
    line.reserve(line.size() + message.size());
    for (const char ch : message) {
        line.push_back(ch == '\n' || ch == '\r' ? ' ' : ch);
    }
    while (!line.empty() && line.back() == ' ') {
        line.pop_back();
    }
    return line;
}

// 必须在创建任何线程之前调用；重入会重置全局日志器。
inline Result<void> init_logging(LogLevel level, std::int64_t start_ns = 0) {
    try {
        detail::g_start_ns = start_ns != 0 ? start_ns : now_ns();
        spdlog::init_thread_pool(8192, 1);
        auto sink = std::make_shared<spdlog::sinks::stderr_sink_mt>();
        auto logger = std::make_shared<spdlog::async_logger>(
            "teleop", std::move(sink), spdlog::thread_pool(),
            spdlog::async_overflow_policy::overrun_oldest);
        logger->set_pattern("%v");
        logger->set_level(detail::to_spdlog(level));
        logger->flush_on(spdlog::level::err);
        detail::g_logger = std::move(logger);
        return {};
    } catch (const std::exception&) {
        return tl::make_unexpected(make_error(ErrorCode::Io, "log init failed"));
    }
}

inline void shutdown_logging() {
    detail::g_logger.reset();
    spdlog::shutdown();
}

inline void set_log_level(LogLevel level) {
    if (detail::g_logger != nullptr) {
        detail::g_logger->set_level(detail::to_spdlog(level));
    }
}

template <typename... Args>
inline void log_message(
    LogLevel level, std::string_view module, fmt::format_string<Args...> format, Args&&... args) {
    auto* logger = detail::g_logger.get();
    const auto spdlog_level = detail::to_spdlog(level);
    if (logger == nullptr) {
        std::fprintf(
            stderr, "[0000][%s][%s] log before init\n", std::string{log_level_name(level)}.c_str(),
            std::string{module}.c_str());
        return;
    }
    if (!logger->should_log(spdlog_level)) {
        return;
    }

    std::string message;
    try {
        message = fmt::format(format, std::forward<Args>(args)...);
    } catch (const std::exception&) {
        message = "log format error";
    }
    const auto elapsed_ns = now_ns() - detail::g_start_ns;
    logger->log(spdlog_level, "{}", format_log_line(elapsed_ns, level, module, message));
}

template <typename... Args>
inline void log_debug(std::string_view module, fmt::format_string<Args...> format, Args&&... args) {
    log_message(LogLevel::Debug, module, format, std::forward<Args>(args)...);
}

template <typename... Args>
inline void log_info(std::string_view module, fmt::format_string<Args...> format, Args&&... args) {
    log_message(LogLevel::Info, module, format, std::forward<Args>(args)...);
}

template <typename... Args>
inline void log_warn(std::string_view module, fmt::format_string<Args...> format, Args&&... args) {
    log_message(LogLevel::Warn, module, format, std::forward<Args>(args)...);
}

template <typename... Args>
inline void log_error(std::string_view module, fmt::format_string<Args...> format, Args&&... args) {
    log_message(LogLevel::Err, module, format, std::forward<Args>(args)...);
}

} // namespace teleop::core
