// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The drives that the computer has mounted, and a watcher that tells when a drive is connected or
/// removed (spec disc-storage.md section 8). A DJ program uses it for USB drives and memory cards.
/// Not for the audio thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace dc::fs {

/// One mounted volume with a file system that a program can read.
struct Drive {
    std::string root;         ///< The mount point in UTF-8: "E:\", "/media/dj/STICK" or "/Volumes/STICK".
    std::string device;       ///< The device: "/dev/sdb1", "disk4s1" or "\\?\Volume{...}\".
    std::string label;        ///< The volume label, or empty.
    std::string volume_id;    ///< The UUID or serial number of the file system, or empty.
    std::string file_system;  ///< The file system: "vfat", "exfat", "msdos", "NTFS" and so on.
    bool removable{false};    ///< A USB drive, a memory card or another drive that a person can remove.
    bool read_only{false};    ///< The volume is mounted read only.
    u64 total_bytes{0};       ///< The size of the volume, or 0 when it is not known.
    u64 free_bytes{0};        ///< The free space for the user, or 0 when it is not known.

    /// Compares all the fields.
    friend bool operator==(const Drive&, const Drive&) = default;
};

/// The difference between two lists of drives.
struct DriveChanges {
    std::vector<Drive> added;    ///< Drives that are in the new list only.
    std::vector<Drive> removed;  ///< Drives that are in the old list only.

    /// Tells if there is no change.
    [[nodiscard]] bool empty() const noexcept { return added.empty() && removed.empty(); }
};

/// Gives the volumes that the computer has mounted now, in the order of the system. The list has local
/// disks and removable drives. It does not have network shares, optical discs, or the pseudo and system
/// file systems. Each call reads the mount table of the system: on Linux /proc/self/mountinfo, on
/// macOS getmntinfo() with Disk Arbitration, and on Windows the drive letters.
[[nodiscard]] Result<std::vector<Drive>> list_drives();

/// Tells if two Drive values are the same volume at the same place: the root, the device and the volume
/// ID are the same. The free space and the size do not count.
[[nodiscard]] bool same_drive(const Drive& a, const Drive& b) noexcept;

/// Compares two lists of drives. A volume that another volume replaces at the same root (for example
/// a different USB drive on E:) is removed and added.
[[nodiscard]] DriveChanges diff_drives(std::span<const Drive> before, std::span<const Drive> after);

/// Gives the drive that holds a path: the drive with the longest root that the path is in. Windows
/// roots compare without case. Gives no value when no drive holds the path.
[[nodiscard]] std::optional<Drive> drive_of(std::span<const Drive> drives, std::string_view path_utf8);

/// Tells if a path is the root folder or is below it. Both are UTF-8. With fold_case, the compare
/// ignores the case of ASCII letters (Windows). Both separators "/" and "\" are accepted.
[[nodiscard]] bool path_is_within(std::string_view path, std::string_view root, bool fold_case) noexcept;

/// Reads the text of /proc/self/mountinfo (Linux). Gives a Drive with root, device, file_system and
/// read_only for each mount of a block device. Loop devices, RAM disks and pseudo file systems are not
/// in the list. Escaped characters in the paths ("\040" for a space) are decoded. This function is
/// in all builds, so that tests and benchmarks run on all platforms.
[[nodiscard]] std::vector<Drive> parse_mountinfo(std::string_view text);

/// Watches the mounted drives on a thread, and calls a function when drives are connected or removed.
class DriveWatcher {
public:
    /// Gives the drives now. The default is list_drives(). Tests give a different function.
    using Lister = std::function<Result<std::vector<Drive>>()>;
    /// Gets the changes. It runs on the thread of the watcher. It must not call stop().
    using Callback = std::function<void(const DriveChanges&)>;

    /// The settings of a watcher.
    struct Options {
        std::chrono::milliseconds interval{1000};  ///< The time between two reads of the mount table.
        bool removable_only{true};                 ///< When true, the watcher ignores fixed disks.
        Lister lister;                             ///< When empty, list_drives().
    };

    /// Makes a watcher that is not started.
    DriveWatcher(Callback callback, Options options);

    /// Makes a watcher with the default options.
    explicit DriveWatcher(Callback callback);

    /// Stops the thread.
    ~DriveWatcher();

    DriveWatcher(const DriveWatcher&) = delete;
    DriveWatcher& operator=(const DriveWatcher&) = delete;

    /// Reads the drives and starts the thread. The first callback, on the thread, gives all the drives
    /// that are connected now as added, so that a program handles the drives that were connected before
    /// it started. A failure of the first read gives its error, and the thread does not start.
    [[nodiscard]] Result<void> start();

    /// Stops the thread and waits for it. A second call does nothing.
    void stop();

    /// Asks the thread to read the mount table now, for example after a system notification.
    void poll_now();

    /// Gives the drives of the last read.
    [[nodiscard]] std::vector<Drive> drives() const;

    /// Gives the last error of the lister, when the last read failed. The watcher keeps the old list.
    [[nodiscard]] std::optional<Error> last_error() const;

private:
    /// Reads the drives and keeps only the drives that the options permit.
    Result<std::vector<Drive>> read_drives();

    /// The body of the thread.
    void run();

    Callback callback_;
    Options options_;
    std::thread thread_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_{false};
    bool poll_{false};
    std::vector<Drive> drives_;
    std::vector<Drive> pending_;  // The first list, which the thread gives as added.
    std::optional<Error> error_;
};

}  // namespace dc::fs
