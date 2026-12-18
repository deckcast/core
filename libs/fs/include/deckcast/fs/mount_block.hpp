// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Mount block: stops the system from mounting drives that are connected while the block is active, for forensic
/// work. start_mount_block() starts the block with the method of the system:
/// - Windows: the SAN policy OfflineAll, no automatic mounting of new volumes (diskpart), and the write protection
///   of USB storage (the StorageDevicePolicies registry value). Needs administrator rights.
/// - Linux: a udev rule in /run/udev/rules.d that tells udisks to ignore USB drives and memory cards. Needs root
///   rights (pkexec asks for them). A restart of the computer removes the rule.
/// - macOS: a Disk Arbitration approval callback that refuses to mount external disks while the process runs.
/// The block does not unmount volumes that are already mounted. MountBlock::stop() puts back the settings of the
/// system. restore_data() is a text that restore_mount_block() takes to put back the settings after a crash.
/// See docs/modules/fs-mount-block.md.

#include <deckcast/base/process.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <memory>
#include <string>
#include <string_view>

namespace dc::fs {

/// How a MountBlock stops the mounts.
enum class MountBlockMethod : u8 {
    disk_arbitration,  ///< macOS: a Disk Arbitration approval callback.
    diskpart,          ///< Windows: the SAN policy, automatic mounting and the USB write protection.
    udev_rule,         ///< Linux: a udev rule for udisks.
};

/// Gives the name of a method, for example "udev rule".
[[nodiscard]] const char* mount_block_method_name(MountBlockMethod method) noexcept;

/// The options of start_mount_block() and restore_mount_block(). The defaults are correct for the application;
/// tests change them.
struct MountBlockOptions {
    ProcessRunner runner;                        ///< Runs the programs of the system. Empty: run_process().
    std::string rules_dir{"/run/udev/rules.d"};  ///< Linux: the folder of the udev rule.
    bool elevate{true};  ///< Linux: run the programs through pkexec when the process is not root.
};

/// An active mount block. The destructor does not stop the block: call stop(). The exception is the macOS block,
/// which the system stops when the process ends.
class MountBlock {
public:
    /// Releases the block object.
    virtual ~MountBlock() = default;

    /// Gives the method of the block.
    [[nodiscard]] virtual MountBlockMethod method() const noexcept = 0;

    /// Gives the text that restore_mount_block() takes to put back the settings of the system after a crash. It is
    /// empty when the system puts back the settings itself (macOS).
    [[nodiscard]] virtual std::string restore_data() const = 0;

    /// Stops the block and puts back the settings of the system. A second call does nothing.
    [[nodiscard]] virtual Result<void> stop() = 0;
};

/// Tells if the system has a mount block method (Windows, Linux and macOS).
[[nodiscard]] bool can_block_mounts() noexcept;

/// Starts a mount block with the method of the system. It fails with unsupported when the system has no method or
/// the process cannot get the rights, and with io when a program of the system fails.
[[nodiscard]] Result<std::unique_ptr<MountBlock>> start_mount_block(const MountBlockOptions& options = {});

/// Puts back the settings of the system from the restore_data() of a block that did not stop (for example because
/// the application crashed). Empty data does nothing.
[[nodiscard]] Result<void> restore_mount_block(std::string_view restore_data, const MountBlockOptions& options = {});

}  // namespace dc::fs
