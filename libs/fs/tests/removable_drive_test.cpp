// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fs/file_drive.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::u8;
namespace sfs = std::filesystem;

/// Writes a small sysfs file, with its folders.
void put(const sfs::path& file, const std::string& text) {
    sfs::create_directories(file.parent_path());
    std::ofstream(file) << text << "\n";
}

/// A sysfs block folder in a temporary folder, removed at the end of the test.
class FakeSysfs {
public:
    /// Makes an empty folder.
    FakeSysfs() : root_(sfs::temp_directory_path() / "dc_fs_removable_test") {
        sfs::remove_all(root_);
        sfs::create_directories(root_ / "block");
    }

    /// Removes the folder.
    ~FakeSysfs() {
        std::error_code error;
        sfs::remove_all(root_, error);
    }

    FakeSysfs(const FakeSysfs&) = delete;
    FakeSysfs& operator=(const FakeSysfs&) = delete;

    /// Gives the block folder.
    [[nodiscard]] sfs::path block() const { return root_ / "block"; }

    /// Adds a drive. With usb, the block entry is a link to a device path under a USB host, as on Linux;
    /// it gives false when the system cannot make the link.
    bool add(const std::string& name, const std::string& sectors, bool removable, bool usb,
             const std::vector<std::string>& partitions = {}) {
        sfs::path dir = block() / name;
        if (usb) {
            dir = root_ / "devices" / "pci0000_00" / "usb2" / "2-1" / "block" / name;
            sfs::create_directories(dir);
            std::error_code error;
            sfs::create_directory_symlink(dir, block() / name, error);
            if (error) {
                return false;
            }
        }
        put(dir / "size", sectors);
        put(dir / "removable", removable ? "1" : "0");
        put(dir / "queue" / "logical_block_size", "512");
        put(dir / "device" / "vendor", "SanDisk ");
        put(dir / "device" / "model", "Ultra           ");
        for (const auto& p : partitions) {
            put(dir / p / "partition", "1");
        }
        return true;
    }

private:
    sfs::path root_;
};

/// Keeps USB and removable drives with their size, model and volumes, and leaves out fixed drives, loop and
/// optical devices, empty readers and drives with a system volume or swap.
TEST(RemovableDrive, ScansSysfs) {
    FakeSysfs sys;
    if (!sys.add("sdb", "62521344", false, true, {"sdb1", "sdb2"})) {
        GTEST_SKIP() << "This system cannot make the links of the fake sysfs folder";
    }
    ASSERT_TRUE(sys.add("sda", "1000215216", false, false, {"sda1"}));  // A fixed drive.
    ASSERT_TRUE(sys.add("sdc", "0", true, false));                      // An empty card reader.
    ASSERT_TRUE(sys.add("sdd", "15523840", true, false, {"sdd1"}));     // A removable drive with swap.
    ASSERT_TRUE(sys.add("sde", "7864320", true, true, {"sde1"}));       // A USB drive with the root volume.
    ASSERT_TRUE(sys.add("loop0", "2048", true, false));
    ASSERT_TRUE(sys.add("sr0", "2048", true, false));
    ASSERT_TRUE(sys.add("mmcblk0", "31116288", false, false, {"mmcblk0p1"}));
    put(sys.block() / "mmcblk0" / "device" / "type", "SD");
    put(sys.block() / "mmcblk0" / "device" / "name", "SC32G");

    const std::string mounts =
        "/dev/sda1 / ext4 rw 0 0\n"
        "/dev/sdb1 /media/user/MY\\040STICK vfat rw 0 0\n"
        "/dev/sde1 / ext4 rw 0 0\n"
        "proc /proc proc rw 0 0\n";
    const std::string swaps = "Filename Type Size Used Priority\n/dev/sdd1 partition 1024 0 -2\n";
    const auto drives = dc::fs::scan_sysfs_drives(sys.block(), mounts, swaps);
    ASSERT_EQ(drives.size(), 2U);
    EXPECT_EQ(drives[0].device, "/dev/mmcblk0");
    EXPECT_EQ(drives[0].bus, dc::fs::DriveBus::sd);
    EXPECT_EQ(drives[0].model, "SanDisk SC32G");
    EXPECT_EQ(drives[1].device, "/dev/sdb");
    EXPECT_EQ(drives[1].bus, dc::fs::DriveBus::usb);
    EXPECT_EQ(drives[1].size, 62521344ULL * 512);
    EXPECT_EQ(drives[1].sector_size, 512U);
    EXPECT_EQ(drives[1].model, "SanDisk Ultra");
    EXPECT_EQ(drives[1].volumes, (std::vector<std::string>{"/media/user/MY STICK"}));
    EXPECT_STREQ(dc::fs::drive_bus_name(drives[1].bus), "USB");
}

/// Writes and reads whole sectors of a drive in memory, and refuses ranges that are not whole sectors or
/// that are after the end.
TEST(RemovableDrive, MemoryDrive) {
    dc::fs::MemoryDrive drive(4096 + 100, 512, 0xEE);
    EXPECT_EQ(drive.size(), 4096U);
    std::vector<u8> data(1024, 0x5A);
    ASSERT_TRUE(drive.write(512, data).ok());
    std::vector<u8> back(1536);
    ASSERT_TRUE(drive.read(0, back).ok());
    EXPECT_EQ(back[0], 0xEE);
    EXPECT_EQ(back[512], 0x5A);
    EXPECT_EQ(back[1535], 0x5A);
    EXPECT_EQ(drive.write(100, data).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(drive.write(3584, data).error().code, ErrorCode::invalid_argument);
    std::vector<u8> odd(100);
    EXPECT_EQ(drive.read(0, odd).error().code, ErrorCode::invalid_argument);
    drive.fail_reads_of(2);
    EXPECT_EQ(drive.read(512, back).error().code, ErrorCode::io);
    ASSERT_TRUE(drive.flush().ok());
    EXPECT_EQ(drive.flushes(), 1);
}

/// Refuses to open a drive that is not in the list of removable drives.
TEST(RemovableDrive, RefusesOtherDrives) {
    auto opened = dc::fs::open_removable_drive("/dev/not-a-drive");
    ASSERT_FALSE(opened.ok());
    EXPECT_TRUE(opened.error().code == ErrorCode::conflict || opened.error().code == ErrorCode::unsupported);
    auto read_only = dc::fs::open_removable_drive("/dev/not-a-drive", dc::fs::DriveAccess::read_only);
    ASSERT_FALSE(read_only.ok());
    EXPECT_TRUE(read_only.error().code == ErrorCode::conflict || read_only.error().code == ErrorCode::unsupported);
}

/// Makes an image file, writes it, and opens it again for reads only, which refuses writes.
TEST(FileDrive, ReadsAndWritesAnImage) {
    const auto file = sfs::temp_directory_path() / "dc_fs_file_drive_test.img";
    {
        auto drive = dc::fs::FileDrive::create(file, 64 * 1024 + 100);
        ASSERT_TRUE(drive.ok()) << drive.error().message;
        EXPECT_EQ(drive.value()->size(), 64U * 1024U);
        std::vector<u8> data(1024, 0x5A);
        ASSERT_TRUE(drive.value()->write(4096, data).ok());
        EXPECT_EQ(drive.value()->write(100, data).error().code, ErrorCode::invalid_argument);
        ASSERT_TRUE(drive.value()->flush().ok());
    }
    auto drive = dc::fs::FileDrive::open(file, dc::fs::DriveAccess::read_only);
    ASSERT_TRUE(drive.ok()) << drive.error().message;
    std::vector<u8> back(1536);
    ASSERT_TRUE(drive.value()->read(3584, back).ok());
    EXPECT_EQ(back[0], 0);
    EXPECT_EQ(back[512], 0x5A);
    EXPECT_EQ(drive.value()->write(0, back).error().code, ErrorCode::unsupported);
    drive.value().reset();
    EXPECT_EQ(dc::fs::FileDrive::open(file.string() + ".missing").error().code, ErrorCode::not_found);
    std::error_code ignored;
    sfs::remove(file, ignored);
}

/// Makes a drive in memory whose byte i is (i / 512 + i) & FFh, so that each sector has other bytes.
std::unique_ptr<dc::fs::MemoryDrive> patterned_drive(dc::u64 bytes, dc::u32 sector) {
    auto drive = std::make_unique<dc::fs::MemoryDrive>(bytes, sector);
    for (dc::usize i = 0; i < drive->bytes().size(); ++i) {
        drive->bytes()[i] = static_cast<u8>(i / 512 + i);
    }
    return drive;
}

/// Gives the sectors of a drive as a BlockSource, with the same bytes as the drive, also across the chunks of the
/// cache and in the last chunk, which is shorter than the others.
TEST(RawDriveSource, ReadsTheSectorsOfTheDrive) {
    constexpr dc::u64 bytes = 3 * dc::fs::RawDriveSource::chunk_bytes + 5 * 512;
    auto drive = patterned_drive(bytes, 512);
    const std::vector<u8> expected = drive->bytes();
    dc::fs::RawDriveSource source(std::move(drive));
    EXPECT_EQ(source.block_size(), 512U);
    EXPECT_EQ(source.block_count(), bytes / 512);
    for (const dc::u64 first : {dc::u64{0}, dc::u64{127}, dc::u64{255}, bytes / 512 - 3}) {
        std::vector<u8> out(3 * 512);
        ASSERT_TRUE(source.read(first, 3, out).ok()) << first;
        EXPECT_TRUE(std::equal(out.begin(), out.end(), expected.begin() + static_cast<std::ptrdiff_t>(first * 512)))
            << first;
    }
    std::vector<u8> past(512);
    EXPECT_EQ(source.read(bytes / 512, 1, past).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(source.read(0, 2, past).error().code, ErrorCode::invalid_argument);
}

/// Reads small ranges from the chunks of the cache, and large ranges from the drive directly.
TEST(RawDriveSource, KeepsChunksInTheCache) {
    dc::fs::RawDriveSource source(patterned_drive(16 * dc::fs::RawDriveSource::chunk_bytes, 512));
    std::vector<u8> out(512);
    for (dc::u64 sector = 0; sector < 128; ++sector) {
        ASSERT_TRUE(source.read(sector, 1, out).ok());
    }
    EXPECT_EQ(source.drive_reads(), 1U);  // 128 sectors of 512 bytes are one chunk.
    // Nine chunks: the first one goes out of the cache of eight, and comes back with one more read.
    for (dc::u64 chunk = 1; chunk <= 8; ++chunk) {
        ASSERT_TRUE(source.read(chunk * 128, 1, out).ok());
    }
    EXPECT_EQ(source.drive_reads(), 9U);
    ASSERT_TRUE(source.read(0, 1, out).ok());
    EXPECT_EQ(source.drive_reads(), 10U);
    std::vector<u8> big(dc::fs::RawDriveSource::chunk_bytes);
    ASSERT_TRUE(source.read(7, 128, big).ok());
    EXPECT_EQ(source.drive_reads(), 11U);
    EXPECT_EQ(big[0], static_cast<u8>(7 + 7 * 512));
}

/// Gives a read error of the drive, and does not keep the chunk that failed.
TEST(RawDriveSource, GivesReadErrors) {
    auto drive = patterned_drive(4 * dc::fs::RawDriveSource::chunk_bytes, 512);
    drive->fail_reads_of(130);
    dc::fs::RawDriveSource source(std::move(drive));
    std::vector<u8> out(512);
    EXPECT_EQ(source.read(129, 1, out).error().code, ErrorCode::io);
    EXPECT_EQ(source.read(129, 1, out).error().code, ErrorCode::io);
    ASSERT_TRUE(source.read(0, 1, out).ok());
}

/// Uses the sector size of the drive as the block size: 4096 bytes for a drive of 4Kn sectors.
TEST(RawDriveSource, UsesTheSectorSize) {
    dc::fs::RawDriveSource source(patterned_drive(64 * 4096, 4096));
    EXPECT_EQ(source.block_size(), 4096U);
    EXPECT_EQ(source.block_count(), 64U);
    std::vector<u8> out(4096);
    ASSERT_TRUE(source.read(17, 1, out).ok());
    EXPECT_EQ(out[0], static_cast<u8>(17 * 8 + 17 * 4096));
}

}  // namespace

/// Reads and writes the drive that it borrows, so that a RawDriveSource can read a drive that another object keeps.
TEST(BorrowedDrive, UsesTheOtherDrive) {
    dc::fs::MemoryDrive owner(8 * 4096, 4096);
    dc::fs::BorrowedDrive borrowed(owner);
    EXPECT_EQ(borrowed.size(), owner.size());
    EXPECT_EQ(borrowed.sector_size(), 4096U);
    std::vector<u8> sector(4096, 0x5A);
    ASSERT_TRUE(borrowed.write(4096, sector).ok());
    EXPECT_EQ(owner.bytes()[4096], 0x5A);
    std::vector<u8> back(4096);
    ASSERT_TRUE(borrowed.read(4096, back).ok());
    EXPECT_EQ(back, sector);
    EXPECT_TRUE(borrowed.flush().ok());
}
