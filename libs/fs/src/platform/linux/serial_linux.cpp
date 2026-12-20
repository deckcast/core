// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The serial ports of Linux. The port is set with the termios2 interface, which takes any baud rate (BOTHER).

#include <deckcast/fs/serial_port.hpp>

#include <asm/termbits.h>
#include <sys/ioctl.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "../posix/posix_serial.hpp"

namespace dc::fs {
namespace {

/// Reads the first line of a sysfs file, or an empty text.
std::string read_line(const std::filesystem::path& file) {
    std::ifstream in(file);
    std::string line;
    std::getline(in, line);
    return line;
}

/// A serial port of Linux: a tty in raw mode, set with termios2.
class LinuxSerialPort final : public detail::PosixSerialPort {
public:
    /// Keeps the path to open the port again.
    explicit LinuxSerialPort(std::string path) : PosixSerialPort(std::move(path), 0) {}

    /// Sets raw mode, 8N1 and the baud rate with termios2.
    Result<void> set_baud(u32 baud) override {
        termios2 t{};
        if (::ioctl(fd_, TCGETS2, &t) != 0) {
            return os_failure();
        }
        t.c_iflag = 0;
        t.c_oflag = 0;
        t.c_lflag = 0;
        t.c_cflag = CS8 | CREAD | CLOCAL | BOTHER;
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        t.c_ispeed = baud;
        t.c_ospeed = baud;
        if (::ioctl(fd_, TCSETS2, &t) != 0) {
            return os_failure();
        }
        baud_ = baud;
        return {};
    }

protected:
    /// Runs TCFLSH.
    Result<void> drop(bool input) override {
        if (::ioctl(fd_, TCFLSH, input ? TCIFLUSH : TCOFLUSH) != 0) {
            return os_failure();
        }
        return {};
    }
};

}  // namespace

/// Opens the tty in raw mode.
Result<std::unique_ptr<SerialPort>> open_serial_port(const std::string& path) {
    auto port = std::make_unique<LinuxSerialPort>(path);
    if (auto opened = port->open_port(); !opened.ok()) {
        return opened.error();
    }
    return std::unique_ptr<SerialPort>(std::move(port));
}

/// Reads the USB IDs of each ttyACM and ttyUSB device from sysfs.
std::vector<SerialPortInfo> list_serial_ports() {
    std::vector<SerialPortInfo> ports;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/sys/class/tty", ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("ttyACM", 0) != 0 && name.rfind("ttyUSB", 0) != 0) {
            continue;
        }
        SerialPortInfo info;
        info.path = "/dev/" + name;
        // The device link points to the USB interface; the USB device with its IDs is above it.
        auto device = std::filesystem::canonical(entry.path() / "device", ec);
        for (int up = 0; up < 3 && !ec; ++up) {
            const auto vendor = read_line(device / "idVendor");
            if (!vendor.empty()) {
                info.vendor_id = static_cast<u16>(std::strtoul(vendor.c_str(), nullptr, 16));
                info.product_id = static_cast<u16>(std::strtoul(read_line(device / "idProduct").c_str(), nullptr, 16));
                info.description = read_line(device / "product");
                break;
            }
            device = device.parent_path();
        }
        ec.clear();
        ports.push_back(std::move(info));
    }
    std::sort(ports.begin(), ports.end(),
              /// Orders the ports by path.
              [](const SerialPortInfo& a, const SerialPortInfo& b) { return a.path < b.path; });
    return ports;
}

}  // namespace dc::fs
