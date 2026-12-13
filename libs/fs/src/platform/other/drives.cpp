// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Systems with no drive list: list_drives() gives ErrorCode::unsupported.

#include <deckcast/fs/drives.hpp>

namespace dc::fs {

/// Gives ErrorCode::unsupported: this system has no drive list in core.
Result<std::vector<Drive>> list_drives() {
    return fail(ErrorCode::unsupported, "The drive list is not available on this system");
}

}  // namespace dc::fs
