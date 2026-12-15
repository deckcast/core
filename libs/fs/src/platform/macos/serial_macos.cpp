// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The serial ports of macOS. The port is set with termios; a baud rate that is not standard is set with the
// IOSSIOSPEED request of IOKit.

#include <deckcast/fs/serial_port.hpp>

#include <IOKit/serial/ioss.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <string>

namespace dc::fs {
namespace {

/// Gives the text of errno.
std::string os_error() {
    return std::strerror(errno);
}

/// A serial port of macOS: a file descriptor of a callout device in raw mode.
class MacSerialPort final : public SerialPort {
public:
    /// Keeps the path to open the port again.
    explicit MacSerialPort(std::string path) : path_(std::move(path)) {}
    /// Closes the port.
    ~MacSerialPort() override { close_port(); }
    MacSerialPort(const MacSerialPort&) = delete;
    MacSerialPort& operator=(const MacSerialPort&) = delete;

    /// Opens the device and sets raw mode at the current baud rate.
    Result<void> open_port() {
        fd_ = ::open(path_.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            return fail(errno == ENOENT ? ErrorCode::not_found : ErrorCode::io, path_ + ": " + os_error());
        }
        // Blocking writes; the reads wait with poll().
        ::fcntl(fd_, F_SETFL, 0);
        termios t{};
        if (::tcgetattr(fd_, &t) != 0) {
            return fail(ErrorCode::io, path_ + ": " + os_error());
        }
        ::cfmakeraw(&t);
        t.c_cflag |= CREAD | CLOCAL;
        t.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        if (::tcsetattr(fd_, TCSANOW, &t) != 0) {
            return fail(ErrorCode::io, path_ + ": " + os_error());
        }
        return set_baud(baud_);
    }

    /// Writes until all bytes are sent.
    Result<void> write(std::span<const u8> bytes) override {
        usize done = 0;
        while (done < bytes.size()) {
            const ssize_t n = ::write(fd_, bytes.data() + done, bytes.size() - done);
            if (n < 0) {
                if (errno == EINTR || errno == EAGAIN) {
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

    /// Sets the baud rate with IOSSIOSPEED, which takes any rate.
    Result<void> set_baud(u32 baud) override {
        speed_t speed = baud;
        if (::ioctl(fd_, IOSSIOSPEED, &speed) != 0) {
            return fail(ErrorCode::io, path_ + ": " + os_error());
        }
        baud_ = baud;
        return {};
    }

    /// Drops the received bytes.
    Result<void> flush_input() override { return flush(TCIFLUSH); }

    /// Drops the bytes that are not sent.
    Result<void> flush_output() override { return flush(TCOFLUSH); }

    /// Closes and opens the device.
    Result<void> reopen() override {
        close_port();
        return open_port();
    }

private:
    /// Runs tcflush().
    Result<void> flush(int which) {
        if (::tcflush(fd_, which) != 0) {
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
