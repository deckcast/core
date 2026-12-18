// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Changes the files and folders of a FAT12, FAT16, FAT32, exFAT or NTFS volume on a drive in place: add a file,
/// make a folder, delete, rename. It is the write side of the readers (open_fat(), open_exfat(), open_ntfs()): a USB
/// drive, a memory card or a disk image file opened as a RawDrive.
///
/// A path has '/' between the names, with or without a '/' at the start. The names match without regard to the case
/// of ASCII letters, as on Windows. Each change writes its data first, then the allocation (FAT, bitmap), then the
/// directory entries, so that a stop between two writes leaves lost space at worst. Call flush() before the drive
/// closes.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace dc::fs {

/// Gives bytes of the data of a new file: it fills out with the bytes from offset.
using FileDataReader = std::function<Result<void>(u64 offset, std::span<u8> out)>;

/// The options of VolumeWriter::add_file().
struct AddFileOptions {
    DateTime modified;                         ///< The date of the file. Not set gives 1980-01-01 on FAT.
    bool replace{false};                       ///< Replace a file of the same name (never a folder).
    std::function<void(f64)> progress;         ///< Gets 0 to 1 while the data is written.
    const std::atomic<bool>* cancel{nullptr};  ///< Stops the write of the data; the file is not added then.
};

/// A volume that can be changed. Each operation is complete when it returns; flush() writes the caches of the drive.
class VolumeWriter {
public:
    /// Frees the writer.
    virtual ~VolumeWriter() = default;
    /// Makes a writer.
    VolumeWriter() = default;
    VolumeWriter(const VolumeWriter&) = delete;
    VolumeWriter& operator=(const VolumeWriter&) = delete;

    /// Gives the name of the file system: "FAT12", "FAT16", "FAT32", "exFAT" or "NTFS".
    [[nodiscard]] virtual std::string file_system() const = 0;
    /// Gives the free bytes.
    [[nodiscard]] virtual u64 free_bytes() const = 0;

    /// Adds a file of size bytes to an existing folder. read gives the data. It fails with conflict when the name is
    /// in use (unless options.replace and the name is a file), with invalid_argument for a bad name or a size that
    /// the file system does not allow, with io when the volume is full, and with conflict on a cancel.
    [[nodiscard]] virtual Result<void> add_file(std::string_view path, u64 size, const FileDataReader& read,
                                                const AddFileOptions& options = {}) = 0;
    /// Adds a file with the data in memory.
    [[nodiscard]] Result<void> add_file(std::string_view path, std::span<const u8> data,
                                        const AddFileOptions& options = {});
    /// Makes a folder in an existing folder. parents also makes the missing folders of the path. A folder that is
    /// there already is not an error.
    [[nodiscard]] virtual Result<void> make_folder(std::string_view path, const DateTime& modified = {},
                                                   bool parents = false) = 0;
    /// Deletes a file, or a folder with all of its files and folders. It fails with not_found when the path is not
    /// there and with invalid_argument for the root folder.
    [[nodiscard]] virtual Result<void> remove(std::string_view path) = 0;
    /// Gives a new name to a file or a folder in the same folder. It fails with conflict when the new name is in use.
    [[nodiscard]] virtual Result<void> rename(std::string_view path, std::string_view new_name) = 0;
    /// Writes the caches of the drive.
    [[nodiscard]] virtual Result<void> flush() = 0;
};

/// Opens the FAT12, FAT16, FAT32, exFAT or NTFS volume of bytes at a byte offset of the drive for changes. It fails
/// with unsupported for another file system (or a volume that is not clean), with parse for a damaged volume and
/// with the errors of the drive.
[[nodiscard]] Result<std::unique_ptr<VolumeWriter>> open_volume_writer(RawDrive& drive, u64 offset, u64 bytes);

/// Tells if open_volume_writer() refuses the volume until a disk check (chkdsk on Windows) makes it clean: an NTFS
/// volume with the dirty flag, or with a log that Windows did not close (hibernation, Fast Startup, a removal
/// without "Safely remove"). FAT and exFAT volumes give false. It fails with the errors of the drive and of a
/// damaged volume.
[[nodiscard]] Result<bool> volume_needs_check(RawDrive& drive, u64 offset, u64 bytes);

/// Tells if open_volume_writer() knows the file system at the offset (it reads the boot sector only).
[[nodiscard]] bool can_write_volume(RawDrive& drive, u64 offset);

}  // namespace dc::fs
