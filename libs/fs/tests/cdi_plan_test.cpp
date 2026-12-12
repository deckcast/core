// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/cdi_plan.hpp>

#include <gtest/gtest.h>

#include <vector>

namespace dc::fs {
namespace {

/// Makes a level C mono stream (one sector in 16) with count sound blocks.
CdiAudioStream level_c_mono(u32 count, u32 first = 1) {
    CdiAudioStream a;
    a.coding = 0x04;
    a.interleave = 16;
    a.first = first;
    a.sectors.assign(count, std::vector<u8>(2304, 0x11));
    return a;
}

/// Makes a payload of the given size.
CdiPayload payload(CdiPayloadKind kind, usize size, u32 deadline, bool form2) {
    CdiPayload p;
    p.kind = kind;
    p.coding = kind == CdiPayloadKind::video ? u8{0x05} : u8{0};
    p.form2 = form2;
    p.deadline = deadline;
    p.label = "p";
    p.bytes.assign(size, 0x22);
    return p;
}

/// Lays out the record of the tiny test disc: data, then audio in 1, 17 and 33, then video.
TEST(CdiPlan, MatchesTheTestDiscLayout) {
    const std::vector<CdiAudioStream> audio{level_c_mono(3)};
    const std::vector<CdiPayload> payloads{payload(CdiPayloadKind::data, 8 + 280 * 3, 0, false),
                                           payload(CdiPayloadKind::video, 47 * 2324, 0, true)};
    auto plan = plan_cdi_record(audio, payloads);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto& r = plan.value().record;
    ASSERT_EQ(r.subheaders.size(), 51U);
    EXPECT_EQ(plan.value().audio_sectors, 3U);
    EXPECT_EQ(plan.value().payload_sectors, 48U);
    EXPECT_EQ(plan.value().empty_sectors, 0U);
    EXPECT_EQ(r.subheaders[0].submode, cdi_submode::realtime | cdi_submode::data);
    for (const u32 at : {1U, 17U, 33U}) {
        EXPECT_EQ(r.subheaders[at].submode, cdi_submode::realtime | cdi_submode::form2 | cdi_submode::audio);
        EXPECT_EQ(r.subheaders[at].coding, 0x04);
    }
    EXPECT_EQ(r.subheaders[2].submode, cdi_submode::realtime | cdi_submode::form2 | cdi_submode::video);
    EXPECT_EQ(r.subheaders[50].submode & (cdi_submode::eor | cdi_submode::eof), cdi_submode::eor | cdi_submode::eof);
    EXPECT_EQ(r.subheaders[50].file, 1);
    EXPECT_TRUE(plan.value().late.empty());
    EXPECT_NEAR(plan.value().seconds(), 51.0 / 75.0, 1e-9);
}

/// Fills the gaps between audio sectors with empty sectors when no payload is left.
TEST(CdiPlan, FillsGapsWithEmptySectors) {
    const std::vector<CdiAudioStream> audio{level_c_mono(2, 0)};
    auto plan = plan_cdi_record(audio, {});
    ASSERT_TRUE(plan.ok());
    EXPECT_EQ(plan.value().record.subheaders.size(), 17U);
    EXPECT_EQ(plan.value().empty_sectors, 15U);
    EXPECT_EQ(plan.value().record.subheaders[5].submode & 0x7F, cdi_submode::realtime | cdi_submode::form2);
}

/// Reports a picture that the drive cannot read before its deadline.
TEST(CdiPlan, ReportsLatePayloads) {
    // Level A stereo uses every second sector, so 30 video sectors end at sector 60.
    CdiAudioStream a;
    a.coding = 0x11;
    a.interleave = 2;
    a.first = 0;
    a.sectors.assign(40, std::vector<u8>(2304, 0));
    const std::vector<CdiAudioStream> audio{a};
    std::vector<CdiPayload> payloads{payload(CdiPayloadKind::video, 30 * 2324, 40, true),
                                     payload(CdiPayloadKind::video, 2324, 100, true)};
    payloads[0].label = "big.dyuv";
    auto plan = plan_cdi_record(audio, payloads);
    ASSERT_TRUE(plan.ok());
    ASSERT_EQ(plan.value().late.size(), 1U);
    EXPECT_EQ(plan.value().late[0].label, "big.dyuv");
    EXPECT_EQ(plan.value().late[0].last_sector, 59U);
    EXPECT_EQ(plan.value().late[0].deadline, 40U);
}

/// Sets the trigger bit on the last sector of a payload and splits Form 1 data at 2048 bytes.
TEST(CdiPlan, TriggerAndForm1Split) {
    auto p = payload(CdiPayloadKind::data, 2048 + 10, 0, false);
    p.trigger = true;
    auto plan = plan_cdi_record({}, std::vector<CdiPayload>{p}, {.file_number = 3, .end_of_file = false});
    ASSERT_TRUE(plan.ok());
    const auto& r = plan.value().record;
    ASSERT_EQ(r.subheaders.size(), 2U);
    EXPECT_EQ(r.data[0].size(), 2048U);
    EXPECT_EQ(r.data[1].size(), 10U);
    EXPECT_EQ(r.subheaders[0].submode & cdi_submode::trigger, 0);
    EXPECT_NE(r.subheaders[1].submode & cdi_submode::trigger, 0);
    EXPECT_EQ(r.subheaders[1].submode & cdi_submode::eof, 0);
    EXPECT_NE(r.subheaders[1].submode & cdi_submode::eor, 0);
    EXPECT_EQ(r.subheaders[1].file, 3);
}

/// Refuses streams that collide, bad interleaves and channels, and file number 0.
TEST(CdiPlan, RefusesBadInput) {
    const std::vector<CdiAudioStream> clash{level_c_mono(2, 1), level_c_mono(2, 17)};
    EXPECT_FALSE(plan_cdi_record(clash, {}).ok());
    auto zero = level_c_mono(1);
    zero.interleave = 0;
    EXPECT_FALSE(plan_cdi_record(std::vector<CdiAudioStream>{zero}, {}).ok());
    auto chan = level_c_mono(1);
    chan.channel = 32;
    EXPECT_FALSE(plan_cdi_record(std::vector<CdiAudioStream>{chan}, {}).ok());
    EXPECT_FALSE(plan_cdi_record({}, {}, {.file_number = 0}).ok());
    // Two channels of level C mono, offset by one sector, do not collide.
    auto second = level_c_mono(2, 2);
    second.channel = 1;
    EXPECT_TRUE(plan_cdi_record(std::vector<CdiAudioStream>{level_c_mono(2, 1), second}, {}).ok());
}

}  // namespace
}  // namespace dc::fs
