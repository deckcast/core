// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/removable_drive.hpp>

namespace dc::fs {

/// Gives no drives: this system has no back end.
std::vector<RemovableDrive> list_removable_drives() {
    return {};
}

/// Fails: this system has no back end.
Result<std::unique_ptr<RawDrive>> open_removable_drive(const std::string& device, DriveAccess /*access*/) {
    return fail(ErrorCode::unsupported, "Removable drives are not supported on this system: " + device);
}

}  // namespace dc::fs
