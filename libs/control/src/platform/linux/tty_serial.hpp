// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The serial ports of Linux. It uses the tty files of the kernel and the device information in sysfs.

#include <deckcast/control/serial.hpp>

#include <filesystem>
#include <memory>

namespace dc::control::detail {

/// Makes the back end. sys_dir has a folder for each tty (normally /sys/class/tty), and dev_dir has the device files
/// (normally /dev). The tests use folders of their own.
[[nodiscard]] std::unique_ptr<SerialBackend> make_tty_backend(std::filesystem::path sys_dir,
                                                              std::filesystem::path dev_dir);

}  // namespace dc::control::detail
