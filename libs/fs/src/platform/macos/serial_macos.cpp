// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The serial ports of macOS. The port is set with termios; a baud rate that is not standard is set with the
// IOSSIOSPEED request of IOKit.

#include <deckcast/fs/serial_port.hpp>

#include <IOKit/serial/ioss.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>

#include <algorithm>
#include <filesystem>
#include <string>

#include "../posix/posix_serial.hpp"

namespace dc::fs {
namespace {

/// A serial port of macOS: a callout device in raw mode, with the baud rate set with IOSSIOSPEED.
class MacSerialPort final : public detail::PosixSerialPort {
public:
    /// Keeps the path to open the port again. The open does not wait for the carrier.
    explicit MacSerialPort(std::string path) : PosixSerialPort(std::move(path), O_NONBLOCK) {}

    /// Sets the baud rate with IOSSIOSPEED, which takes any rate.
    Result<void> set_baud(u32 baud) override {
        speed_t speed = baud;
        if (::ioctl(fd_, IOSSIOSPEED, &speed) != 0) {
            return os_failure();
        }
        baud_ = baud;
        return {};
    }

protected:
    /// Makes the writes blocking, then sets raw mode with termios. The reads wait with poll().
    Result<void> configure() override {
        ::fcntl(fd_, F_SETFL, 0);
        termios t{};
        if (::tcgetattr(fd_, &t) != 0) {
            return os_failure();
        }
        ::cfmakeraw(&t);
        t.c_cflag |= CREAD | CLOCAL;
        t.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        if (::tcsetattr(fd_, TCSANOW, &t) != 0) {
            return os_failure();
        }
        return {};
    }

    /// Runs tcflush().
    Result<void> drop(bool input) override {
        if (::tcflush(fd_, input ? TCIFLUSH : TCOFLUSH) != 0) {
            return os_failure();
        }
        return {};
    }
};

}  // namespace

/// Opens the callout device in raw mode.
Result<std::unique_ptr<SerialPort>> open_serial_port(const std::string& path) {
    auto port = std::make_unique<MacSerialPort>(path);
    if (auto opened = port->open_port(); !opened.ok()) {
        return opened.error();
    }
    return std::unique_ptr<SerialPort>(std::move(port));
}

/// Lists the /dev/cu.usbmodem* devices, which are the USB CDC ACM ports.
std::vector<SerialPortInfo> list_serial_ports() {
    std::vector<SerialPortInfo> ports;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/dev", ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("cu.usbmodem", 0) == 0) {
            ports.push_back({entry.path().string(), name, 0, 0});
        }
    }
    std::sort(ports.begin(), ports.end(),
              /// Orders the ports by path.
              [](const SerialPortInfo& a, const SerialPortInfo& b) { return a.path < b.path; });
    return ports;
}

}  // namespace dc::fs
