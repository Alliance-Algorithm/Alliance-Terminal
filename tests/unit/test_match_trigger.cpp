#include <gtest/gtest.h>

#include "record/match_trigger.hpp"

namespace {

namespace record = terminal::record;
namespace core = terminal::core;

constexpr std::int64_t kSec = 1'000'000'000LL;

TEST(MatchTrigger, SchemeBCountdownStartNoDoubleSplitAndDelayedStop) {
    record::MatchTrigger t{core::RecordMode::Auto, 5 * kSec};

    EXPECT_EQ(t.on_game_stage(record::kStageNotStarted, 1 * kSec), record::TriggerAction::None);
    EXPECT_EQ(t.on_game_stage(record::kStagePrepare, 2 * kSec), record::TriggerAction::None);
    EXPECT_EQ(t.on_game_stage(record::kStageSelfCheck, 3 * kSec), record::TriggerAction::None);

    // 2 -> 3（5 秒倒计时）：立即新建比赛录制文件。
    EXPECT_EQ(
        t.on_game_stage(record::kStageCountdown5s, 10 * kSec),
        record::TriggerAction::StartNewSession);
    EXPECT_TRUE(t.auto_session_active());

    // 3 -> 4（正式开赛）：不二次切分，仅写 Marker。
    EXPECT_EQ(
        t.on_game_stage(record::kStageInMatch, 15 * kSec), record::TriggerAction::MarkMatchStart);
    EXPECT_EQ(t.on_game_stage(record::kStageInMatch, 16 * kSec), record::TriggerAction::None);

    // 4 -> 5（结算中）：延迟 5 秒后停录。
    EXPECT_EQ(t.on_game_stage(record::kStageSettlement, 100 * kSec), record::TriggerAction::None);
    EXPECT_TRUE(t.has_pending_stop());
    EXPECT_EQ(t.poll(104 * kSec), record::TriggerAction::None);
    EXPECT_EQ(t.poll(105 * kSec), record::TriggerAction::StopSession);
    EXPECT_FALSE(t.auto_session_active());
    EXPECT_EQ(t.poll(106 * kSec), record::TriggerAction::None);
}

TEST(MatchTrigger, DirectJumpToStage4AndImmediateStopOnStage0) {
    record::MatchTrigger t{core::RecordMode::Auto, 5 * kSec};
    // 丢包错过阶段 3，直接从未知/准备进入 4：依然新建会话。
    EXPECT_EQ(
        t.on_game_stage(record::kStageInMatch, 10 * kSec), record::TriggerAction::StartNewSession);
    // 直接回到 0：立即封盘停录。
    EXPECT_EQ(
        t.on_game_stage(record::kStageNotStarted, 20 * kSec), record::TriggerAction::StopSession);
}

TEST(MatchTrigger, ManualOverridePriorityAndSuppression) {
    record::MatchTrigger t{core::RecordMode::Auto, 5 * kSec};

    // 赛前手动开始录制，开赛跃迁时仍应触发切分新建比赛文件。
    EXPECT_EQ(t.on_game_stage(record::kStagePrepare, 1 * kSec), record::TriggerAction::None);
    t.on_manual_start();
    EXPECT_EQ(
        t.on_game_stage(record::kStageCountdown5s, 10 * kSec),
        record::TriggerAction::StartNewSession);

    // 比赛中手动停录：本局剩余时间不再自动重启，也不写 MarkMatchStart。
    t.on_manual_stop();
    EXPECT_TRUE(t.manual_suppressed());
    EXPECT_FALSE(t.auto_session_active());
    EXPECT_EQ(t.on_game_stage(record::kStageInMatch, 15 * kSec), record::TriggerAction::None);
    EXPECT_EQ(t.on_game_stage(record::kStageInMatch, 20 * kSec), record::TriggerAction::None);

    // 本局结束回到结算/准备后抑制清除，下一局重新自动新建会话。
    EXPECT_EQ(t.on_game_stage(record::kStageSettlement, 100 * kSec), record::TriggerAction::None);
    EXPECT_FALSE(t.manual_suppressed());
    EXPECT_EQ(
        t.on_game_stage(record::kStageCountdown5s, 200 * kSec),
        record::TriggerAction::StartNewSession);
}

TEST(MatchTrigger, ManualAndOffModesIgnoreGameStage) {
    record::MatchTrigger ui_mode{core::RecordMode::Ui};
    EXPECT_EQ(
        ui_mode.on_game_stage(record::kStageCountdown5s, 1 * kSec), record::TriggerAction::None);
    EXPECT_EQ(ui_mode.on_game_stage(record::kStageInMatch, 2 * kSec), record::TriggerAction::None);
    EXPECT_EQ(
        ui_mode.on_game_stage(record::kStageSettlement, 3 * kSec), record::TriggerAction::None);
}

} // namespace
