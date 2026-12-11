// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The hidraw back end of Linux. It uses the HID device files of the kernel (/dev/hidrawN) and
/// the device information in sysfs, and needs no library.

#include <deckcast/control/hid.hpp>

#include <filesystem>
#include <memory>

namespace dc::control::detail {

/// Makes the hidraw back end. sys_dir has a folder for each device (normally /sys/class/hidraw),
/// and dev_dir has the device files (normally /dev). The tests use folders of their own.
[[nodiscard]] std::unique_ptr<HidBackend> make_hidraw_backend(std::filesystem::path sys_dir,
                                                              std::filesystem::path dev_dir);

}  // namespace dc::control::detail
