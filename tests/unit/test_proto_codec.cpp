#include <gtest/gtest.h>

#include "rm_proto/codec.hpp"
#include "rm_proto/topics.hpp"

namespace {

using namespace rm::proto;

TEST(Topics, Exact32ContiguousTopics) {
    const auto all = topics();
    ASSERT_EQ(all.size(), 32U);
    for (std::uint32_t i = 0; i < 32; ++i) {
        EXPECT_EQ(all[i].id, i + 1);
        EXPECT_FALSE(all[i].name.empty());
        EXPECT_EQ(find(i + 1), &all[i]);
        EXPECT_EQ(find(all[i].name), &all[i]);
    }
    EXPECT_EQ(find(0U), nullptr);
    EXPECT_EQ(find(33U), nullptr);
    EXPECT_EQ(find("NonExistentTopic"), nullptr);
}

TEST(Topics, DirectionsAndSourcesMatchOfficialSpec) {
    const auto* kbm = find("KeyboardMouseControl");
    ASSERT_NE(kbm, nullptr);
    EXPECT_EQ(kbm->id, 1U);
    EXPECT_TRUE(is_up(*kbm));
    EXPECT_EQ(kbm->source, Source::None);
    EXPECT_FALSE(sendable_by_ui(*kbm));

    const auto* cc = find("CustomControl");
    ASSERT_NE(cc, nullptr);
    EXPECT_EQ(cc->id, kCustomControlTopicId);
    EXPECT_TRUE(from_rmcs(*cc));
    EXPECT_FALSE(sendable_by_ui(*cc));

    const auto* cbb = find("CustomByteBlock");
    ASSERT_NE(cbb, nullptr);
    EXPECT_EQ(cbb->id, kCustomByteBlockTopicId);
    EXPECT_TRUE(is_down(*cbb));

    int ui_sendable = 0;
    int downlink_count = 0;
    for (const auto& def : topics()) {
        if (sendable_by_ui(def)) {
            ++ui_sendable;
            EXPECT_GE(def.id, kFirstUiCommandTopicId);
            EXPECT_LE(def.id, kLastUiCommandTopicId);
            EXPECT_EQ(def.qos, 1U);
        }
        if (is_down(def)) {
            ++downlink_count;
            EXPECT_GE(def.id, kFirstDownlinkTopicId);
            EXPECT_LE(def.id, kLastDownlinkTopicId);
        }
    }
    EXPECT_EQ(ui_sendable, 7);
    EXPECT_EQ(downlink_count, 23);
}

TEST(Codec, GoldenBytesAndRoundTrip) {
    rm::terminal::CustomControl ctrl;
    ctrl.set_data("ABC");
    const auto encoded = encode(ctrl);
    EXPECT_EQ(encoded.topic_id, kCustomControlTopicId);
    // field 1 (length-delimited): tag=0x0A, len=0x03, 'A','B','C'
    const std::vector<std::uint8_t> expected{0x0A, 0x03, 0x41, 0x42, 0x43};
    EXPECT_EQ(encoded.bytes, expected);

    const auto decoded = decode(kCustomControlTopicId, encoded.bytes);
    ASSERT_TRUE(decoded.has_value());
    const auto* out = std::get_if<rm::terminal::CustomControl>(&*decoded);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(out->data(), "ABC");

    rm::terminal::GameStatus gs;
    gs.set_current_round(2);
    gs.set_current_stage(4);
    gs.set_red_score(120);
    const auto gs_enc = encode(gs);
    EXPECT_EQ(gs_enc.topic_id, 10U);
    const auto gs_dec = decode(10U, gs_enc.bytes);
    ASSERT_TRUE(gs_dec.has_value());
    const auto* gs_out = std::get_if<rm::terminal::GameStatus>(&*gs_dec);
    ASSERT_NE(gs_out, nullptr);
    EXPECT_EQ(gs_out->current_round(), 2U);
    EXPECT_EQ(gs_out->current_stage(), 4U);
    EXPECT_EQ(gs_out->red_score(), 120U);
}

TEST(Codec, EmptyMalformedAndUnknownTopic) {
    const std::vector<std::uint8_t> empty{};
    const auto empty_dec = decode(kCustomByteBlockTopicId, empty);
    ASSERT_TRUE(empty_dec.has_value());

    const std::vector<std::uint8_t> truncated{0x0A, 0x10, 0x01};
    EXPECT_FALSE(decode(kCustomControlTopicId, truncated).has_value());
    EXPECT_FALSE(decode(99U, empty).has_value());

    // 含未知字段（field 99 varint = 1）的 CustomControl 应可容错解析
    const std::vector<std::uint8_t> with_unknown{0x0A, 0x02, 0x48, 0x69, 0x98, 0x06, 0x01};
    const auto ok = decode(kCustomControlTopicId, with_unknown);
    ASSERT_TRUE(ok.has_value());
    const auto* ctrl = std::get_if<rm::terminal::CustomControl>(&*ok);
    ASSERT_NE(ctrl, nullptr);
    EXPECT_EQ(ctrl->data(), "Hi");
}

} // namespace
