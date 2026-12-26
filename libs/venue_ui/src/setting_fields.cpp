// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "setting_fields.hpp"

#include <deckcast/venue_ui/night_text.hpp>

namespace dc::venue_ui::detail {

/// Uses the same words on the two pages.
void SettingFields::limits(venue::SongLimits& limits) {
    choice<s64>("No song again", limits.no_repeat_ms,
                {{60 * minute_ms, "In 1 hour"}, {120 * minute_ms, "In 2 hours"}, {720 * minute_ms, "In one night"}},
                [](s64 ms) { return "In " + duration_text(ms); });
    choice<s64>(
        "Longest song", limits.longest_ms,
        {{0, "No limit"}, {5 * minute_ms, "5 minutes"}, {7 * minute_ms, "7 minutes"}, {10 * minute_ms, "10 minutes"}},
        [](s64 ms) { return duration_text(ms); });
    check("Same artist not twice in a row", limits.artist_apart);
    check("Stay near the tempo and the key", limits.near_tempo);
}

/// A song with no artist shows only its title.
std::string song_text(const venue::PoolSong& song) {
    return song.artist.empty() ? song.title : song.title + " · " + song.artist;
}

}  // namespace dc::venue_ui::detail
