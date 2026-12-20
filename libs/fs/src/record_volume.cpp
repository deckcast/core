// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/record_volume.hpp>

#include "text_codec.hpp"

namespace dc::fs::detail {

/// Compares the names with the shared ASCII compare of text_codec.hpp.
bool record_names_match(std::string_view entry_name, std::string_view path_part) noexcept {
    return same_name_ascii(entry_name, path_part);
}

}  // namespace dc::fs::detail
