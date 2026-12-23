// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A player with no sound and a clock that the test controls.

#include <deckcast/venue/venue_player.hpp>

#include <algorithm>
#include <string_view>

namespace dc::venue::test {

/// Plays songs of 10 seconds. A song with the title "broken" does not open, and the title "stuck" does not start.
class FakePlayer final : public VenuePlayer {
public:
    /// Takes the name of the program.
    explicit FakePlayer(std::string_view app) : VenuePlayer(app) {}

    /// Moves the clock on.
    void run(s64 ms) {
        if (at_.state != PlayerState::playing) {
            return;
        }
        at_.position_ms = std::min(at_.position_ms + ms, end_ms_);
        if (fade_ms_ >= 0 && (fade_ms_ -= ms) <= 0) {
            at_ = {};
        } else if (at_.position_ms == end_ms_) {
            at_.state = PlayerState::ended;
        }
    }

    int lower_calls{0};  ///< The number of calls of do_lower().

protected:
    /// Puts the clock at the start of the part.
    Result<void> do_load(const PlayItem& item) override {
        if (item.title == "broken") {
            return fail(ErrorCode::io, "The file does not open.");
        }
        stuck_ = item.title == "stuck";
        end_ms_ = item.to_ms != 0 ? item.to_ms : length_ms;
        at_ = {PlayerState::ready, item.from_ms, length_ms, 1.0};
        fade_ms_ = -1;
        return {};
    }

    /// Starts the clock.
    Result<void> do_play() override {
        if (stuck_) {
            return fail(ErrorCode::io, "The sound device does not start.");
        }
        at_.state = PlayerState::playing;
        return {};
    }

    /// Removes the song now, or lets the clock do it.
    void do_stop(s64 fade_ms) override {
        fade_ms_ = fade_ms;
        if (fade_ms == 0 || at_.state != PlayerState::playing) {
            at_ = {};
        }
    }

    /// Counts the calls.
    void do_lower(f64 /*by_db*/) override { ++lower_calls; }

    /// Gives the clock.
    PlayPosition do_position() const override { return at_; }

private:
    static constexpr s64 length_ms = 10'000;

    PlayPosition at_;
    s64 end_ms_{0};
    s64 fade_ms_{-1};  ///< The rest of the fade, or a negative value for no fade.
    bool stuck_{false};
};

}  // namespace dc::venue::test
