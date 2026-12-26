// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The search in the songs that guests can select, for the screen of guest mode and for the guest page.

#include <deckcast/base/types.hpp>
#include <deckcast/venue/song_pool.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace dc::venue {

/// Finds the songs of a pool with all the words of a text in the title or the artist. The pool must not change and must
/// live longer than this object. More than one thread can search at the same time.
class SongSearch {
public:
    /// Makes the texts of the search, in the order of the titles.
    explicit SongSearch(const SongPool& pool);

    /// Gives the songs in the order of their titles. An empty text finds all the songs.
    /// @param text   The words, in upper or lower case. A part of a word is sufficient.
    /// @param limit  The largest number of songs.
    [[nodiscard]] std::vector<const PoolSong*> find(std::string_view text, usize limit) const;

private:
    /// One song with the text for the search.
    struct Entry {
        const PoolSong* song;  ///< The song in the pool.
        std::string key;       ///< The title and the artist in lower case.
    };

    std::vector<Entry> entries_;
};

}  // namespace dc::venue
