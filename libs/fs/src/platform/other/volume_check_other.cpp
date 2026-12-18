// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/removable_drive.hpp>

namespace dc::fs {

/// Gives false: chkdsk is a program of Windows.
bool can_check_removable_volumes() noexcept {
    return false;
}

/// Fails: chkdsk is a program of Windows.
Result<VolumeCheckReport> check_removable_volume(const std::string& device, u64 /*offset*/) {
    return fail(ErrorCode::unsupported,
                "chkdsk runs only on Windows. Check the volume of " + device + " on a Windows computer");
}

}  // namespace dc::fs
