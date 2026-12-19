// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "../../mount_block_internal.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <string>

namespace dc::fs {

namespace {

/// Gives the paths of diskpart.exe and reg.exe in the system folder, so that a program of the same name in the
/// current folder or in PATH does not run with administrator rights.
Result<detail::WindowsPrograms> system_programs() {
    std::array<char, MAX_PATH> folder{};
    const UINT n = GetSystemDirectoryA(folder.data(), static_cast<UINT>(folder.size()));
    if (n == 0 || n >= folder.size()) {
        return fail(ErrorCode::io, "Cannot find the system folder of Windows");
    }
    const std::string system(folder.data(), n);
    return detail::WindowsPrograms{system + "\\diskpart.exe", system + "\\reg.exe"};
}

}  // namespace

/// Gives true: Windows has diskpart and reg.
bool can_block_mounts() noexcept {
    return true;
}

/// Starts the diskpart method with the programs of the system folder.
Result<std::unique_ptr<MountBlock>> start_mount_block(const MountBlockOptions& options) {
    auto programs = system_programs();
    if (!programs.ok()) {
        return programs.error();
    }
    return detail::start_windows_block(programs.value(), detail::runner_of(options));
}

/// Puts back the settings with the programs of the system folder.
Result<void> restore_mount_block(std::string_view restore_data, const MountBlockOptions& options) {
    auto programs = system_programs();
    if (!programs.ok()) {
        return programs.error();
    }
    return detail::restore_from_data(restore_data, programs.value(), false, detail::runner_of(options));
}

}  // namespace dc::fs
