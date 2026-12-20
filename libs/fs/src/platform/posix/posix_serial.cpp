// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "posix_serial.hpp"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace dc::fs::detail {

/// Closes the descriptor.
PosixSerialPort::~PosixSerialPort() {
    close_port();
}

/// Opens the device with O_NOCTTY and O_CLOEXEC, so that the port does not become the terminal of the program.
Result<void> PosixSerialPort::open_port() {
    fd_ = ::open(path_.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC | open_flags_);
    if (fd_ < 0) {
        return fail(errno == ENOENT ? ErrorCode::not_found : ErrorCode::io, path_ + ": " + std::strerror(errno));
    }
    if (auto configured = configure(); !configured.ok()) {
        return configured.error();
    }
    return set_baud(baud_);
}

/// Writes in a loop, because a write can send fewer bytes than asked.
Result<void> PosixSerialPort::write(std::span<const u8> bytes) {
    usize done = 0;
    while (done < bytes.size()) {
        const ssize_t n = ::write(fd_, bytes.data() + done, bytes.size() - done);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            return os_failure();
        }
        done += static_cast<usize>(n);
    }
    return {};
}

/// Gives 0 bytes when the time ends, and an error when the device was removed.
Result<usize> PosixSerialPort::read(std::span<u8> out, u32 timeout_ms) {
    if (out.empty()) {
        return usize{0};
    }
    pollfd p{fd_, POLLIN, 0};
    const int ready = ::poll(&p, 1, static_cast<int>(std::min<u32>(timeout_ms, 0x7FFFFFFF)));
    if (ready < 0) {
        return errno == EINTR ? Result<usize>(usize{0}) : Result<usize>(os_failure());
    }
    if (ready == 0) {
        return usize{0};
    }
    const ssize_t n = ::read(fd_, out.data(), out.size());
    if (n < 0) {
        return errno == EAGAIN || errno == EINTR ? Result<usize>(usize{0}) : Result<usize>(os_failure());
    }
    if (n == 0) {
        return fail(ErrorCode::io, path_ + ": the device was removed");
    }
    return static_cast<usize>(n);
}

/// Closes the descriptor, then opens the device again with the same baud rate.
Result<void> PosixSerialPort::reopen() {
    close_port();
    return open_port();
}

/// Uses the text of errno.
Error PosixSerialPort::os_failure() const {
    return fail(ErrorCode::io, path_ + ": " + std::strerror(errno));
}

/// Closes the descriptor when it is open.
void PosixSerialPort::close_port() noexcept {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

}  // namespace dc::fs::detail
