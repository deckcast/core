// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/night.hpp>

#include "night_test_util.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace {

using namespace dc::venue;
using dc::s64;
using dc::u8;
using dc::venue::test::at;
using dc::venue::test::block;
using dc::venue::test::minute;
using dc::venue::test::moment;

/// Gives a plan with karaoke in Vox for two hours, then a DJ set in Floor for six hours.
NightPlan two_programs() {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {block(1, "vox", 0, 120), block(2, "floor", 120, 480)};
    return plan;
}

/// Gives a done handover between two blocks.
Handover done(HandoverId id, BlockId from, BlockId to) {
    Handover h;
    h.id = id;
    h.from = from;
    h.to = to;
    h.state = HandoverState::done;
    return h;
}

/// Gives the ID of the block that has the room, or 0.
BlockId current(const NightPlan& plan, s64 minutes) {
    const NightBlock* b = plan.current_block(at(minutes));
    return b != nullptr ? b->id : 0;
}

/// Checks that each kind converts to a key and back.
TEST(NightKinds, KeysConvertBothWays) {
    for (u8 i = 0; i <= static_cast<u8>(BlockKind::pause); ++i) {
        const auto kind = static_cast<BlockKind>(i);
        EXPECT_EQ(block_kind_of(key_of(kind)), kind);
    }
    for (u8 i = 0; i <= static_cast<u8>(MomentKind::house_lights); ++i) {
        const auto kind = static_cast<MomentKind>(i);
        EXPECT_EQ(moment_kind_of(key_of(kind)), kind);
    }
    EXPECT_FALSE(block_kind_of("circus").has_value());
    EXPECT_FALSE(moment_kind_of("").has_value());
    EXPECT_EQ(key_of(static_cast<BlockKind>(200)), "other");
}

/// Checks each event in each state.
TEST(HandoverRules, PermitOnlyTheKnownEvents) {
    using E = HandoverEvent;
    using S = HandoverState;
    EXPECT_EQ(next_state(S::requested, E::release), S::released);
    EXPECT_EQ(next_state(S::requested, E::start), std::nullopt);
    EXPECT_EQ(next_state(S::requested, E::take_over), S::done);
    EXPECT_EQ(next_state(S::requested, E::cancel), S::cancelled);
    EXPECT_EQ(next_state(S::released, E::release), std::nullopt);
    EXPECT_EQ(next_state(S::released, E::start), S::done);
    EXPECT_EQ(next_state(S::released, E::take_over), S::done);
    EXPECT_EQ(next_state(S::released, E::cancel), S::cancelled);
    for (const E event : {E::release, E::start, E::take_over, E::cancel}) {
        EXPECT_EQ(next_state(S::done, event), std::nullopt);
        EXPECT_EQ(next_state(S::cancelled, event), std::nullopt);
    }
}

/// Checks that a late singer keeps the room past the planned end, until the handover is done.
TEST(NightPlan, ADifferentProgramWaitsForItsHandover) {
    NightPlan plan = two_programs();
    EXPECT_EQ(current(plan, -1), 0);
    EXPECT_EQ(plan.next_block(at(-1))->id, 1);
    EXPECT_EQ(current(plan, 119), 1);
    EXPECT_EQ(plan.late_ms(at(119)), 0);
    EXPECT_EQ(current(plan, 127), 1);
    EXPECT_EQ(plan.late_ms(at(127)), 7 * minute);
    EXPECT_EQ(plan.next_block(at(127))->id, 2);

    plan.handovers = {done(1, 1, 2)};
    EXPECT_EQ(current(plan, 127), 2);
    EXPECT_EQ(plan.late_ms(at(127)), 0);
    EXPECT_EQ(plan.next_block(at(127)), nullptr);
    EXPECT_EQ(current(plan, 479), 2);
    EXPECT_EQ(current(plan, 480), 0);
}

/// Checks that a requested and a cancelled handover leave the room with the first program.
TEST(NightPlan, OnlyADoneHandoverGivesTheRoom) {
    NightPlan plan = two_programs();
    plan.handovers = {done(1, 1, 2), done(2, 1, 2)};
    plan.handovers[0].state = HandoverState::cancelled;
    plan.handovers[1].state = HandoverState::released;
    EXPECT_EQ(current(plan, 130), 1);
    ASSERT_NE(plan.open_handover(), nullptr);
    EXPECT_EQ(plan.open_handover()->id, 2);
    plan.handovers[1].state = HandoverState::done;
    EXPECT_EQ(plan.open_handover(), nullptr);
}

/// Checks that the same program, and a block with no program, start at their time.
TEST(NightPlan, TheSameProgramNeedsNoHandover) {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {block(1, "vox", 0, 60), block(2, "", 60, 90), block(3, "vox", 90, 120), block(4, "", 120, 150),
                   block(5, "floor", 150, 180)};
    EXPECT_EQ(current(plan, 60), 2);
    EXPECT_EQ(current(plan, 90), 3);
    EXPECT_EQ(current(plan, 120), 4);
    // The pause between the programs does not hide the change of the program.
    EXPECT_EQ(current(plan, 160), 4);
}

/// Checks that a gap keeps the block before it, so that the room always has a program.
TEST(NightPlan, AGapKeepsTheBlockBeforeIt) {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {block(1, "vox", 0, 60), block(2, "vox", 90, 120)};
    EXPECT_EQ(current(plan, 75), 1);
    EXPECT_EQ(plan.late_ms(at(75)), 0);
}

/// Checks that a handover can jump over a block that nobody played.
TEST(NightPlan, AHandoverCanSkipABlock) {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {block(1, "vox", 0, 60), block(2, "floor", 60, 90), block(3, "roll", 90, 120)};
    plan.handovers = {done(1, 1, 3)};
    EXPECT_EQ(current(plan, 70), 1);
    EXPECT_EQ(current(plan, 95), 3);
}

/// Checks a plan with no blocks.
TEST(NightPlan, AnEmptyPlanHasNoBlock) {
    const NightPlan plan;
    EXPECT_EQ(plan.current_block(0), nullptr);
    EXPECT_EQ(plan.next_block(0), nullptr);
    EXPECT_EQ(plan.late_ms(0), 0);
    EXPECT_TRUE(plan.problems().empty());
}

/// Checks which moments a program must do.
TEST(NightPlan, DueMomentsAreForTheProgram) {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.moments = {moment(3, "floor", 90), moment(1, "vox", 30), moment(2, "", 60), moment(4, "vox", 40)};
    plan.moments[3].state = MomentState::skipped;
    plan.sort();
    EXPECT_TRUE(plan.due_moments(at(29), "vox").empty());
    ASSERT_EQ(plan.due_moments(at(120), "vox").size(), 2U);
    EXPECT_EQ(plan.due_moments(at(120), "vox")[0]->id, 1);
    EXPECT_EQ(plan.due_moments(at(120), "vox")[1]->id, 2);
    EXPECT_EQ(plan.due_moments(at(90), "floor").size(), 2U);
}

/// Checks that a good plan has no problems, and that each problem is found with its length.
TEST(NightPlan, FindsProblems) {
    using Kind = PlanProblem::Kind;
    EXPECT_TRUE(two_programs().problems().empty());

    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {block(1, "vox", -10, 60), block(2, "vox", 50, 90), block(3, "vox", 95, 95),
                   block(4, "floor", 100, 500)};
    plan.moments = {moment(9, "", 485)};
    const auto found = plan.problems();
    ASSERT_EQ(found.size(), 6U);
    const PlanProblem expected[] = {{Kind::outside_night, 1, 10 * minute},
                                    {Kind::overlap, 2, 10 * minute},
                                    {Kind::empty_block, 3, 0},
                                    {Kind::gap, 4, 10 * minute},
                                    {Kind::outside_night, 4, 20 * minute},
                                    {Kind::moment_outside, 9, 5 * minute}};
    for (dc::usize i = 0; i < found.size(); ++i) {
        EXPECT_EQ(found[i].kind, expected[i].kind) << i;
        EXPECT_EQ(found[i].row, expected[i].row) << i;
        EXPECT_EQ(found[i].size_ms, expected[i].size_ms) << i;
    }
}

/// Checks that a short block in a long block does not hide a second overlap.
TEST(NightPlan, FindsEachOverlapOfALongBlock) {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {block(1, "vox", 0, 120), block(2, "vox", 30, 40), block(3, "vox", 60, 180)};
    const auto found = plan.problems();
    ASSERT_EQ(found.size(), 2U);
    EXPECT_EQ(found[0].size_ms, 10 * minute);
    EXPECT_EQ(found[1].size_ms, 60 * minute);
}

/// Checks that a night across midnight and across a daylight saving change keeps the real lengths: the local clock
/// jumps at 01:00 UTC, but no block becomes shorter.
TEST(NightPlan, DaylightSavingDoesNotChangeTheLengths) {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {block(1, "floor", 0, 300), block(2, "floor", 300, 480)};  // The change is at minute 300.
    EXPECT_EQ(current(plan, 299), 1);
    EXPECT_EQ(current(plan, 300), 2);
    EXPECT_EQ(current(plan, 479), 2);
    EXPECT_TRUE(plan.problems().empty());
}

}  // namespace
