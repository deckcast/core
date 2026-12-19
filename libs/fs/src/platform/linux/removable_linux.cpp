// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/removable_drive.hpp>

#include "../posix/posix_drive.hpp"

#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>

namespace dc::fs {

namespace {

/// Reads a whole file of /proc. A missing file gives "".
std::string read_proc(const char* file) {
    std::ifstream in(file);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// A whole drive through its block device.
class LinuxDrive final : public detail::PosixDrive {
public:
    using PosixDrive::PosixDrive;

    /// For a drive open for writes, writes the cache and asks the system to read the partition table again.
    ~LinuxDrive() override {
        if (writable()) {
            (void)::fsync(fd());
            (void)::ioctl(fd(), BLKRRPART);
        }
    }

    LinuxDrive(const LinuxDrive&) = delete;
    LinuxDrive& operator=(const LinuxDrive&) = delete;

    /// Writes the cache with fsync, then drops the buffers of the device so that a read comes from the drive.
    Result<void> flush() override {
        if (::fsync(fd()) != 0) {
            return fail(ErrorCode::io, std::string("Cannot write the cache to the drive: ") + std::strerror(errno));
        }
        (void)::ioctl(fd(), BLKFLSBUF, 0);
        return {};
    }
};

}  // namespace

/// Reads /sys/block, /proc/self/mounts and /proc/swaps.
std::vector<RemovableDrive> list_removable_drives() {
    return scan_sysfs_drives("/sys/block", read_proc("/proc/self/mounts"), read_proc("/proc/swaps"));
}

/// Unmounts the volumes of the drive and opens it with O_EXCL, or opens it for reads only with its volumes mounted.
Result<std::unique_ptr<RawDrive>> open_removable_drive(const std::string& device, DriveAccess access) {
    std::optional<RemovableDrive> found;
    for (auto& drive : list_removable_drives()) {
        if (drive.device == device) {
            found = std::move(drive);
        }
    }
    if (!found) {
        return fail(ErrorCode::conflict, device + " is not a removable drive, or it is the system drive");
    }
    if (access == DriveAccess::read_write) {
        for (const auto& point : found->volumes) {
            if (::umount2(point.c_str(), 0) != 0) {
                if (errno == EBUSY) {
                    return fail(ErrorCode::conflict, "Cannot unmount " + point + ": another program uses it");
                }
                return fail(ErrorCode::io, "Cannot unmount " + point + ": " + std::strerror(errno) +
                                               ". Unmount it in the file manager, then try again");
            }
        }
    }
    const int fd =
        ::open(device.c_str(), detail::open_flags(access) | (access == DriveAccess::read_write ? O_EXCL : 0));
    if (fd < 0) {
        return detail::open_error(device, ". Add your user to the disk group, or run as root");
    }
    u64 size = 0;
    int sector = 512;
    if (::ioctl(fd, BLKGETSIZE64, &size) != 0 || size == 0) {
        ::close(fd);
        return fail(ErrorCode::io, "Cannot read the size of " + device);
    }
    if (::ioctl(fd, BLKSSZGET, &sector) != 0 || sector < 512) {
        sector = 512;
    }
    return std::unique_ptr<RawDrive>(std::make_unique<LinuxDrive>(fd, size, static_cast<u32>(sector), access));
}

}  // namespace dc::fs
