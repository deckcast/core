// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Removable drives: USB drives and memory cards. list_removable_drives() gives the removable drives of
/// the system and leaves out the system drive. open_removable_drive() unmounts (Linux and macOS) or
/// locks and dismounts (Windows) the volumes of a drive, and gives the whole drive for raw reads and
/// writes. With DriveAccess::read_only it keeps the volumes mounted and gives the drive for reads only,
/// for example to show its partitions and files. RawDriveSource gives a drive to the file system readers
/// as a BlockSource. See docs/specs/disc-storage.md, section 8.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The bus of a removable drive.
enum class DriveBus {
    unknown,  ///< The system does not tell the bus.
    usb,      ///< USB.
    sd,       ///< A memory card (SD or MMC) in a card reader of the computer.
    other,    ///< Another bus, for example FireWire or Thunderbolt, of a drive that the system calls removable.
};

/// Gives the name of a bus, for example "USB".
[[nodiscard]] const char* drive_bus_name(DriveBus bus) noexcept;

/// One removable drive.
struct RemovableDrive {
    std::string device;  ///< The name for open_removable_drive(): "/dev/sdb", "\\.\PhysicalDrive2" or "disk4".
    std::string model;   ///< The vendor and the product, for example "SanDisk Ultra".
    DriveBus bus{DriveBus::unknown};   ///< The bus.
    u64 size{0};                       ///< The size of the whole drive in bytes.
    u32 sector_size{512};              ///< The logical sector size in bytes.
    std::vector<std::string> volumes;  ///< The mounted volumes: mount points, or drive letters such as "E:".
};

/// Lists the removable drives: USB drives and memory cards that the system calls removable or that are on
/// USB, and never the drive of the system. Drives with no medium (an empty card reader) are left out. A
/// system without a back end gives an empty list.
[[nodiscard]] std::vector<RemovableDrive> list_removable_drives();

/// How open_removable_drive() opens a drive.
enum class DriveAccess : u8 {
    read_write,  ///< Unmount (or lock and dismount) the volumes, then open the drive for reads and writes.
    read_only,   ///< Keep the volumes mounted, and open the drive for reads only. write() fails with unsupported.
};

/// A whole drive, open for raw reads and writes. Offsets and lengths must be multiples of sector_size().
class RawDrive {
public:
    /// Closes the drive. On Windows, it also unlocks the volumes; the system mounts them again.
    virtual ~RawDrive() = default;

    /// Gives the size of the drive in bytes.
    [[nodiscard]] virtual u64 size() const noexcept = 0;

    /// Gives the logical sector size in bytes.
    [[nodiscard]] virtual u32 sector_size() const noexcept = 0;

    /// Writes bytes at a byte offset. It fails with invalid_argument for an offset or a length that is not a
    /// multiple of the sector size or that is after the end, and with io for an error of the drive.
    virtual Result<void> write(u64 offset, std::span<const u8> data) = 0;

    /// Reads bytes from a byte offset, with the same rules as write().
    virtual Result<void> read(u64 offset, std::span<u8> data) = 0;

    /// Writes the cache of the system and of the drive to the drive.
    virtual Result<void> flush() = 0;
};

/// Opens a removable drive by its device name for raw reads and writes. It refuses a drive that
/// list_removable_drives() does not give (not removable, or the system drive) with conflict. With
/// DriveAccess::read_write it unmounts each volume of the drive first (Linux and macOS), or locks and
/// dismounts them (Windows). With DriveAccess::read_only it does not touch the volumes, and the drive
/// refuses writes. It fails with not_found for an unknown device, with conflict when a volume cannot be
/// unmounted because another program uses it, with io when the system refuses (for example, no
/// permission), and with unsupported on systems without a back end.
[[nodiscard]] Result<std::unique_ptr<RawDrive>> open_removable_drive(const std::string& device,
                                                                     DriveAccess access = DriveAccess::read_write);

/// The result of check_removable_volume().
struct VolumeCheckReport {
    std::string volume;  ///< The volume that the check used, for example "E:".
    int exit_code{0};    ///< The exit code of chkdsk: 0 no errors, 1 errors corrected, 2 or 3 not corrected.
    std::string output;  ///< The text that chkdsk wrote, in UTF-8.
    /// Tells if the volume is clean now (exit code 0 or 1).
    [[nodiscard]] bool repaired() const noexcept { return exit_code == 0 || exit_code == 1; }
};

/// Tells if check_removable_volume() can run on this system (Windows).
[[nodiscard]] bool can_check_removable_volumes() noexcept;

/// Runs the disk check of Windows ("chkdsk VOLUME /f /x") on the volume that starts at a byte offset of a
/// removable drive, so that a volume that Windows did not close cleanly becomes clean. No handle of the drive may
/// be open. It fails with not_found when no volume of the system starts at the offset, with io when chkdsk does not
/// start, and with unsupported on other systems. A check that runs but cannot repair the volume (for example
/// without administrator rights) is not a failure: see VolumeCheckReport::repaired().
[[nodiscard]] Result<VolumeCheckReport> check_removable_volume(const std::string& device, u64 offset);

/// Gives a drive to the file system readers as a BlockSource of sector-size blocks. A file system reader
/// reads few sectors at a time, and each raw read of a USB drive is slow, so the source keeps the last
/// chunks of 64 KiB that it read (8 chunks, the oldest one goes first). A read of a full chunk or more
/// goes to the drive directly. The source never writes.
class RawDriveSource final : public BlockSource {
public:
    /// The bytes of one chunk of the cache.
    static constexpr u32 chunk_bytes = 64U * 1024U;
    /// The number of chunks in the cache.
    static constexpr usize chunk_count = 8;

    /// Keeps the drive. The drive must not be empty.
    explicit RawDriveSource(std::unique_ptr<RawDrive> drive);

    /// Gives the sector size of the drive.
    [[nodiscard]] u32 block_size() const noexcept override { return block_; }
    /// Gives the number of sectors of the drive.
    [[nodiscard]] u64 block_count() const noexcept override { return count_; }
    /// Reads sectors through the cache.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

    /// Gives the drive.
    [[nodiscard]] RawDrive& drive() noexcept { return *drive_; }
    /// Gives the number of reads that went to the drive, for the tests and the benchmarks.
    [[nodiscard]] u64 drive_reads() const noexcept { return drive_reads_; }

private:
    /// One chunk of the cache.
    struct Chunk {
        u64 index{~u64{0}};  ///< The chunk number (byte offset / chunk_bytes), or all ones for an empty chunk.
        u64 used{0};         ///< The value of clock_ at the last use.
        u32 bytes{0};        ///< The valid bytes (less than chunk_bytes for the last chunk of the drive).
        std::vector<u8> data;
    };

    /// Gives the chunk of a chunk number, and reads it from the drive when the cache does not have it.
    Result<const Chunk*> chunk(u64 index);

    std::unique_ptr<RawDrive> drive_;
    u32 block_;
    u64 count_;
    u64 clock_{0};
    u64 drive_reads_{0};
    std::array<Chunk, chunk_count> chunks_;
};

/// A drive that reads and writes another drive, which must live longer. It lets an owner (for example a
/// RawDriveSource) use a drive that another object keeps.
class BorrowedDrive final : public RawDrive {
public:
    /// Keeps the other drive.
    explicit BorrowedDrive(RawDrive& drive) noexcept : drive_(drive) {}
    /// Gives the size of the other drive.
    [[nodiscard]] u64 size() const noexcept override { return drive_.size(); }
    /// Gives the sector size of the other drive.
    [[nodiscard]] u32 sector_size() const noexcept override { return drive_.sector_size(); }
    /// Writes the other drive.
    Result<void> write(u64 offset, std::span<const u8> data) override { return drive_.write(offset, data); }
    /// Reads the other drive.
    Result<void> read(u64 offset, std::span<u8> data) override { return drive_.read(offset, data); }
    /// Flushes the other drive.
    Result<void> flush() override { return drive_.flush(); }

private:
    RawDrive& drive_;
};

/// A drive in memory, for tests and for the image of a drive.
class MemoryDrive final : public RawDrive {
public:
    /// Makes a drive of size bytes (rounded down to whole sectors) filled with a byte.
    MemoryDrive(u64 size, u32 sector_size = 512, u8 fill = 0);

    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return bytes_.size(); }
    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return sector_size_; }
    /// Copies the data into the drive.
    Result<void> write(u64 offset, std::span<const u8> data) override;
    /// Copies the data out of the drive. A sector in bad_reads fails with io.
    Result<void> read(u64 offset, std::span<u8> data) override;
    /// Counts the flushes.
    Result<void> flush() override;

    /// Gives the bytes of the drive.
    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return bytes_; }
    /// Gives the bytes of the drive, to change them in a test.
    [[nodiscard]] std::vector<u8>& bytes() noexcept { return bytes_; }
    /// Gives the number of flushes.
    [[nodiscard]] int flushes() const noexcept { return flushes_; }
    /// Makes reads of a sector fail with io.
    void fail_reads_of(u64 sector) { bad_reads_.push_back(sector); }

private:
    std::vector<u8> bytes_;
    u32 sector_size_;
    int flushes_{0};
    std::vector<u64> bad_reads_;
};

/// Finds the removable drives in a Linux sysfs block folder (normally /sys/block), with the text of
/// /proc/self/mounts and /proc/swaps. A drive is removable when its "removable" file is 1, or when its
/// device path has "/usb", or for an SD card (mmcblkN with device/type "SD"). Loop, RAM, optical, device
/// mapper and RAID devices are left out, and so are drives of size 0 and drives with a volume at /,
/// /boot, /boot/efi, /usr, /var or /home or with swap. list_removable_drives() uses it on Linux; the tests
/// use it with a folder that they make.
[[nodiscard]] std::vector<RemovableDrive> scan_sysfs_drives(const std::filesystem::path& sys_block,
                                                            std::string_view mounts, std::string_view swaps);

/// Checks an offset and a length against the sector size and the size of a drive. It fails with
/// invalid_argument and a message.
[[nodiscard]] Result<void> check_raw_range(u64 offset, u64 length, u32 sector_size, u64 size);

}  // namespace dc::fs
