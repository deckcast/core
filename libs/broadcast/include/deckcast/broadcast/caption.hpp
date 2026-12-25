// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The captions of a program: the division of a text into lines that a person can read, and the caption files for the
/// web. The text comes from a script, from a person or from speech recognition.

#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// One caption on the screen.
struct Caption {
    s64 starts_ms{0};  ///< The start.
    s64 ends_ms{0};    ///< The end.
    std::string text;  ///< The text in UTF-8. A line feed divides the lines.

    friend bool operator==(const Caption&, const Caption&) = default;
};

/// The limits of a caption.
struct CaptionRules {
    usize max_chars{32};  ///< The largest number of characters in one line. 32 is the limit of CEA-608.
    usize max_lines{2};   ///< The largest number of lines.
};

/// Divides a text into captions, and divides the time by the number of characters. A line ends between two words. Only
/// a word that is longer than a line is divided.
/// @param text       The text. Each space, tab and line feed divides two words.
/// @param starts_ms  The start of the first caption.
/// @param ends_ms    The end of the last caption.
/// @param rules      The limits. A limit of 0 is 1.
[[nodiscard]] std::vector<Caption> split_captions(std::string_view text, s64 starts_ms, s64 ends_ms,
                                                  const CaptionRules& rules = {});

/// Makes a WebVTT file. A caption that ends before the origin is left out.
/// @param captions   The captions in the order of their start.
/// @param origin_ms  The time that is 0 in the file.
[[nodiscard]] std::string to_webvtt(std::span<const Caption> captions, s64 origin_ms = 0);

/// Makes a SubRip (SRT) file. A caption that ends before the origin is left out.
/// @param captions   The captions in the order of their start.
/// @param origin_ms  The time that is 0 in the file.
[[nodiscard]] std::string to_srt(std::span<const Caption> captions, s64 origin_ms = 0);

}  // namespace dc::broadcast
