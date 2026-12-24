// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "fake_player.hpp"
#include "player_contract.hpp"

#include <gtest/gtest.h>

#include <memory>

namespace dc::venue::test {

namespace {

/// The rig of the fake player.
class FakeRig final : public PlayerRig {
public:
    /// Gives the player.
    VenuePlayer& player() override { return player_; }

    /// Gives a song with a title.
    PlayItem song() override {
        PlayItem item;
        item.title = "Song";
        return item;
    }

    /// Moves the clock of the player on.
    void run(s64 ms) override { player_.run(ms); }

private:
    FakePlayer player_{"test"};
};

/// Makes a rig with the fake player.
std::unique_ptr<PlayerRig> make_fake_rig() {
    return std::make_unique<FakeRig>();
}

/// Checks that the subclass gets a call only when the sound changes.
TEST(VenuePlayer, CallsTheSubclassOnlyForAChange) {
    FakePlayer player("vox");
    player.lower(LowerReason::host_talks, 12.0);
    player.lower(LowerReason::quiz, 6.0);
    player.lower(LowerReason::host_talks, 12.0);
    player.restore(LowerReason::handover);
    EXPECT_EQ(player.lower_calls, 1);
}

}  // namespace

INSTANTIATE_TEST_SUITE_P(Fake, PlayerContract, ::testing::Values(&make_fake_rig));

}  // namespace dc::venue::test
