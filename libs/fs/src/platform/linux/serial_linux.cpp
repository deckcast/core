// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The serial ports of Linux. The port is set with the termios2 interface, which takes any baud rate (BOTHER).

#include <deckcast/fs/serial_port.hpp>

#include <asm/termbits.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace dc::fs {
namespace {

/// Gives the text of errno.
std::string os_error() {
    return std::strerror(errno);
}

/// Reads the first line of a sysfs file, or an empty text.
std::string read_line(const std::filesystem::path& file) {
    std::ifstream in(file);
    std::string line;
    std::getline(in, line);
    return line;
}

/// A serial port of Linux: a file descriptor of a tty in raw mode.
class LinuxSerialPort final : public SerialPort {
public:
    /// Keeps the path to open the port again.
    explicit LinuxSerialPort(std::string path) : path_(std::move(path)) {}
    /// Closes the port.
    ~LinuxSerialPort() override { close_port(); }
    LinuxSerialPort(const LinuxSerialPort&) = delete;
    LinuxSerialPort& operator=(const LinuxSerialPort&) = delete;

    /// Opens the tty and sets raw mode at the current baud rate.
    Result<void> open_port() {
        fd_ = ::open(path_.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (fd_ < 0) {
            return fail(errno == ENOENT ? ErrorCode::not_found : ErrorCode::io, path_ + ": " + os_error());
        }
        return set_baud(baud_);
    }

    /// Writes until all bytes are sent.
    Result<void> write(std::span<const u8> bytes) override {
        usize done = 0;
        while (done < bytes.size()) {
            const ssize_t n = ::write(fd_, bytes.data() + done, bytes.size() - done);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return fail(ErrorCode::io, path_ + ": " + os_error());
            }
            done += static_cast<usize>(n);
        }
        return {};
    }

    /// Waits with poll(), then reads what is there.
    Result<usize> read(std::span<u8> out, u32 timeout_ms) override {
        if (out.empty()) {
            return usize{0};
        }
        pollfd p{fd_, POLLIN, 0};
        const int ready = ::poll(&p, 1, static_cast<int>(std::min<u32>(timeout_ms, 0x7FFFFFFF)));
        if (ready < 0) {
            return errno == EINTR ? Result<usize>(usize{0}) : fail(ErrorCode::io, path_ + ": " + os_error());
        }
        if (ready == 0) {
            return usize{0};
        }
        const ssize_t n = ::read(fd_, out.data(), out.size());
        if (n < 0) {
            return errno == EAGAIN || errno == EINTR ? Result<usize>(usize{0})
                                                     : fail(ErrorCode::io, path_ + ": " + os_error());
        }
        if (n == 0) {
            return fail(ErrorCode::io, path_ + ": the device was removed");
        }
        return static_cast<usize>(n);
    }

    /// Sets raw mode, 8N1 and the baud rate with termios2.
    Result<void> set_baud(u32 baud) override {
        termios2 t{};
        if (::ioctl(fd_, TCGETS2, &t) != 0) {
            return fail(ErrorCode::io, path_ + ": " + os_error());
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
            return fail(ErrorCode::io, path_ + ": " + os_error());
        }
        baud_ = baud;
        return {};
    }

    /// Drops the received bytes.
    Result<void> flush_input() override { return flush(TCIFLUSH); }

    /// Drops the bytes that are not sent.
    Result<void> flush_output() override { return flush(TCOFLUSH); }

    /// Closes and opens the tty.
    Result<void> reopen() override {
        close_port();
        return open_port();
    }

private:
    /// Runs TCFLSH.
    Result<void> flush(int which) {
        if (::ioctl(fd_, TCFLSH, which) != 0) {
            return fail(ErrorCode::io, path_ + ": " + os_error());
        }
        return {};
    }

    /// Closes the descriptor.
    void close_port() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    std::string path_;
    int fd_{-1};
    u32 baud_{9600};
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
