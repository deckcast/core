// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/mount_block.hpp>

namespace dc::fs {

/// Gives false: this system has no mount block method.
bool can_block_mounts() noexcept {
    return false;
}

/// Fails: this system has no mount block method.
Result<std::unique_ptr<MountBlock>> start_mount_block(const MountBlockOptions& /*options*/) {
    return fail(ErrorCode::unsupported, "This system cannot stop the mounts of drives");
}

/// Does nothing for empty data, else fails: this system has no mount block method.
Result<void> restore_mount_block(std::string_view restore_data, const MountBlockOptions& /*options*/) {
    if (restore_data.empty()) {
        return {};
    }
    return fail(ErrorCode::unsupported, "This system cannot stop the mounts of drives");
}

}  // namespace dc::fs
