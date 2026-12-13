// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/removable_drive.hpp>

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
class LinuxDrive final : public RawDrive {
public:
    /// Keeps the open device, its size and its sector size.
    LinuxDrive(int fd, u64 size, u32 sector_size) noexcept : fd_(fd), size_(size), sector_size_(sector_size) {}

    /// Asks the system to read the partition table again, and closes the device.
    ~LinuxDrive() override {
        (void)::fsync(fd_);
        (void)::ioctl(fd_, BLKRRPART);
        ::close(fd_);
    }

    LinuxDrive(const LinuxDrive&) = delete;
    LinuxDrive& operator=(const LinuxDrive&) = delete;

    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return sector_size_; }

    /// Writes with pwrite until all bytes are written.
    Result<void> write(u64 offset, std::span<const u8> data) override {
        if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
            return checked;
        }
        usize done = 0;
        while (done < data.size()) {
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
    Result<void> read(u64 offset, std::span<u8> data) override {
        if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
            return checked;
        }
        usize done = 0;
        while (done < data.size()) {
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

    /// Writes the cache with fsync, then drops the buffers of the device so that a read comes from the drive.
    Result<void> flush() override {
        if (::fsync(fd_) != 0) {
            return fail(ErrorCode::io, std::string("Cannot write the cache to the drive: ") + std::strerror(errno));
        }
        (void)::ioctl(fd_, BLKFLSBUF, 0);
        return {};
    }

private:
    int fd_;
    u64 size_;
    u32 sector_size_;
};

}  // namespace

/// Reads /sys/block, /proc/self/mounts and /proc/swaps.
std::vector<RemovableDrive> list_removable_drives() {
    return scan_sysfs_drives("/sys/block", read_proc("/proc/self/mounts"), read_proc("/proc/swaps"));
}

/// Unmounts the volumes of the drive and opens it with O_EXCL.
Result<std::unique_ptr<RawDrive>> open_removable_drive(const std::string& device) {
    std::optional<RemovableDrive> found;
    for (auto& drive : list_removable_drives()) {
        if (drive.device == device) {
            found = std::move(drive);
        }
    }
    if (!found) {
        return fail(ErrorCode::conflict, device + " is not a removable drive, or it is the system drive");
    }
    for (const auto& point : found->volumes) {
        if (::umount2(point.c_str(), 0) != 0) {
            if (errno == EBUSY) {
                return fail(ErrorCode::conflict, "Cannot unmount " + point + ": another program uses it");
            }
            return fail(ErrorCode::io, "Cannot unmount " + point + ": " + std::strerror(errno) +
                                           ". Unmount it in the file manager, then try again");
        }
    }
    const int fd = ::open(device.c_str(), O_RDWR | O_CLOEXEC | O_EXCL);
    if (fd < 0) {
        if (errno == EBUSY) {
            return fail(ErrorCode::conflict, device + " is in use");
        }
        if (errno == ENOENT) {
            return fail(ErrorCode::not_found, device + " does not exist");
        }
        return fail(ErrorCode::io, "Cannot open " + device + ": " + std::strerror(errno) +
                                       (errno == EACCES ? ". Add your user to the disk group, or run as root" : ""));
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
    return std::unique_ptr<RawDrive>(std::make_unique<LinuxDrive>(fd, size, static_cast<u32>(sector)));
}

}  // namespace dc::fs
