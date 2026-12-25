// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/csv.hpp>

#include <array>

namespace dc {

/// A quote in the text becomes two quotes.
std::string csv_field(std::string_view text, char separator) {
    const std::array<char, 4> special{separator, '"', '\r', '\n'};
    const bool quote = text.find_first_of(std::string_view(special.data(), special.size())) != std::string_view::npos ||
                       (!text.empty() && (text.front() == ' ' || text.back() == ' '));
    if (!quote) {
        return std::string(text);
    }
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"') {
            out += '"';
        }
        out += c;
    }
    return out + '"';
}

}  // namespace dc
