#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

#include "rm_proto/codec.hpp"
#include "rm_proto/topics.hpp"
#include "uilink/ui_link.hpp"

namespace terminal::ui {

inline constexpr std::array<std::string_view, 8> kStandardClientIds{
    "1", "3", "4", "6", "101", "103", "104", "106",
};

inline bool is_red_client_id(std::string_view client_id) noexcept {
    return client_id == "1" || client_id == "3" || client_id == "4" || client_id == "6";
}

struct TelemetryChannel {
    bool has_data{false};
    std::uint64_t seq{0};
    std::int64_t t_recv_ns{0};
    std::uint64_t drops_since_last{0};
    std::uint64_t updates{0};
    std::uint32_t payload_bytes{0};
    std::uint64_t decode_errors{0};
    std::optional<rm::proto::Payload> payload;
};

// 前端遥测快照。非 Qt、单线程；UiData 的原始 payload 在这里解码。
class TelemetryStore {
public:
    static constexpr std::uint32_t kGameStatusTopic = 10;
    static constexpr std::uint32_t kMatchStage = 4;

    void reset() {
        channels_.fill(TelemetryChannel{});
        decode_errors_ = 0;
        updates_ = 0;
        ++version_;
    }

    void update(
        std::uint32_t channel, std::uint64_t seq, std::int64_t t_recv_ns,
        std::uint64_t drops_since_last, std::span<const std::byte> payload) {
        if (channel < kFirstDownlinkChannel || channel > kLastDownlinkChannel) {
            return;
        }

        auto& slot = channels_[channel];
        slot.has_data = true;
        slot.seq = seq;
        slot.t_recv_ns = t_recv_ns;
        slot.drops_since_last = drops_since_last;
        slot.payload_bytes = static_cast<std::uint32_t>(payload.size());
        ++slot.updates;
        ++updates_;

        std::span<const std::uint8_t> bytes{};
        if (!payload.empty()) {
            // 协议边界：protobuf 解码只接受只读字节视图，不修改底层缓冲。
            bytes = std::span<const std::uint8_t>{
                reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size()};
        }
        auto decoded = rm::proto::decode(channel, bytes);
        if (decoded) {
            slot.payload = std::move(*decoded);
        } else {
            slot.payload.reset();
            ++slot.decode_errors;
            ++decode_errors_;
        }
        ++version_;
    }

    [[nodiscard]] const TelemetryChannel& channel(std::uint32_t id) const noexcept {
        return id <= kMaxChannelCount ? channels_[id] : channels_[0];
    }

    [[nodiscard]] const std::array<TelemetryChannel, kMaxChannelCount + 1>&
        channels() const noexcept {
        return channels_;
    }

    [[nodiscard]] std::uint64_t version() const noexcept { return version_; }
    [[nodiscard]] std::uint64_t decode_errors() const noexcept { return decode_errors_; }
    [[nodiscard]] std::uint64_t updates() const noexcept { return updates_; }

    [[nodiscard]] int active_channels() const noexcept {
        int count = 0;
        for (std::uint32_t id = kFirstDownlinkChannel; id <= kLastDownlinkChannel; ++id) {
            if (channels_[id].has_data) {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] std::optional<std::uint32_t> game_stage() const noexcept {
        const auto& status = channels_[kGameStatusTopic];
        if (!status.has_data || !status.payload.has_value()) {
            return std::nullopt;
        }
        const auto* game = std::get_if<rm::terminal::GameStatus>(&*status.payload);
        if (game == nullptr) {
            return std::nullopt;
        }
        return game->current_stage();
    }

    [[nodiscard]] std::optional<std::int32_t> stage_countdown_sec() const noexcept {
        const auto& status = channels_[kGameStatusTopic];
        if (!status.has_data || !status.payload.has_value()) {
            return std::nullopt;
        }
        const auto* game = std::get_if<rm::terminal::GameStatus>(&*status.payload);
        if (game == nullptr) {
            return std::nullopt;
        }
        return game->stage_countdown_sec();
    }

    [[nodiscard]] bool in_match() const noexcept {
        const auto stage = game_stage();
        return stage.has_value() && *stage == kMatchStage;
    }

private:
    std::array<TelemetryChannel, kMaxChannelCount + 1> channels_{};
    std::uint64_t version_{0};
    std::uint64_t decode_errors_{0};
    std::uint64_t updates_{0};
};

} // namespace terminal::ui
