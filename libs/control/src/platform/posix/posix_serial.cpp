// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "posix_serial.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>

namespace dc::control::detail {

namespace {

/// The longest time that a write waits for the device.
constexpr int write_wait_ms = 1000;

/// Makes an error from an error number of the system.
Error serial_error(ErrorCode code, const std::string& what, int error) {
    return {code, what + ": " + std::strerror(error)};
}

/// Gives the error of a failed open.
Error open_error(const std::string& path, int error) {
    const std::string what = "Cannot open the serial port " + path;
    if (error == EACCES || error == EPERM) {
#if defined(__linux__)
        return {ErrorCode::conflict, what +
                                         ". Add your user to the group of serial ports (dialout or uucp), then log in "
                                         "again."};
#else
        return {ErrorCode::conflict, what + ". The user has no permission."};
#endif
    }
    if (error == EBUSY) {
        return {ErrorCode::conflict, what + ". A different program uses it."};
    }
    const bool gone = error == ENOENT || error == ENODEV || error == ENXIO;
    return serial_error(gone ? ErrorCode::not_found : ErrorCode::io, what, error);
}

/// An open tty file.
class PosixSerial final : public SerialConnection {
public:
    /// Takes the open file.
    explicit PosixSerial(int fd) noexcept : fd_(fd) {}
    /// Lets other programs use the port again. It drops bytes that wait, because a removed device would never take
    /// them.
    ~PosixSerial() override {
        ::tcflush(fd_, TCIOFLUSH);
        ::ioctl(fd_, TIOCNXCL);
        ::close(fd_);
    }
    PosixSerial(const PosixSerial&) = delete;
    PosixSerial& operator=(const PosixSerial&) = delete;

    /// Selects raw bytes: no line ends, no echo and no control characters.
    Result<void> configure() {
        termios settings{};
        if (::ioctl(fd_, TIOCEXCL) != 0 || ::tcgetattr(fd_, &settings) != 0) {
            return serial_error(ErrorCode::io, "The file is not a serial port", errno);
        }
        ::cfmakeraw(&settings);
        settings.c_cflag |= static_cast<tcflag_t>(CLOCAL | CREAD);
        settings.c_cflag &= ~static_cast<tcflag_t>(CSTOPB | CRTSCTS);
        settings.c_cc[VMIN] = 0;
        settings.c_cc[VTIME] = 0;
        ::cfsetispeed(&settings, B57600);
        ::cfsetospeed(&settings, B57600);
        if (::tcsetattr(fd_, TCSANOW, &settings) != 0) {
            return serial_error(ErrorCode::io, "Cannot set up the serial port", errno);
        }
        ::tcflush(fd_, TCIOFLUSH);
        return {};
    }

    /// Writes in parts, because the file takes only the bytes that it has space for.
    Result<void> write(std::span<const u8> bytes) override {
        while (!bytes.empty()) {
            const auto n = ::write(fd_, bytes.data(), bytes.size());
            if (n > 0) {
                bytes = bytes.subspan(static_cast<usize>(n));
            } else if (n < 0 && errno != EAGAIN && errno != EINTR) {
                return serial_error(ErrorCode::io, "A write to the serial port failed", errno);
            } else if (!wait(POLLOUT, write_wait_ms)) {
                return Error{ErrorCode::io, "The serial port takes no data."};
            }
        }
        return {};
    }

    /// A removed device gives POLLHUP, and then the end of the file or an error.
    Result<usize> read(std::span<u8> buffer, std::chrono::milliseconds time) override {
        if (!wait(POLLIN, static_cast<int>(time.count()))) {
            return usize{0};
        }
        const auto n = ::read(fd_, buffer.data(), buffer.size());
        if (n > 0) {
            return static_cast<usize>(n);
        }
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
            return usize{0};
        }
        return Error{ErrorCode::io, "The serial port is not there now."};
    }

private:
    /// Waits for an event of the file. Gives false when the time is over.
    [[nodiscard]] bool wait(short events, int time_ms) const {
        pollfd p{fd_, events, 0};
        return ::poll(&p, 1, time_ms) > 0;
    }

    int fd_;
};

}  // namespace

/// O_NONBLOCK also stops the open from waiting for a modem.
Result<std::unique_ptr<SerialConnection>> open_posix_serial(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return open_error(path, errno);
    }
    auto port = std::make_unique<PosixSerial>(fd);
    if (const auto ready = port->configure(); !ready) {
        return ready.error();
    }
    return std::unique_ptr<SerialConnection>(std::move(port));
}

}  // namespace dc::control::detail
