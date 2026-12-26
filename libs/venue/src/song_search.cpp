// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/song_search.hpp>

#include <deckcast/base/text.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue {

namespace {

/// Tells if a text has each of the words.
bool has_words(std::string_view text, const std::vector<std::string>& words) {
    return std::ranges::all_of(words, [&](const std::string& w) { return text.find(w) != std::string_view::npos; });
}

/// Gives the words of a text in lower case.
std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text) {
        if (!text::is_trim_space(c)) {
            word.push_back(text::ascii_lower(c));
        } else if (!word.empty()) {
            words.push_back(std::exchange(word, {}));
        }
    }
    if (!word.empty()) {
        words.push_back(std::move(word));
    }
    return words;
}

}  // namespace

/// Makes the texts one time, because a guest searches with each letter.
SongSearch::SongSearch(const SongPool& pool) {
    entries_.reserve(pool.songs().size());
    for (const PoolSong& song : pool.songs()) {
        entries_.push_back({&song, text::ascii_lower(song.title + "\n" + song.artist)});
    }
    std::ranges::sort(entries_, {}, &Entry::key);
}

/// Stops at the limit, because a guest types more letters and does not scroll far.
std::vector<const PoolSong*> SongSearch::find(std::string_view text, usize limit) const {
    const std::vector<std::string> words = words_of(text);
    std::vector<const PoolSong*> found;
    for (const Entry& e : entries_) {
        if (found.size() == limit) {
            break;
        }
        if (has_words(e.key, words)) {
            found.push_back(e.song);
        }
    }
    return found;
}

}  // namespace dc::venue
