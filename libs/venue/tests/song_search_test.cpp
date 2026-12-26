// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/song_search.hpp>

#include "pool_test_util.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using namespace dc::venue;

/// Makes a song with a title and an artist.
PoolSong song(dc::s64 track, const char* title, const char* artist) {
    PoolSong s = dc::venue::test::pool_song(track, 0.0, artist);
    s.title = title;
    return s;
}

/// Checks the words, the order and the limit.
TEST(SongSearch, FindsAllTheWords) {
    const SongPool pool(
        {song(1, "Killer Queen", "Queen"), song(2, "Dancing Queen", "ABBA"), song(3, "Waterloo", "ABBA")});
    const SongSearch search(pool);
    const auto tracks = [&](std::string_view text, dc::usize limit = 10) {
        std::string found;
        for (const PoolSong* s : search.find(text, limit)) {
            found += std::to_string(s->track);
        }
        return found;
    };
    EXPECT_EQ(tracks(""), "213");
    EXPECT_EQ(tracks("QUEEN"), "21");
    EXPECT_EQ(tracks(" abba  dan "), "2");
    EXPECT_EQ(tracks("queen", 1), "2");
    EXPECT_EQ(tracks("queen waterloo"), "");
}

}  // namespace
