// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Synthetic song pools for the tests and the benchmarks of dc_venue.

#include <deckcast/venue/song_pool.hpp>

#include <random>
#include <string>
#include <utility>
#include <vector>

namespace dc::venue::test {

/// Gives a song with a tempo. The title is the number of the track.
inline PoolSong pool_song(s64 track, f64 bpm = 0.0, std::string artist = {}) {
    PoolSong song;
    song.track = track;
    song.title = std::to_string(track);
    song.artist = std::move(artist);
    song.length_ms = 200'000;
    song.bpm = bpm;
    return song;
}

/// Gives n songs from 60 to 180 BPM with all the keys, and about five songs for each artist. The same n gives the same
/// songs. The numbers of std::mt19937 are the same on all platforms.
inline std::vector<PoolSong> random_songs(usize n) {
    std::mt19937 random(static_cast<u32>(n));
    std::vector<PoolSong> songs;
    songs.reserve(n);
    for (usize i = 0; i < n; ++i) {
        PoolSong song = pool_song(static_cast<s64>(i) + 1, 60.0 + static_cast<f64>(random() % 1200) / 10.0,
                                  "Artist " + std::to_string(random() % (n / 5 + 1)));
        song.key = {static_cast<s32>(random() % 12) + 1, random() % 2 == 0};
        songs.push_back(std::move(song));
    }
    return songs;
}

}  // namespace dc::venue::test
