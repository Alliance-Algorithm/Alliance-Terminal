#pragma once

#include <cstdint>
#include <optional>

#include "core/config.hpp"

namespace terminal::record {

// 官方 GameStatus.current_stage 枚举：
// 0=未开始 1=准备 2=15秒自检 3=5秒倒计时 4=比赛中 5=结算中
inline constexpr std::uint32_t kStageNotStarted = 0;
inline constexpr std::uint32_t kStagePrepare = 1;
inline constexpr std::uint32_t kStageSelfCheck = 2;
inline constexpr std::uint32_t kStageCountdown5s = 3;
inline constexpr std::uint32_t kStageInMatch = 4;
inline constexpr std::uint32_t kStageSettlement = 5;

inline constexpr std::int64_t kDefaultSettlementStopDelayNs = 5'000'000'000LL;

enum class TriggerAction : std::uint8_t {
    None = 0,
    StartNewSession, // 新建/切分独立比赛录制会话
    MarkMatchStart,  // 3 -> 4 正常推进：不二次切分，仅写开赛 Marker
    StopSession,     // 比赛结束自动封盘停录
};

// 方案 B 自动开赛切分状态机（纯逻辑、零 I/O，支持注入假时间单测）：
// - 非赛态(0/1/2/5/未知) -> 3(5秒倒计时) 或直跳 4(比赛中)：新建比赛会话；
// - 3 -> 4：不重复切分，仅写 MARKER_AUTO_MATCH_STARTED；
// - 赛中 -> 5(结算中)：延迟 5 秒后自动封盘停录；赛中/结算 -> 0(未开始)：立即停录；
// - auto 模式下用户在比赛中手动停止后，本局期间抑制自动重启，直到下一次重新进入开赛跃迁。
class MatchTrigger {
public:
    explicit MatchTrigger(
        core::RecordMode mode = core::RecordMode::Auto,
        std::int64_t settlement_delay_ns = kDefaultSettlementStopDelayNs) noexcept
        : mode_{mode}
        , settlement_delay_ns_{
              settlement_delay_ns > 0 ? settlement_delay_ns : kDefaultSettlementStopDelayNs} {}

    void set_mode(core::RecordMode mode) noexcept {
        mode_ = mode;
        if (mode_ != core::RecordMode::Auto) {
            pending_stop_deadline_ns_.reset();
            auto_session_active_ = false;
        }
    }

    [[nodiscard]] core::RecordMode mode() const noexcept { return mode_; }

    void on_manual_start() noexcept {
        manual_suppressed_this_match_ = false;
        pending_stop_deadline_ns_.reset();
    }

    void on_manual_stop() noexcept {
        pending_stop_deadline_ns_.reset();
        auto_session_active_ = false;
        if (last_stage_.has_value() && is_match_stage(*last_stage_)) {
            manual_suppressed_this_match_ = true;
        }
    }

    [[nodiscard]] TriggerAction on_game_stage(std::uint32_t stage, std::int64_t now_ns) noexcept {
        const std::optional<std::uint32_t> prev = last_stage_;
        last_stage_ = stage;

        if (mode_ != core::RecordMode::Auto) {
            return TriggerAction::None;
        }

        const bool was_match = prev.has_value() && is_match_stage(*prev);
        const bool now_match = is_match_stage(stage);

        // 非赛态 -> 3(5秒倒计时) 或 4(比赛中)：新建独立比赛录制会话。
        if (!was_match && now_match) {
            manual_suppressed_this_match_ = false;
            pending_stop_deadline_ns_.reset();
            auto_session_active_ = true;
            return TriggerAction::StartNewSession;
        }

        // 3 -> 4 正常进入比赛：不二次切分，仅写 Marker。
        if (prev.has_value() && *prev == kStageCountdown5s && stage == kStageInMatch) {
            if (!manual_suppressed_this_match_ && auto_session_active_) {
                return TriggerAction::MarkMatchStart;
            }
            return TriggerAction::None;
        }

        // 回到未开始(0)：若当前是自动录制会话则立即停录，并重置本局抑制。
        if (stage == kStageNotStarted) {
            manual_suppressed_this_match_ = false;
            pending_stop_deadline_ns_.reset();
            if (auto_session_active_) {
                auto_session_active_ = false;
                return TriggerAction::StopSession;
            }
            return TriggerAction::None;
        }

        // 进入结算阶段(5)：若当前在自动录制，则启动 5 秒延迟封盘计时。
        if (stage == kStageSettlement) {
            manual_suppressed_this_match_ = false;
            if (auto_session_active_ && !pending_stop_deadline_ns_.has_value()) {
                pending_stop_deadline_ns_ = now_ns + settlement_delay_ns_;
            }
            return TriggerAction::None;
        }

        // 回到准备/自检阶段(1/2)：清除上一局抑制。
        if (stage == kStagePrepare || stage == kStageSelfCheck) {
            manual_suppressed_this_match_ = false;
        }
        return TriggerAction::None;
    }

    [[nodiscard]] TriggerAction poll(std::int64_t now_ns) noexcept {
        if (mode_ != core::RecordMode::Auto || !pending_stop_deadline_ns_.has_value()) {
            return TriggerAction::None;
        }
        if (now_ns >= *pending_stop_deadline_ns_) {
            pending_stop_deadline_ns_.reset();
            if (auto_session_active_) {
                auto_session_active_ = false;
                return TriggerAction::StopSession;
            }
        }
        return TriggerAction::None;
    }

    [[nodiscard]] bool auto_session_active() const noexcept { return auto_session_active_; }

    [[nodiscard]] bool manual_suppressed() const noexcept { return manual_suppressed_this_match_; }

    [[nodiscard]] bool has_pending_stop() const noexcept {
        return pending_stop_deadline_ns_.has_value();
    }

private:
    static constexpr bool is_match_stage(std::uint32_t stage) noexcept {
        return stage == kStageCountdown5s || stage == kStageInMatch;
    }

    core::RecordMode mode_{core::RecordMode::Auto};
    std::int64_t settlement_delay_ns_{kDefaultSettlementStopDelayNs};
    std::optional<std::uint32_t> last_stage_{};
    bool auto_session_active_{false};
    bool manual_suppressed_this_match_{false};
    std::optional<std::int64_t> pending_stop_deadline_ns_{};
};

} // namespace terminal::record
