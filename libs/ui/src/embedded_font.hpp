// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The bytes of the built-in font, made at build time from fonts/Archivo-Variable.ttf.

#include <cstddef>

namespace dc::ui::detail {

extern const unsigned char archivo_ttf[];   ///< The bytes of the Archivo font file.
extern const std::size_t archivo_ttf_size;  ///< The number of bytes in archivo_ttf.

}  // namespace dc::ui::detail
