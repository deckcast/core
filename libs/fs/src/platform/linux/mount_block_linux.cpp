// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "../../mount_block_internal.hpp"

#include <unistd.h>

namespace dc::fs {

namespace {

/// Tells if the commands must run through pkexec: the options ask for it and the process is not root.
bool use_pkexec(const MountBlockOptions& options) noexcept {
    return options.elevate && geteuid() != 0;
}

}  // namespace

/// Gives true: Linux has udev.
bool can_block_mounts() noexcept {
    return true;
}

/// Starts the udev method.
Result<std::unique_ptr<MountBlock>> start_mount_block(const MountBlockOptions& options) {
    return detail::start_udev_block(options.rules_dir, use_pkexec(options), detail::runner_of(options));
}

/// Removes the udev rule that the restore data names.
Result<void> restore_mount_block(std::string_view restore_data, const MountBlockOptions& options) {
    return detail::restore_from_data(restore_data, detail::WindowsPrograms{}, use_pkexec(options),
                                     detail::runner_of(options));
}

}  // namespace dc::fs
