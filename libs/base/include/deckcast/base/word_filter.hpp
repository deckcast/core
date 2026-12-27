// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Finds blocked words and links in the texts that people outside send, for example listeners and guests.

#include <string>
#include <string_view>
#include <vector>

namespace dc::text {

/// Finds the words of a list in a text. It finds only full words and full groups of words. The case, the accents and
/// the signs between the words are not important. Make one object, and use it for many texts.
class WordFilter {
public:
    /// Makes a filter that finds nothing.
    WordFilter() = default;

    /// Prepares the words. A word with no letters and no numbers has no effect.
    explicit WordFilter(const std::vector<std::string>& words);

    /// Tells if a text has a word of the list.
    [[nodiscard]] bool finds(std::string_view text) const;

private:
    std::vector<std::string> words_;  ///< The words in the form of the compare.
};

/// Tells if a text has the start of a web address: "://" or "www.".
[[nodiscard]] bool has_link(std::string_view text);

}  // namespace dc::text
