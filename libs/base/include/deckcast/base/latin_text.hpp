// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Text for old file formats that cannot hold all of Unicode: plain ASCII, and the Windows code page 1252 of the
/// standard PDF fonts.

#include <deckcast/base/types.hpp>

#include <string>
#include <string_view>

namespace dc::text {

/// The result of a conversion to a smaller set of characters.
struct SmallText {
    std::string text;  ///< The text. "?" is in the place of a character that the set does not have.
    usize lost{0};     ///< The number of these characters.
};

/// Gives the letter without its accent for the Latin letters of Western and Central Europe, for example "E" for "É" and
/// "ss" for "ß", and simple forms of typographic marks. Gives an empty text for other characters.
[[nodiscard]] std::string_view ascii_of(u32 code_point) noexcept;

/// Changes UTF-8 to ASCII with ascii_of().
[[nodiscard]] SmallText to_ascii(std::string_view utf8);

/// Changes UTF-8 to the Windows code page 1252. A letter that is not in the code page loses its accent.
[[nodiscard]] SmallText to_cp1252(std::string_view utf8);

}  // namespace dc::text
