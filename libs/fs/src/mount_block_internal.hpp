// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The mount block methods that use programs of the system (diskpart and reg on Windows, sh and udevadm on Linux).
/// They are in the portable code, so that tests on all systems can run them with a fake ProcessRunner. The platform
/// files choose the method and the paths of the programs.

#include <deckcast/fs/mount_block.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::detail {

/// The paths of the Windows programs that the diskpart method runs.
struct WindowsPrograms {
    std::string diskpart{"diskpart.exe"};  ///< diskpart.exe in the system folder.
    std::string reg{"reg.exe"};            ///< reg.exe in the system folder.
};

/// The mount settings of Windows that the diskpart method changes.
struct WindowsMountState {
    std::string san_policy;            ///< The SAN policy, for example "OnlineAll".
    bool automount{true};              ///< Automatic mounting of new volumes.
    std::optional<u32> write_protect;  ///< The StorageDevicePolicies WriteProtect value. Empty: no value.
};

/// Reads the SAN policy and the automount state from the output of the diskpart commands "san" and "automount".
[[nodiscard]] Result<WindowsMountState> parse_diskpart_state(std::string_view output);

/// Reads the WriteProtect value from the output of "reg query". Empty when the output has no value.
[[nodiscard]] std::optional<u32> parse_write_protect(std::string_view output);

/// Gives the restore data of a Windows state, for example "diskpart san=OnlineAll automount=1 write_protect=-".
[[nodiscard]] std::string windows_restore_data(const WindowsMountState& state);

/// Reads the restore data of a Windows state. Empty when the text is not Windows restore data.
[[nodiscard]] std::optional<WindowsMountState> parse_windows_restore_data(std::string_view data);

/// Starts the diskpart method: it reads the settings, then sets the SAN policy OfflineAll, disables automatic
/// mounting and sets WriteProtect to 1.
[[nodiscard]] Result<std::unique_ptr<MountBlock>> start_windows_block(const WindowsPrograms& programs,
                                                                      const ProcessRunner& runner);

/// Puts back Windows settings.
[[nodiscard]] Result<void> apply_windows_state(const WindowsPrograms& programs, const ProcessRunner& runner,
                                               const WindowsMountState& state);

/// The file name of the udev rule.
inline constexpr std::string_view udev_rule_name = "99-deckcast-forensic.rules";

/// Gives the text of the udev rule.
[[nodiscard]] std::string udev_rule_text();

/// Starts the udev method: it writes the rule into the folder and reloads the rules of udev. With pkexec true it
/// runs the commands through pkexec.
[[nodiscard]] Result<std::unique_ptr<MountBlock>> start_udev_block(const std::string& rules_dir, bool pkexec,
                                                                   const ProcessRunner& runner);

/// Removes the udev rule from the folder and reloads the rules of udev.
[[nodiscard]] Result<void> remove_udev_rule(const std::string& rules_dir, bool pkexec, const ProcessRunner& runner);

/// Puts back the settings of the system from restore data: Windows data with the programs, udev data ("udev
/// FOLDER") with pkexec when it is true. Empty data does nothing. Other data fails with invalid_argument.
[[nodiscard]] Result<void> restore_from_data(std::string_view data, const WindowsPrograms& programs, bool pkexec,
                                             const ProcessRunner& runner);

/// Gives the runner of the options, or run_process() when it has none.
[[nodiscard]] ProcessRunner runner_of(const MountBlockOptions& options);

}  // namespace dc::fs::detail
