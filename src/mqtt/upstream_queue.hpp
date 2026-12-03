#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace teleop::mqtt {

inline constexpr std::size_t kMaxCommandPayloadBytes = 512;
inline constexpr std::size_t kMaxCommandQueueDepth = 32;
inline constexpr std::uint32_t kFirstCommandTopicId = 3;
inline constexpr std::uint32_t kLastCommandTopicId = 9;
inline constexpr std::uint32_t kMapClickTopicId = 3;

// 上行指令：7 条触发式指令的有界 FIFO + 限速。
// 时间由调用方传入（core::now_ns），方便单测注入假时钟。
struct Command {
    std::array<std::byte, kMaxCommandPayloadBytes> payload{};
    std::uint32_t topic_id{0};
    std::uint32_t size{0};
    std::uint64_t seq{0};
    std::int64_t t_enqueue_ns{0};
};

enum class EnqueueStatus : std::uint8_t {
    Ok,
    QueueFull,
    RateLimited,
    Disconnected,
    Invalid,
};

struct UpstreamConfig {
    std::size_t capacity{kMaxCommandQueueDepth};
    std::int64_t interval_ns{100'000'000};
    std::int64_t mapclick_interval_ns{500'000'000};
};

struct UpstreamStats {
    std::uint64_t enqueued{0};
    std::uint64_t sent{0};
    std::uint64_t cleared{0};
    std::uint64_t dropped_full{0};
    std::uint64_t dropped_rate{0};
    std::uint64_t dropped_disconnected{0};
    std::uint64_t invalid{0};
    std::size_t depth{0};
};

class UpstreamQueue {
public:
    explicit UpstreamQueue(UpstreamConfig config = {})
        : config_{config} {
        config_.capacity = std::clamp<std::size_t>(config_.capacity, 1, kMaxCommandQueueDepth);
        if (config_.interval_ns <= 0) {
            config_.interval_ns = 1'000'000;
        }
        if (config_.mapclick_interval_ns <= 0) {
            config_.mapclick_interval_ns = config_.interval_ns;
        }
        config_.mapclick_interval_ns = std::max(config_.mapclick_interval_ns, config_.interval_ns);
    }

    // 断连时清空未发指令：不做离线缓冲，避免重连后补发旧指令。
    void set_connected(bool connected) {
        if (!connected && connected_) {
            clear();
        }
        if (connected && !connected_) {
            next_accept_ns_.fill(0);
            next_send_ns_.fill(0);
        }
        connected_ = connected;
    }

    [[nodiscard]] bool connected() const noexcept { return connected_; }

    EnqueueStatus
        enqueue(std::uint32_t topic_id, std::span<const std::byte> payload, std::int64_t now_ns) {
        if (!connected_) {
            ++stats_.dropped_disconnected;
            return EnqueueStatus::Disconnected;
        }
        if (topic_id < kFirstCommandTopicId || topic_id > kLastCommandTopicId || payload.empty()
            || payload.size() > kMaxCommandPayloadBytes) {
            ++stats_.invalid;
            return EnqueueStatus::Invalid;
        }
        if (stats_.depth >= config_.capacity) {
            ++stats_.dropped_full;
            return EnqueueStatus::QueueFull;
        }
        if (now_ns < next_accept_ns_[topic_id]) {
            ++stats_.dropped_rate;
            return EnqueueStatus::RateLimited;
        }

        const auto slot = free_slot();
        if (!slot.has_value()) {
            ++stats_.dropped_full;
            return EnqueueStatus::QueueFull;
        }

        auto& entry = entries_[*slot];
        entry.used = true;
        entry.command.topic_id = topic_id;
        entry.command.size = static_cast<std::uint32_t>(payload.size());
        entry.command.seq = ++seq_;
        entry.command.t_enqueue_ns = now_ns;
        std::copy(payload.begin(), payload.end(), entry.command.payload.begin());

        next_accept_ns_[topic_id] = now_ns + interval_ns(topic_id);
        ++stats_.enqueued;
        ++stats_.depth;
        return EnqueueStatus::Ok;
    }

    // 取最早入队且该通道已到发送间隔的指令；没有可发指令返回 false。
    bool try_take(Command& out, std::int64_t now_ns) {
        if (!connected_) {
            return false;
        }

        std::optional<std::size_t> best;
        for (std::size_t i = 0; i < config_.capacity; ++i) {
            const auto& entry = entries_[i];
            if (!entry.used || now_ns < next_send_ns_[entry.command.topic_id]) {
                continue;
            }
            if (!best.has_value() || entry.command.seq < entries_[*best].command.seq) {
                best = i;
            }
        }
        if (!best.has_value()) {
            return false;
        }

        auto& entry = entries_[*best];
        out = std::move(entry.command);
        entry.used = false;
        entry.command = Command{};
        next_send_ns_[out.topic_id] = now_ns + interval_ns(out.topic_id);
        --stats_.depth;
        ++stats_.sent;
        return true;
    }

    void clear() {
        for (auto& entry : entries_) {
            if (entry.used) {
                ++stats_.cleared;
                entry.used = false;
                entry.command = Command{};
            }
        }
        stats_.depth = 0;
    }

    [[nodiscard]] std::size_t depth() const noexcept { return stats_.depth; }

    [[nodiscard]] UpstreamStats stats() const { return stats_; }

private:
    struct Entry {
        Command command{};
        bool used{false};
    };

    [[nodiscard]] std::int64_t interval_ns(std::uint32_t topic_id) const noexcept {
        return topic_id == kMapClickTopicId ? config_.mapclick_interval_ns : config_.interval_ns;
    }

    [[nodiscard]] std::optional<std::size_t> free_slot() const {
        for (std::size_t i = 0; i < config_.capacity; ++i) {
            if (!entries_[i].used) {
                return i;
            }
        }
        return std::nullopt;
    }

    UpstreamConfig config_{};
    bool connected_{false};
    std::uint64_t seq_{0};
    std::array<Entry, kMaxCommandQueueDepth> entries_{};
    std::array<std::int64_t, kLastCommandTopicId + 1> next_accept_ns_{};
    std::array<std::int64_t, kLastCommandTopicId + 1> next_send_ns_{};
    UpstreamStats stats_{};
};

} // namespace teleop::mqtt
