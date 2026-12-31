// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Serial ports: the ports of the system, also the virtual ports of USB devices, and a connection that reads and
/// writes bytes.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <chrono>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::control {

/// The numbers that tell the type of a USB device.
struct UsbIds {
    u16 vendor{0};   ///< The vendor ID, or 0.
    u16 product{0};  ///< The product ID, or 0.

    /// Compares both numbers.
    friend bool operator==(const UsbIds&, const UsbIds&) = default;
};

/// Reads the numbers after "VID_" and "PID_" in a hardware ID of Windows, for example "USB\VID_0403&PID_6001". A number
/// that is not there is 0.
[[nodiscard]] UsbIds parse_hardware_id(std::string_view hardware_id) noexcept;

/// One serial port of the system.
struct SerialPortInfo {
    std::string path;  ///< The name for SerialBackend::open(), for example "/dev/ttyUSB0" or "COM3".
    std::string name;  ///< The name of the device for the user, or the path.
    UsbIds usb;        ///< The USB device of the port, or 0 for a port that is not on USB.

    /// Compares all the members.
    friend bool operator==(const SerialPortInfo&, const SerialPortInfo&) = default;
};

/// An open serial port. Only one program can have it. Destroy it to close the port.
class SerialConnection {
public:
    /// Closes the port.
    virtual ~SerialConnection() = default;

    /// Writes all the bytes. Gives io when the device was removed or takes no data for one second.
    [[nodiscard]] virtual Result<void> write(std::span<const u8> bytes) = 0;

    /// Waits until bytes are there, but not longer than time, and gives the number of bytes in buffer. 0 means that no
    /// bytes came. Gives io when the device was removed.
    [[nodiscard]] virtual Result<usize> read(std::span<u8> buffer, std::chrono::milliseconds time) = 0;
};

/// The serial ports of a system. The tests use a back end in memory.
class SerialBackend {
public:
    /// Releases the back end.
    virtual ~SerialBackend() = default;

    /// Gives the ports that are connected now.
    [[nodiscard]] virtual Result<std::vector<SerialPortInfo>> ports() = 0;

    /// Opens a port with 8 data bits, no parity, one stop bit and 57600 baud. The virtual port of a USB device usually
    /// does not use the baud rate. Gives conflict when a different program has the port or the user has no permission.
    [[nodiscard]] virtual Result<std::unique_ptr<SerialConnection>> open(const std::string& path) = 0;
};

/// Gives the serial ports of the operating system: the tty files of Linux, IOKit on macOS and the COM ports of Windows.
/// On other systems, the functions give unsupported.
[[nodiscard]] std::unique_ptr<SerialBackend> make_system_serial_backend();

}  // namespace dc::control
