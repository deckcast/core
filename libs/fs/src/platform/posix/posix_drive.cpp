// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "posix_drive.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace dc::fs::detail {

/// Closes the file descriptor.
PosixDrive::~PosixDrive() {
    ::close(fd_);
}

/// Writes with pwrite until all bytes are written.
Result<void> PosixDrive::write(u64 offset, std::span<const u8> data) {
    if (!writable()) {
        return fail(ErrorCode::unsupported, "The drive is open for reads only");
    }
    if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
        return checked;
    }
    for (usize done = 0; done < data.size();) {
        const ssize_t n = ::pwrite(fd_, data.data() + done, data.size() - done, static_cast<off_t>(offset + done));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return fail(ErrorCode::io, std::string("Cannot write the drive: ") + std::strerror(errno));
        }
        done += static_cast<usize>(n);
    }
    return {};
}

/// Reads with pread until all bytes are read.
Result<void> PosixDrive::read(u64 offset, std::span<u8> data) {
    if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
        return checked;
    }
    for (usize done = 0; done < data.size();) {
        const ssize_t n = ::pread(fd_, data.data() + done, data.size() - done, static_cast<off_t>(offset + done));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return fail(ErrorCode::io, std::string("Cannot read the drive: ") + std::strerror(errno));
        }
        done += static_cast<usize>(n);
    }
    return {};
}

/// Gives O_RDWR or O_RDONLY, with O_CLOEXEC.
int open_flags(DriveAccess access) noexcept {
    return (access == DriveAccess::read_write ? O_RDWR : O_RDONLY) | O_CLOEXEC;
}

/// Gives the error of errno for a device.
Error open_error(const std::string& device, const char* permission_hint) {
    const int code = errno;
    if (code == EBUSY) {
        return Error{ErrorCode::conflict, device + " is in use"};
    }
    if (code == ENOENT) {
        return Error{ErrorCode::not_found, device + " does not exist"};
    }
    const bool refused = code == EACCES || code == EPERM;
    return Error{ErrorCode::io,
                 "Cannot open " + device + ": " + std::strerror(code) + (refused ? permission_hint : "")};
}

}  // namespace dc::fs::detail
