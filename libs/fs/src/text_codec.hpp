// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The text helpers of dc_base (deckcast/base/text.hpp) in the namespace of the library sources. A reader or a writer
/// must not make its own copy of these helpers.

#include <deckcast/base/text.hpp>

namespace dc::fs::detail {

using text::ascii_lower;
using text::ascii_upper;
using text::for_each_utf16_unit;
using text::kReplacementChar;
using text::next_code_point;
using text::next_utf16;
using text::put_utf8;
using text::same_name_ascii;
using text::trim;
using text::utf16_bytes_to_utf8;
using text::utf16_to_utf8;
using text::utf8_to_utf16;
using text::utf8_to_utf16le;

}  // namespace dc::fs::detail
