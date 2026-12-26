// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/word_filter.hpp>

#include <deckcast/base/latin_text.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <utility>

namespace dc::text {

namespace {

/// Gives the text in small letters without accents, with one space between two words and at each end. Then a search
/// finds only full words. Letters that are not Latin stay as they are.
std::string compare_form(std::string_view text) {
    std::string out = " ";
    for (usize i = 0; i < text.size();) {
        const u32 cp = next_code_point(text, i);
        const std::string_view simple = cp >= 0x80 ? ascii_of(cp) : std::string_view();
        if (cp >= 0x80 && simple.empty()) {
            put_utf8(out, cp);
            continue;
        }
        const auto ascii = static_cast<char>(cp < 0x80 ? cp : 0);
        for (const char c : cp < 0x80 ? std::string_view(&ascii, 1) : simple) {
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                out += c;
            } else if (c >= 'A' && c <= 'Z') {
                out += static_cast<char>(c - 'A' + 'a');
            } else if (out.back() != ' ') {
                out += ' ';
            }
        }
    }
    return out.back() == ' ' ? out : out + ' ';
}

}  // namespace

/// Changes the words one time, because the texts are many.
WordFilter::WordFilter(const std::vector<std::string>& words) {
    for (const std::string& word : words) {
        if (std::string form = compare_form(word); form != " ") {
            words_.push_back(std::move(form));
        }
    }
}

/// With no words, it does not change the text.
bool WordFilter::finds(std::string_view text) const {
    if (words_.empty()) {
        return false;
    }
    const std::string form = compare_form(text);
    return std::any_of(words_.begin(), words_.end(),
                       [&form](const std::string& word) { return form.find(word) != std::string::npos; });
}

/// Compares in small letters.
bool has_link(std::string_view text) {
    const std::string lower = ascii_lower(text);
    return lower.find("://") != std::string::npos || lower.find("www.") != std::string::npos;
}

}  // namespace dc::text
