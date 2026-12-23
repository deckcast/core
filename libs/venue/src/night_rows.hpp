// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads the rows of the nights. Internal to dc_venue.

#include <deckcast/db/connection.hpp>
#include <deckcast/venue/night.hpp>

namespace dc::venue::detail {

/// Reads a night from five columns, from a first column: id, title, venue_name, starts_ms, ends_ms.
[[nodiscard]] inline Night read_night_at(const db::Statement& s, int first) {
    return {s.column_int(first), s.column_text(first + 1), s.column_text(first + 2), s.column_int(first + 3),
            s.column_int(first + 4)};
}

/// Reads a night from the first five columns.
[[nodiscard]] inline Night read_night(const db::Statement& s) {
    return read_night_at(s, 0);
}

}  // namespace dc::venue::detail
