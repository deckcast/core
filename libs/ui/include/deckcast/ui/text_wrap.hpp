// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Line wrapping: it breaks a UTF-8 text into lines that fit in a width.

#include <cstddef>
#include <string_view>
#include <vector>

#include <deckcast/ui/font.hpp>

namespace dc::ui {

/// One line of wrapped text, as byte offsets in the text.
struct TextLine {
    std::size_t begin{0};  ///< The first byte of the line.
    std::size_t end{0};    ///< The byte after the last character, without the spaces or the line break after it.
    std::size_t next{0};   ///< The first byte of the next line. It is the text size for the last line.
    float width{0};        ///< The width of the characters from begin to end, in logical pixels.
};

/// Breaks a text into lines that fit in max_width.
///
/// A line feed always starts a new line. Other lines break after a space or a hyphen. A word that is wider than
/// max_width breaks between two glyph clusters. Spaces at the end of a line do not count in its width.
/// The result has at least one line: an empty text gives one empty line, and a text that ends with a line feed
/// ends with an empty line.
[[nodiscard]] std::vector<TextLine> wrap_text(Font& font, std::string_view text, const TextStyle& style,
                                              float max_width);

/// Gives the distance between the baselines of two lines of wrapped text in a style.
[[nodiscard]] float line_height(const TextStyle& style) noexcept;

}  // namespace dc::ui
