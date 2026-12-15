// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A serial port: the USB CDC ACM port of a Greaseweazle board, as /dev/ttyACM0 on Linux, /dev/cu.usbmodem... on
/// macOS and COM3 on Windows. The port sends and receives raw bytes (8 data bits, no parity, one stop bit, no flow
/// control). The baud rate has no effect on the USB speed, but a Greaseweazle board takes a change of the baud rate to
/// 10000 as a request to clear its command state.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// A serial port that is open.
class SerialPort {
public:
    /// Closes the port.
    virtual ~SerialPort() = default;

    /// Writes all bytes.
    [[nodiscard]] virtual Result<void> write(std::span<const u8> bytes) = 0;
    /// Reads up to out.size() bytes. It waits up to timeout_ms for the first byte and gives the bytes that are there
    /// then; 0 means that no byte came in time.
    [[nodiscard]] virtual Result<usize> read(std::span<u8> out, u32 timeout_ms) = 0;
    /// Sets the baud rate. Rates that are not standard (for example 10000) are allowed.
    [[nodiscard]] virtual Result<void> set_baud(u32 baud) = 0;
    /// Drops the bytes that were received and not read.
    [[nodiscard]] virtual Result<void> flush_input() = 0;
    /// Drops the bytes that were written and not sent.
    [[nodiscard]] virtual Result<void> flush_output() = 0;
    /// Closes the port and opens it again.
    [[nodiscard]] virtual Result<void> reopen() = 0;
};

/// Reads exactly out.size() bytes, waiting up to timeout_ms for each part. It fails with io when the bytes do not
/// come in time.
[[nodiscard]] Result<void> read_exact(SerialPort& port, std::span<u8> out, u32 timeout_ms);

/// Opens a serial port by its path or name (for example "/dev/ttyACM0" or "COM3") in raw mode at 9600 baud. It fails
/// with not_found when the port is not there, and with unsupported on a system without serial ports.
[[nodiscard]] Result<std::unique_ptr<SerialPort>> open_serial_port(const std::string& path);

/// A serial port of a USB device.
struct SerialPortInfo {
    std::string path;         ///< The path or name to give to open_serial_port().
    std::string description;  ///< The product name or the description of the system, when it gives one.
    u16 vendor_id{0};         ///< The USB vendor ID, or 0 when the system does not give it.
    u16 product_id{0};        ///< The USB product ID, or 0 when the system does not give it.
};

/// Lists the USB serial ports. On Linux and Windows it gives the USB vendor and product IDs; on macOS it lists the
/// /dev/cu.usbmodem* ports without them.
[[nodiscard]] std::vector<SerialPortInfo> list_serial_ports();

}  // namespace dc::fs
