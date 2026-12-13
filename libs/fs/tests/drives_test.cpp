// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/drives.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using dc::usize;
using dc::fs::Drive;
using dc::fs::DriveChanges;
using dc::fs::DriveWatcher;

namespace {

/// The mount table of a Linux laptop with a USB drive, a memory card, a snap and a bind mount.
constexpr const char* kMountinfo =
    "22 1 259:2 / / rw,relatime shared:1 - ext4 /dev/nvme0n1p2 rw\n"
    "23 22 0:21 / /proc rw,nosuid shared:12 - proc proc rw\n"
    "24 22 0:5 / /dev rw,nosuid shared:2 - devtmpfs udev rw,size=8000000k\n"
    "30 22 259:1 / /boot/efi rw,relatime shared:3 - vfat /dev/nvme0n1p1 rw,fmask=0077\n"
    "40 22 7:1 / /snap/core22/1 ro,nodev,relatime shared:20 - squashfs /dev/loop1 ro\n"
    "41 22 8:17 / /media/dj/DJ\\040STICK rw,nosuid,nodev,relatime shared:30 - exfat /dev/sdb1 rw,uid=1000\n"
    "42 22 179:1 / /media/dj/CARD ro,nosuid,nodev shared:31 - vfat /dev/mmcblk0p1 ro\n"
    "43 22 8:17 /Music /home/dj/Music rw,relatime shared:30 - exfat /dev/sdb1 rw\n"
    "44 22 11:0 / /media/dj/CDROM ro shared:32 - iso9660 /dev/sr0 ro\n"
    "45 22 0:50 / /mnt/nas rw shared:33 - cifs //nas/media rw\n";

/// Makes a drive with a root, a device and a volume ID.
Drive drive(std::string root, std::string device, std::string id, bool removable = true) {
    Drive d;
    d.root = std::move(root);
    d.device = std::move(device);
    d.volume_id = std::move(id);
    d.removable = removable;
    return d;
}

}  // namespace

/// The parser keeps the block devices and the escaped names, and drops snaps, discs, shares and binds.
TEST(Drives, ParsesMountinfo) {
    const auto drives = dc::fs::parse_mountinfo(kMountinfo);
    ASSERT_EQ(drives.size(), 4U);
    EXPECT_EQ(drives[0].root, "/");
    EXPECT_EQ(drives[0].device, "/dev/nvme0n1p2");
    EXPECT_EQ(drives[0].file_system, "ext4");
    EXPECT_EQ(drives[1].root, "/boot/efi");
    EXPECT_EQ(drives[2].root, "/media/dj/DJ STICK");
    EXPECT_EQ(drives[2].device, "/dev/sdb1");
    EXPECT_EQ(drives[2].file_system, "exfat");
    EXPECT_FALSE(drives[2].read_only);
    EXPECT_EQ(drives[3].root, "/media/dj/CARD");
    EXPECT_TRUE(drives[3].read_only);
}

/// Bad lines do not stop the parser.
TEST(Drives, ParsesBadMountinfo) {
    EXPECT_TRUE(dc::fs::parse_mountinfo("").empty());
    EXPECT_TRUE(dc::fs::parse_mountinfo("garbage\n1 2 3\n- - -\n").empty());
    const auto drives = dc::fs::parse_mountinfo("x\n41 22 8:17 / /media/a rw - vfat /dev/sdc1 rw");
    ASSERT_EQ(drives.size(), 1U);
    EXPECT_EQ(drives[0].root, "/media/a");
}

/// A path is in a root only at a separator. Windows roots compare without case.
TEST(Drives, PathIsWithin) {
    using dc::fs::path_is_within;
    EXPECT_TRUE(path_is_within("/media/dj/STICK", "/media/dj/STICK", false));
    EXPECT_TRUE(path_is_within("/media/dj/STICK/a.mp3", "/media/dj/STICK/", false));
    EXPECT_FALSE(path_is_within("/media/dj/STICK2/a.mp3", "/media/dj/STICK", false));
    EXPECT_TRUE(path_is_within("/home/a.mp3", "/", false));
    EXPECT_TRUE(path_is_within("e:\\Music\\a.mp3", "E:\\", true));
    EXPECT_TRUE(path_is_within("E:/Music/a.mp3", "E:\\", true));
    EXPECT_FALSE(path_is_within("F:\\a.mp3", "E:\\", true));
    EXPECT_FALSE(path_is_within("e:\\a.mp3", "E:\\", false));
    EXPECT_FALSE(path_is_within("/a", "", false));
}

/// drive_of() gives the deepest root.
TEST(Drives, DriveOf) {
    const std::vector<Drive> drives{drive("/", "/dev/a", "1", false), drive("/media/dj/STICK", "/dev/b", "2"),
                                    drive("E:\\", "vol", "3")};
    EXPECT_EQ(dc::fs::drive_of(drives, "/media/dj/STICK/x.mp3")->device, "/dev/b");
    EXPECT_EQ(dc::fs::drive_of(drives, "/home/x.mp3")->device, "/dev/a");
    EXPECT_EQ(dc::fs::drive_of(drives, "e:\\x.mp3")->device, "vol");
    EXPECT_FALSE(dc::fs::drive_of(drives, "relative/x.mp3").has_value());
}

/// A new drive on the same root is a removal and an addition. A change of free space is no change.
TEST(Drives, Diff) {
    const std::vector<Drive> before{drive("/", "/dev/a", "1", false), drive("E:\\", "vol1", "AAAA-0001")};
    auto after = before;
    after[1].free_bytes = 1234;
    EXPECT_TRUE(dc::fs::diff_drives(before, after).empty());

    after[1] = drive("E:\\", "vol2", "BBBB-0002");
    after.push_back(drive("F:\\", "vol3", "CCCC-0003"));
    const auto changes = dc::fs::diff_drives(before, after);
    ASSERT_EQ(changes.removed.size(), 1U);
    EXPECT_EQ(changes.removed[0].volume_id, "AAAA-0001");
    ASSERT_EQ(changes.added.size(), 2U);
    EXPECT_EQ(changes.added[0].volume_id, "BBBB-0002");
    EXPECT_EQ(changes.added[1].volume_id, "CCCC-0003");
}

/// The watcher gives the connected drives first, then each insertion and removal, and ignores fixed disks.
TEST(Drives, WatcherReportsInsertAndRemove) {
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<Drive> listed{drive("/", "/dev/a", "1", false), drive("/media/dj/A", "/dev/sdb1", "A")};
    std::vector<DriveChanges> events;

    DriveWatcher::Options options;
    options.interval = std::chrono::milliseconds(10);
    options.lister = [&]() -> dc::Result<std::vector<Drive>> {
        std::lock_guard lock(mutex);
        return listed;
    };
    DriveWatcher watcher(
        [&](const DriveChanges& changes) {
            std::lock_guard lock(mutex);
            events.push_back(changes);
            cv.notify_all();
        },
        options);
    ASSERT_TRUE(watcher.start());

    /// Waits until the watcher has given a number of events.
    const auto wait_for = [&](usize count) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, std::chrono::seconds(5), [&] { return events.size() >= count; });
    };
    ASSERT_TRUE(wait_for(1));
    {
        std::lock_guard lock(mutex);
        ASSERT_EQ(events[0].added.size(), 1U);  // The fixed disk is not in the list.
        EXPECT_EQ(events[0].added[0].root, "/media/dj/A");
        listed.push_back(drive("/media/dj/B", "/dev/sdc1", "B"));
    }
    watcher.poll_now();
    ASSERT_TRUE(wait_for(2));
    {
        std::lock_guard lock(mutex);
        ASSERT_EQ(events[1].added.size(), 1U);
        EXPECT_EQ(events[1].added[0].root, "/media/dj/B");
        listed.erase(listed.begin() + 1);  // Drive A is removed.
    }
    ASSERT_TRUE(wait_for(3));
    watcher.stop();
    std::lock_guard lock(mutex);
    ASSERT_EQ(events[2].removed.size(), 1U);
    EXPECT_EQ(events[2].removed[0].root, "/media/dj/A");
    EXPECT_TRUE(events[2].added.empty());
    EXPECT_EQ(watcher.drives().size(), 1U);
}

/// A failed read keeps the old list and gives the error. A failed first read gives the error of start().
TEST(Drives, WatcherKeepsListOnError) {
    DriveWatcher::Options bad;
    bad.lister = []() -> dc::Result<std::vector<Drive>> { return dc::fail(dc::ErrorCode::io, "no table"); };
    DriveWatcher failing([](const DriveChanges&) {}, bad);
    EXPECT_FALSE(failing.start());

    std::mutex mutex;
    bool broken = false;
    DriveWatcher::Options options;
    options.interval = std::chrono::milliseconds(10);
    options.lister = [&]() -> dc::Result<std::vector<Drive>> {
        std::lock_guard lock(mutex);
        if (broken) {
            return dc::fail(dc::ErrorCode::io, "no table");
        }
        return std::vector<Drive>{drive("/media/dj/A", "/dev/sdb1", "A")};
    };
    int calls = 0;
    DriveWatcher watcher([&](const DriveChanges&) { ++calls; }, options);
    ASSERT_TRUE(watcher.start());
    {
        std::lock_guard lock(mutex);
        broken = true;
    }
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!watcher.last_error() && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_TRUE(watcher.last_error().has_value());
    EXPECT_EQ(watcher.drives().size(), 1U);
    watcher.stop();
    EXPECT_EQ(calls, 1);
}

/// The real drive list works on this system, or the system has none.
TEST(Drives, ListsRealDrives) {
    auto drives = dc::fs::list_drives();
    if (!drives) {
        EXPECT_EQ(drives.error().code, dc::ErrorCode::unsupported);
        return;
    }
    for (const auto& d : drives.value()) {
        EXPECT_FALSE(d.root.empty());
    }
}
