// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/learn.hpp>

#include <gtest/gtest.h>

#include <initializer_list>

namespace {

using dc::control::ControlKind;
using dc::control::ControlLearner;
using dc::control::Encoding;
using dc::control::LearnedControl;

/// Gives a learner the values of one CC, and gives the sure result.
std::optional<LearnedControl> learn_cc(std::uint8_t number, std::initializer_list<std::uint8_t> values) {
    ControlLearner learner;
    for (const auto v : values) {
        learner.add(dc::control::control_change(2, number, v));
    }
    return learner.result();
}

/// A note is a button at once, and messages of other channels are ignored after it.
TEST(Learn, NoteAndPitchBend) {
    ControlLearner learner;
    EXPECT_FALSE(learner.result());
    EXPECT_FALSE(learner.finish());
    learner.add({dc::control::MessageType::clock, 0, 0, 0});
    learner.add(dc::control::note_on(4, 60, 127));
    learner.add(dc::control::control_change(5, 1, 1));
    const auto result = learner.result();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->control, (dc::control::ControlId{ControlKind::note, 4, 60}));
    EXPECT_EQ(result->encoding, Encoding::button);
    learner.reset();
    learner.add(dc::control::pitch_bend(0, 100));
    ASSERT_TRUE(learner.result());
    EXPECT_EQ(learner.result()->control.kind, ControlKind::pitch_bend);
    EXPECT_EQ(learner.result()->encoding, Encoding::absolute);
}

/// A CC that gives 127 and 0 is a button. A CC that moves through many values is absolute.
TEST(Learn, ButtonAndFader) {
    EXPECT_EQ(learn_cc(20, {127, 0})->encoding, Encoding::button);
    EXPECT_FALSE(learn_cc(20, {10, 11, 12}));
    const auto fader = learn_cc(7, {60, 61, 62, 63, 64, 65, 66});
    ASSERT_TRUE(fader);
    EXPECT_EQ(fader->control, (dc::control::ControlId{ControlKind::cc, 2, 7}));
    EXPECT_EQ(fader->encoding, Encoding::absolute);
}

/// Encoders turned in both directions give their encoding.
TEST(Learn, Encoders) {
    EXPECT_EQ(learn_cc(16, {1, 1, 2, 1, 127, 127, 126})->encoding, Encoding::relative_twos);
    EXPECT_EQ(learn_cc(16, {65, 65, 66, 65, 63, 63, 62})->encoding, Encoding::relative_offset);
    EXPECT_EQ(learn_cc(16, {1, 1, 2, 1, 65, 65, 66})->encoding, Encoding::relative_sign);
    // One direction only: not sure yet, but finish() gives the best guess.
    EXPECT_FALSE(learn_cc(16, {1, 1, 1, 1, 1, 1, 1}));
    ControlLearner learner;
    for (int i = 0; i < 7; ++i) {
        learner.add(dc::control::control_change(0, 16, 1));
    }
    EXPECT_EQ(learner.finish()->encoding, Encoding::relative_twos);
}

/// CC n then CC n + 32 is a 14-bit control. CC 99, 98 and data entry is an NRPN.
TEST(Learn, FourteenBitAndNrpn) {
    ControlLearner learner;
    learner.add(dc::control::control_change(0, 3, 64));
    learner.add(dc::control::control_change(0, 35, 10));
    ASSERT_TRUE(learner.result());
    EXPECT_EQ(learner.result()->control, (dc::control::ControlId{ControlKind::cc14, 0, 3}));
    learner.reset();
    for (const auto& [n, v] : {std::pair{99, 1}, {98, 2}, {6, 64}, {38, 0}}) {
        learner.add(dc::control::control_change(9, static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(v)));
    }
    ASSERT_TRUE(learner.result());
    EXPECT_EQ(learner.result()->control, (dc::control::ControlId{ControlKind::nrpn, 9, 130}));
    EXPECT_EQ(learner.result()->encoding, Encoding::absolute);
    learner.reset();
    for (const auto& [n, v] : {std::pair{99, 0}, {98, 5}, {96, 0}}) {
        learner.add(dc::control::control_change(9, static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(v)));
    }
    ASSERT_TRUE(learner.result());
    EXPECT_EQ(learner.result()->encoding, Encoding::relative_twos);
}

}  // namespace
