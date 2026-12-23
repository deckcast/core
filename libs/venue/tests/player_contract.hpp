// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The tests that each VenuePlayer must pass, so that Floor and Vox obey the kit in the same way. A program derives a
/// PlayerRig for its player and then writes:
///
///   INSTANTIATE_TEST_SUITE_P(Floor, PlayerContract, ::testing::Values(&make_floor_rig));

#include <deckcast/venue/venue_player.hpp>

#include <gtest/gtest.h>

#include <memory>

namespace dc::venue::test {

/// A player with a clock that the test controls.
class PlayerRig {
public:
    /// Destroys the object of the subclass.
    virtual ~PlayerRig() = default;

    /// Gives the player. It is empty at the start.
    [[nodiscard]] virtual VenuePlayer& player() = 0;

    /// Gives a song of 10 seconds that the player can open.
    [[nodiscard]] virtual PlayItem song() = 0;

    /// Lets the player run for a time, faster than the real time if possible.
    virtual void run(s64 ms) = 0;
};

/// Makes a rig.
using MakeRig = std::unique_ptr<PlayerRig> (*)();

/// Runs a test on a new player.
class PlayerContract : public ::testing::TestWithParam<MakeRig> {
protected:
    std::unique_ptr<PlayerRig> rig_ = GetParam()();
    VenuePlayer& player_ = rig_->player();
};

/// Checks the states from an empty player to the end of the song.
TEST_P(PlayerContract, PlaysASongToItsEnd) {
    EXPECT_FALSE(player_.app().empty());
    EXPECT_EQ(player_.position().state, PlayerState::empty);
    EXPECT_FALSE(player_.play().ok());
    ASSERT_TRUE(player_.load(rig_->song()).ok());
    EXPECT_EQ(player_.position().state, PlayerState::ready);
    EXPECT_EQ(player_.position().position_ms, 0);
    rig_->run(1000);
    EXPECT_EQ(player_.position().position_ms, 0);
    ASSERT_TRUE(player_.play().ok());
    rig_->run(4000);
    EXPECT_EQ(player_.position().state, PlayerState::playing);
    EXPECT_NEAR(static_cast<f64>(player_.position().position_ms), 4000.0, 100.0);
    rig_->run(7000);
    EXPECT_EQ(player_.position().state, PlayerState::ended);
}

/// Checks that a part of a song starts and ends at its times. A quiz needs it.
TEST_P(PlayerContract, PlaysAPart) {
    PlayItem item = rig_->song();
    item.from_ms = 3000;
    item.to_ms = 5000;
    ASSERT_TRUE(player_.load(item).ok());
    ASSERT_TRUE(player_.play().ok());
    rig_->run(1000);
    EXPECT_EQ(player_.position().state, PlayerState::playing);
    EXPECT_NEAR(static_cast<f64>(player_.position().position_ms), 4000.0, 100.0);
    rig_->run(1500);
    EXPECT_EQ(player_.position().state, PlayerState::ended);
    item.to_ms = 2000;
    EXPECT_EQ(player_.load(item).error().code, ErrorCode::invalid_argument);
}

/// Checks that a new song does not cut the song that plays.
TEST_P(PlayerContract, RefusesASongWhileItPlays) {
    ASSERT_TRUE(player_.load(rig_->song()).ok());
    ASSERT_TRUE(player_.play().ok());
    rig_->run(1000);
    EXPECT_EQ(player_.load(rig_->song()).error().code, ErrorCode::conflict);
    EXPECT_EQ(player_.position().state, PlayerState::playing);
}

/// Checks that the player is empty after a stop, and after the fade of a stop.
TEST_P(PlayerContract, StopsWithAndWithoutAFade) {
    player_.stop();
    ASSERT_TRUE(player_.load(rig_->song()).ok());
    ASSERT_TRUE(player_.play().ok());
    rig_->run(1000);
    player_.stop(500);
    rig_->run(700);
    EXPECT_EQ(player_.position().state, PlayerState::empty);
    ASSERT_TRUE(player_.load(rig_->song()).ok());
    player_.stop();
    EXPECT_EQ(player_.position().state, PlayerState::empty);
}

/// Checks that the end of one reason does not end a different one.
TEST_P(PlayerContract, KeepsTheReasonsForALowerSound) {
    player_.lower(LowerReason::host_talks, 12.0);
    player_.lower(LowerReason::singer_walks, 6.0);
    EXPECT_EQ(player_.lowered_db(), 12.0);
    player_.restore(LowerReason::host_talks);
    EXPECT_EQ(player_.lowered_db(), 6.0);
    player_.restore(LowerReason::singer_walks);
    EXPECT_EQ(player_.lowered_db(), 0.0);
    player_.lower(LowerReason::quiz, -3.0);
    EXPECT_EQ(player_.lowered_db(), 0.0);
}

}  // namespace dc::venue::test
