// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The names of the Akai samplers. The S1000 and S3000 store a name as 12 codes of their own character code: 0 to 9 are
/// the digits, 10 is a space, 11 to 36 are A to Z, then "#", "+", "-" and ".". The S900 stores 10 ASCII characters.
/// The disks (fs/akai.hpp) and the sample files (akai_sample.hpp) use the same names.

#include <deckcast/base/types.hpp>

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace dc::formats {

/// The characters of a name of the S1000 and S3000, and of the S900.
inline constexpr usize kAkaiNameChars = 12;
inline constexpr usize kAkaiS900NameChars = 10;

/// Gives the text of a name in the Akai code, with its spaces. A code outside the table gives "_".
[[nodiscard]] std::string akai_text(std::span<const u8> code);

/// Gives the 12 codes of a name, filled with spaces. Letters become capitals, "_" becomes "-", and another character
/// that the code does not have becomes a space.
[[nodiscard]] std::array<u8, kAkaiNameChars> akai_code(std::string_view name) noexcept;

/// Gives a name for an S900: the first 10 characters, changed as akai_code() does.
[[nodiscard]] std::string akai_ascii_name(std::string_view name);

}  // namespace dc::formats
