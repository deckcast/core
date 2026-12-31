// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The text of fixed fields and names in the headers of game discs.

#include <deckcast/base/types.hpp>

#include <span>
#include <string>

namespace dc::fs::detail {

/// Gives the text of a fixed field. The text stops at the first NUL. Spaces at the start and the end are removed, and
/// runs of spaces become one space. A byte that is not printable ASCII becomes "_".
/// @param field The bytes of the field.
[[nodiscard]] std::string field_text(std::span<const u8> field);

/// Gives a file name in UTF-8. The name stops at the first NUL. A byte above 7Fh is read as Latin-1, and a control
/// character or "/" becomes "_".
/// @param field The bytes of the name.
[[nodiscard]] std::string file_name_text(std::span<const u8> field);

}  // namespace dc::fs::detail
