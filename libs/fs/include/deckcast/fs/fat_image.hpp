// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// FAT12 and FAT16 images in memory, as on floppy disks: the table of the standard floppy formats, a new formatted
/// image, and changes to the files and folders of an image (add, delete, rename, make a folder, change the label and
/// the boot code). The layout comes from the public FAT description of Microsoft ("FAT: General Overview of On-Disk
/// Format") and the public BIOS parameter block tables of the floppy formats. Use open_fat() to read the result.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs {

/// A floppy disk format with the values of its BIOS parameter block.
struct FloppyFormat {
    std::string_view name;      ///< A short name, for example "1.44 MB" or "DMF 1.68 MB".
    u16 cylinders{0};           ///< The cylinders (tracks on each side).
    u8 heads{0};                ///< The sides: 1 or 2.
    u8 sectors_per_track{0};    ///< The sectors on each track.
    u8 media{0};                ///< The media descriptor byte.
    u8 sectors_per_cluster{0};  ///< The sectors of a cluster.
    u16 root_entries{0};        ///< The entries of the root folder.
    u16 fat_sectors{0};         ///< The sectors of one FAT. The disk has two.

    /// Gives the sectors of the disk.
    [[nodiscard]] u32 sectors() const noexcept { return u32{cylinders} * heads * sectors_per_track; }
    /// Gives the bytes of the disk (512-byte sectors).
    [[nodiscard]] u64 bytes() const noexcept { return u64{sectors()} * 512; }
};

/// Gives the floppy formats: the standard formats from 160 KB to 2.88 MB, the two DMF formats of 1.68 MB and the
/// extra formats with more tracks or more sectors (200 KB to 1.72 MB).
[[nodiscard]] std::span<const FloppyFormat> floppy_formats() noexcept;

/// Finds the first format of a disk size in bytes, or gives nullptr. 1,474,560 bytes gives "1.44 MB", and
/// 1,720,320 bytes gives "DMF 1.68 MB".
[[nodiscard]] const FloppyFormat* find_floppy_format(u64 bytes) noexcept;

/// Finds a format by its name, for example "1.44 MB", or gives nullptr.
[[nodiscard]] const FloppyFormat* find_floppy_format(std::string_view name) noexcept;

/// The options of a new floppy image.
struct FloppyOptions {
    std::string label;            ///< The volume label: up to 11 characters, put in upper case. Empty gives no label.
    u32 volume_id{0};             ///< The volume serial number.
    std::string oem{"MSDOS5.0"};  ///< The OEM name of the boot sector (8 characters, padded with spaces).
};

/// Makes a formatted FAT12 image of a floppy format: the boot sector, two empty FATs and an empty root folder. The
/// boot code shows "Not a system disk" and waits for a key, then starts the next boot device (INT 18h).
[[nodiscard]] Result<std::vector<u8>> make_floppy_image(const FloppyFormat& format, const FloppyOptions& options = {});

/// A FAT12 or FAT16 image in memory that can be changed. A path has '/' between the names, with or without a '/' at
/// the start; the names match without regard to the case of ASCII letters, as on Windows. Each change writes the
/// directory entries (with long names when the name is not a valid 8.3 name), both FATs and the data at once.
class FatImage {
public:
    /// Checks the boot sector of the bytes and keeps them. It fails with parse for bytes that are not a FAT12 or FAT16
    /// volume and with unsupported for FAT32 and for a sector size other than 512.
    [[nodiscard]] static Result<FatImage> open(std::vector<u8> bytes);

    /// Gives the bytes of the image.
    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return bytes_; }
    /// Gives the bytes of the image and leaves this image empty.
    [[nodiscard]] std::vector<u8> take() noexcept { return std::move(bytes_); }
    /// Tells if the volume is FAT12 (else FAT16).
    [[nodiscard]] bool fat12() const noexcept { return fat12_; }
    /// Gives the free bytes: the free clusters times the cluster size.
    [[nodiscard]] u64 free_bytes() const;

    /// Adds a file with the data to an existing folder. It fails with conflict when the name is in use (unless
    /// replace is true and the name is a file), with invalid_argument for a bad name and with io when the
    /// data or the entries do not fit.
    [[nodiscard]] Result<void> add_file(std::string_view path, std::span<const u8> data, const DateTime& modified = {},
                                        bool replace = false);
    /// Makes a folder in an existing folder, with its "." and ".." entries. parents also makes the missing folders
    /// of the path. A folder that is there already is not an error.
    [[nodiscard]] Result<void> make_folder(std::string_view path, const DateTime& modified = {}, bool parents = false);
    /// Deletes a file, or a folder with all of its files and folders. It fails with not_found when the path is not
    /// there and with invalid_argument for the root folder.
    [[nodiscard]] Result<void> remove(std::string_view path);
    /// Gives a new name to a file or a folder in the same folder. It fails with conflict when the new name is in use.
    [[nodiscard]] Result<void> rename(std::string_view path, std::string_view new_name);
    /// Sets the volume label in the boot sector and in the root folder (up to 11 characters, put in upper case).
    /// An empty label removes the label entry of the root folder.
    [[nodiscard]] Result<void> set_label(std::string_view label);
    /// Puts boot code in the boot sector and keeps its BIOS parameter block (bytes 3 to 61) and its signature. The
    /// sector must have 512 bytes and the signature 55h AAh.
    [[nodiscard]] Result<void> set_boot_sector(std::span<const u8> sector);

private:
    struct Found;

    /// Gives the value of a FAT entry.
    [[nodiscard]] u32 fat_get(u32 cluster) const noexcept;
    /// Sets a FAT entry in each copy of the FAT.
    void fat_set(u32 cluster, u32 value) noexcept;
    /// Gives the byte offset of a cluster.
    [[nodiscard]] u64 cluster_offset(u32 cluster) const noexcept;
    /// Tells if a FAT value ends a chain.
    [[nodiscard]] bool chain_end(u32 value) const noexcept;
    /// Gives the clusters of a chain. It fails with parse for a loop or a bad link.
    [[nodiscard]] Result<std::vector<u32>> chain(u32 first) const;
    /// Takes free clusters and links them into a chain. It fails with io.
    [[nodiscard]] Result<std::vector<u32>> allocate(u32 count);
    /// Frees a chain.
    void release(u32 first);
    /// Gives the byte offsets of the 32-byte entries of a folder (0 is the root folder).
    [[nodiscard]] Result<std::vector<u64>> folder_slots(u32 folder) const;
    /// Reads the entries of a folder with their long names.
    [[nodiscard]] Result<std::vector<Found>> entries(u32 folder) const;
    /// Finds the folder of a path and the last name. It fails with not_found when a folder is missing.
    [[nodiscard]] Result<std::pair<u32, std::string>> parent_of(std::string_view path) const;
    /// Finds an entry by name in a folder. It fails with not_found.
    [[nodiscard]] Result<Found> lookup(u32 folder, std::string_view name) const;
    /// Writes the entries of a new name in a folder, and extends a subfolder when it is full.
    [[nodiscard]] Result<void> write_entry(u32 folder, std::string_view name, u8 attributes, u32 cluster, u32 size,
                                           const DateTime& modified);
    /// Marks the entries of a found name as deleted.
    void erase_entry(const Found& found);

    std::vector<u8> bytes_;
    bool fat12_{true};
    u32 sector_bytes_{512};
    u32 cluster_sectors_{1};
    u32 reserved_{1};
    u32 fats_{2};
    u32 fat_sectors_{0};
    u32 root_entries_{0};
    u32 clusters_{0};
};

}  // namespace dc::fs
