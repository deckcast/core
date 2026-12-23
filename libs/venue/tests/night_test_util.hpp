// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_venue tests: short names for times, and a sample night.

#include <deckcast/venue/night.hpp>

namespace dc::venue::test {

/// One minute in milliseconds.
inline constexpr s64 minute = 60'000;

/// 2026-03-28 20:00 UTC, the night of a daylight saving change in Europe (at 01:00 UTC, five hours later).
inline constexpr s64 evening = 1'774'728'000'000;

/// Gives a time in minutes after the start of the sample night.
constexpr s64 at(s64 minutes) noexcept {
    return evening + minutes * minute;
}

/// Gives a sample night of eight hours, which goes past midnight.
inline Night sample_night() {
    return {0, "Friday Night", "The Anchor", at(0), at(480)};
}

/// Gives a block with times in minutes after the start of the night.
inline NightBlock block(BlockId id, const char* app, s64 from, s64 to, BlockKind kind = BlockKind::other) {
    return {id, 1, kind, app, "Block", "", at(from), at(to)};
}

/// Gives a moment with its time in minutes after the start of the night.
inline NightMoment moment(MomentId id, const char* app, s64 minutes, MomentKind kind = MomentKind::message) {
    return {id, 1, kind, app, "Moment", at(minutes), MomentState::waiting};
}

}  // namespace dc::venue::test
