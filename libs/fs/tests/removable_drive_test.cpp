// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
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
}

}  // namespace
