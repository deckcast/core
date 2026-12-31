// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An open serial port of Linux and macOS.

#include <deckcast/control/serial.hpp>

#include <memory>
#include <string>

namespace dc::control::detail {

/// Opens a tty file for this program only, in raw mode.
[[nodiscard]] Result<std::unique_ptr<SerialConnection>> open_posix_serial(const std::string& path);

}  // namespace dc::control::detail
