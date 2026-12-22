// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rules of SACD text that the rules check and the image writer share, for the source files of dc_sacd.

#include <deckcast/base/types.hpp>
#include <deckcast/sacd/project.hpp>

namespace dc::sacd {

/// Tells if a character set has two bytes for each character.
constexpr bool is_two_byte(CharacterSet charset) noexcept {
    return charset == CharacterSet::japanese || charset == CharacterSet::korean ||
           charset == CharacterSet::chinese_gb || charset == CharacterSet::chinese_big5;
}

/// Gives the zero bytes that end a text: one, or two for a character set of two bytes.
constexpr usize terminator_bytes(CharacterSet charset) noexcept {
    return is_two_byte(charset) ? 2 : 1;
}

/// Tells if the text of a TOC cannot hold a character: a control character or DEL. The escape character is good in
/// the character set with escape codes.
constexpr bool is_bad_control(u32 cp, CharacterSet charset) noexcept {
    return (cp < 0x20 && !(cp == 0x1B && charset == CharacterSet::latin1_escape)) || cp == 0x7F;
}

/// Gives the bytes of a text item in the track text: the type, a space, the text, its zero bytes, and padding to a
/// multiple of 4.
constexpr usize track_item_bytes(usize text_bytes, CharacterSet charset) noexcept {
    return (2 + text_bytes + terminator_bytes(charset) + 3) / 4 * 4;
}

}  // namespace dc::sacd
