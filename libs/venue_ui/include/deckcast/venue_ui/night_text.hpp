// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The texts of the screens of a night: times on the clock of the venue, and the names of the kinds and the states.

#include <deckcast/app/wall_clock.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/night.hpp>

#include <string>
#include <string_view>

namespace dc::venue_ui {

using VenueClock = app::WallClock;  ///< The clock on the wall of the venue.
using app::duration_text;

/// Gives the name of a program for people, for example "Vox". An empty text gives "Any program".
[[nodiscard]] std::string program_name(std::string_view app);

/// Gives the name of a kind of block, for example "DJ set".
[[nodiscard]] const char* name_of(venue::BlockKind kind) noexcept;

/// Gives the name of a kind of moment, for example "Sign-up opens".
[[nodiscard]] const char* name_of(venue::MomentKind kind) noexcept;

/// Gives the name of a state, for example "waiting".
[[nodiscard]] const char* name_of(venue::MomentState state) noexcept;

/// Gives the title of a block, or the name of its kind when it has no title.
[[nodiscard]] std::string title_of(const venue::NightBlock& block);

/// Gives one sentence on the state of the night, for example "On time. Quiz starts in 48 min."
[[nodiscard]] std::string status_text(const venue::NightPlan& plan, s64 now_ms, const VenueClock& clock);

/// Gives one sentence for the first problem of the plan, or an empty text when the plan has none.
[[nodiscard]] std::string problem_text(const venue::NightPlan& plan, const VenueClock& clock);

}  // namespace dc::venue_ui
