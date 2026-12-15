#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>

#include "rm_proto/codec.hpp"
#include "rm_proto/topics.hpp"
#include "uilink/ui_link.hpp"

namespace teleop::ui {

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
            // 协议边界：protobuf 解码只接受字节视图，不改变 payload。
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
        return channels_[id];
    }

    [[nodiscard]] const std::array<TelemetryChannel, kMaxChannelCount + 1>&
        channels() const noexcept {
        return channels_;
    }

    [[nodiscard]] std::uint64_t version() const noexcept { return version_; }
    [[nodiscard]] std::uint64_t decode_errors() const noexcept { return decode_errors_; }
    [[nodiscard]] std::uint64_t updates() const noexcept { return updates_; }

    [[nodiscard]] bool in_match() const noexcept {
        const auto& status = channels_[kGameStatusTopic];
        if (!status.has_data || !status.payload.has_value()) {
            return false;
        }
        const auto* game = std::get_if<rm::terminal::GameStatus>(&*status.payload);
        return game != nullptr && game->current_stage() == kMatchStage;
    }

private:
    static constexpr std::uint32_t kMatchStage = 4;

    std::array<TelemetryChannel, kMaxChannelCount + 1> channels_{};
    std::uint64_t version_{0};
    std::uint64_t decode_errors_{0};
    std::uint64_t updates_{0};
};

} // namespace teleop::ui
