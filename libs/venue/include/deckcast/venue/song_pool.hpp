// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The songs from which filler music and guest mode take the next song, with an index of the tempo.

#include <deckcast/base/types.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dc::venue {

/// A place on the wheel of keys (the Camelot numbers). Keys that are near each other mix well.
struct WheelKey {
    s32 number{0};      ///< The number from 1 to 12, or 0 when the key is not known.
    bool minor{false};  ///< True for a minor key.

    /// Tells if two keys mix well: the same key, one step on the wheel, or the relative key. A key that is not known
    /// mixes with no key.
    [[nodiscard]] bool mixes_with(const WheelKey& other) const noexcept;
};

/// A song of the library with the values that the choice needs. The program fills it from a crate or a smart list.
struct PoolSong {
    s64 track{0};        ///< The track in the library.
    std::string title;   ///< The title.
    std::string artist;  ///< The artist.
    s64 length_ms{0};    ///< The length, or 0 when it is not known.
    f64 bpm{0.0};        ///< The tempo in beats per minute, or 0 when it is not known.
    WheelKey key;        ///< The key.
    s64 start_ms{0};     ///< Where the song starts, for example at its chorus.
};

/// Songs that do not change. The order of the index is the tempo, in which 70, 140 and 280 BPM are the same, because
/// their beats match.
class SongPool {
public:
    /// Makes an empty pool.
    SongPool() = default;

    /// Makes the index. Songs with no track, and a second song with the same track, are left out.
    explicit SongPool(std::vector<PoolSong> songs);

    /// Gives the songs in the order of the index. The songs with no tempo are last.
    [[nodiscard]] const std::vector<PoolSong>& songs() const noexcept { return songs_; }

    /// Finds a track, or gives nullptr.
    [[nodiscard]] const PoolSong* find(s64 track) const noexcept;

    /// Calls a function for each song, the nearest tempo first, until it gives false. The songs with no tempo are last.
    /// The tempo must be more than 0.
    void visit_near(f64 bpm, const std::function<bool(const PoolSong&)>& visit) const;

    /// Calls a function for each song in the order of the index, from a given song on and around the end, until it
    /// gives false.
    void visit_from(usize first, const std::function<bool(const PoolSong&)>& visit) const;

    /// Gives the difference between two tempos in octaves, from 0 to 0.5. Half and double tempo have no difference.
    [[nodiscard]] static f64 tempo_distance(f64 first_bpm, f64 second_bpm) noexcept;

private:
    std::vector<PoolSong> songs_;
    std::vector<f64> places_;  ///< The place of each song with a tempo in its octave, from 0 to 1, in rising order.
    std::unordered_map<s64, usize> by_track_;
};

}  // namespace dc::venue
