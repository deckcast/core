// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Systems without a serial port back end.

#include <deckcast/fs/serial_port.hpp>

namespace dc::fs {

/// Gives unsupported: this system has no serial port back end.
Result<std::unique_ptr<SerialPort>> open_serial_port(const std::string& path) {
    return fail(ErrorCode::unsupported, path + ": serial ports are not supported on this system");
}

/// Gives no ports.
std::vector<SerialPortInfo> list_serial_ports() {
    return {};
}

}  // namespace dc::fs
