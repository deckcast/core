// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The part of a raw drive that Linux and macOS share: a file descriptor of the device, with reads and writes
/// through pread and pwrite. The back end of each system adds its flush and its close.

#include <deckcast/fs/removable_drive.hpp>

#include <string>

namespace dc::fs::detail {

/// A whole drive through a file descriptor of its device.
class PosixDrive : public RawDrive {
public:
    /// Keeps the open device, its size, its sector size and the access of the open.
    PosixDrive(int fd, u64 size, u32 sector_size, DriveAccess access) noexcept
        : fd_(fd), size_(size), sector_size_(sector_size), access_(access) {}

    /// Closes the device.
    ~PosixDrive() override;

    PosixDrive(const PosixDrive&) = delete;
    PosixDrive& operator=(const PosixDrive&) = delete;

    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return sector_size_; }

    /// Writes with pwrite until all bytes are written. A drive open for reads only refuses with unsupported.
    Result<void> write(u64 offset, std::span<const u8> data) override;

    /// Reads with pread until all bytes are read.
    Result<void> read(u64 offset, std::span<u8> data) override;

protected:
    /// Gives the file descriptor.
    [[nodiscard]] int fd() const noexcept { return fd_; }

    /// Tells if the drive is open for writes.
    [[nodiscard]] bool writable() const noexcept { return access_ == DriveAccess::read_write; }

private:
    int fd_;
    u64 size_;
    u32 sector_size_;
    DriveAccess access_;
};

/// Gives the open flags of an access: O_RDWR, or O_RDONLY for reads only. Both have O_CLOEXEC.
[[nodiscard]] int open_flags(DriveAccess access) noexcept;

/// Gives the error of a failed open of a device, from errno: conflict for EBUSY, not_found for ENOENT, else io with
/// the hint for a refused permission.
[[nodiscard]] Error open_error(const std::string& device, const char* permission_hint);

}  // namespace dc::fs::detail
