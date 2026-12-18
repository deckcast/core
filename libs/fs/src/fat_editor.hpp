// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The editor of a FAT12, FAT16 or FAT32 volume on a drive (the VolumeWriter of FAT). FatImage uses it on a
/// MemoryDrive for floppy images, and open_volume_writer() uses it on a USB drive or an image file.

#include <deckcast/fs/volume_writer.hpp>

#include <array>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::detail {

/// Gives a volume label of 11 characters in upper case, padded with spaces; characters that FAT does not allow in a
/// label become '_'.
[[nodiscard]] std::array<char, 11> fat_label_field(std::string_view text);

/// A FAT volume that can be changed. The first FAT is in memory; the directory sectors go through a cache. Each
/// operation writes the file data at once and calls flush() at its end: the FAT copies, then the directory sectors,
/// then the FSInfo sector of FAT32.
class FatEditor final : public VolumeWriter {
public:
    /// Reads the boot sector and the first FAT of the volume of bytes at a byte offset. It fails with parse for a
    /// volume that is not FAT and with unsupported for a sector size that the drive cannot write in whole sectors.
    [[nodiscard]] static Result<std::unique_ptr<FatEditor>> open(RawDrive& drive, u64 offset, u64 bytes);

    /// Gives "FAT12", "FAT16" or "FAT32".
    [[nodiscard]] std::string file_system() const override;
    /// Gives the free clusters times the cluster size.
    [[nodiscard]] u64 free_bytes() const override;
    /// Gives 12, 16 or 32.
    [[nodiscard]] u32 fat_bits() const noexcept { return bits_; }

    /// Takes clusters, writes the data and then the entries. A file must be smaller than 4 GiB.
    [[nodiscard]] Result<void> add_file(std::string_view path, u64 size, const FileDataReader& read,
                                        const AddFileOptions& options = {}) override;
    using VolumeWriter::add_file;
    /// Makes each missing folder of the path (or only the last one) with "." and "..".
    [[nodiscard]] Result<void> make_folder(std::string_view path, const DateTime& modified = {},
                                           bool parents = false) override;
    /// Deletes the files and folders inside a folder first, then the entry, then frees the clusters.
    [[nodiscard]] Result<void> remove(std::string_view path) override;
    /// Writes the new entries first, then deletes the old ones; a folder keeps its ".." link.
    [[nodiscard]] Result<void> rename(std::string_view path, std::string_view new_name) override;
    /// Writes the FAT copies, the directory sectors and FSInfo, then flushes the drive.
    [[nodiscard]] Result<void> flush() override;

    /// Sets the volume label in the boot sector and in the root folder (up to 11 characters, put in upper case).
    /// An empty label removes the label entry of the root folder.
    [[nodiscard]] Result<void> set_label(std::string_view label);
    /// Puts boot code in the boot sector and keeps its BIOS parameter block and its signature. The sector must have
    /// 512 bytes and the signature 55h AAh.
    [[nodiscard]] Result<void> set_boot_sector(std::span<const u8> sector);

private:
    struct Found;

    /// Keeps the drive and the place of the volume.
    FatEditor(RawDrive& drive, u64 offset) noexcept : drive_(drive), offset_(offset) {}

    /// Gives the value of a FAT entry of the first FAT.
    [[nodiscard]] u32 fat_get(u32 cluster) const noexcept;
    /// Sets a FAT entry (FAT32 keeps the top 4 bits) and marks its sectors to write.
    void fat_set(u32 cluster, u32 value) noexcept;
    /// Gives the byte offset (from the volume start) of a cluster.
    [[nodiscard]] u64 cluster_offset(u32 cluster) const noexcept;
    /// Tells if a FAT value ends a chain.
    [[nodiscard]] bool chain_end(u32 value) const noexcept;
    /// Gives the end mark of a chain.
    [[nodiscard]] u32 end_mark() const noexcept;
    /// Gives the clusters of a chain. It fails with parse for a loop or a bad link.
    [[nodiscard]] Result<std::vector<u32>> chain(u32 first) const;
    /// Takes free clusters (the next ones after the last allocation first) and links them. It fails with io.
    [[nodiscard]] Result<std::vector<u32>> allocate(u32 count);
    /// Frees a chain.
    void release(u32 first);
    /// Gives the cluster of the root folder: 0 for the fixed root folder of FAT12 and FAT16.
    [[nodiscard]] u32 root() const noexcept { return bits_ == 32 ? root_cluster_ : 0; }
    /// Gives the byte offsets of the 32-byte entries of a folder.
    [[nodiscard]] Result<std::vector<u64>> folder_slots(u32 folder) const;
    /// Gives the cached bytes of the 32-byte entry at a byte offset, reading its sector when needed.
    [[nodiscard]] Result<u8*> entry_at(u64 at) const;
    /// Marks the sector of an entry to write.
    void touch(u64 at);
    /// Reads the entries of a folder with their long names.
    [[nodiscard]] Result<std::vector<Found>> entries(u32 folder) const;
    /// Finds the folder of a path and the last name. It fails with not_found when a folder is missing.
    [[nodiscard]] Result<std::pair<u32, std::string>> parent_of(std::string_view path) const;
    /// Finds an entry by name in a folder. It fails with not_found.
    [[nodiscard]] Result<Found> lookup(u32 folder, std::string_view name) const;
    /// Writes the entries of a new name in a folder, and extends a subfolder when it is full. It gives the byte
    /// offset of the short entry.
    [[nodiscard]] Result<u64> write_entry(u32 folder, std::string_view name, u8 attributes, u32 cluster, u32 size,
                                          const DateTime& modified);
    /// Marks the entries of a found name as deleted.
    Result<void> erase_entry(const Found& found);
    /// Deletes a path without the flush at the end.
    [[nodiscard]] Result<void> remove_now(std::string_view path);
    /// Writes zeros to a cluster, through the cache when its sectors are there.
    [[nodiscard]] Result<void> clear_cluster(u32 cluster);
    /// Writes the data of a file to its clusters, in runs of next clusters.
    [[nodiscard]] Result<void> write_data(const std::vector<u32>& clusters, u64 size, const FileDataReader& read,
                                          const AddFileOptions& options);

    /// One cached sector of a folder.
    struct Sector {
        std::vector<u8> bytes;  ///< The bytes of the sector.
        bool dirty{false};      ///< Changed since the last flush.
    };

    RawDrive& drive_;
    u64 offset_;
    u32 bits_{12};
    u32 sector_bytes_{512};
    u32 cluster_sectors_{1};
    u32 reserved_{1};
    u32 fats_{2};
    u32 fat_sectors_{0};
    u32 root_entries_{0};
    u32 root_cluster_{0};
    u32 clusters_{0};
    u32 fsinfo_{0};
    u32 active_fat_{0};
    bool mirror_{true};
    u32 free_{0};
    u32 next_{2};
    std::vector<u8> fat_;
    std::vector<bool> fat_dirty_;
    mutable std::map<u64, Sector> sectors_;
    mutable u64 last_index_{~u64{0}};  ///< The sector of the last entry_at(), for a fast repeat.
    mutable u8* last_bytes_{nullptr};  ///< The cached bytes of that sector.
    std::vector<u64> dirty_;           ///< The changed directory sectors, in the order of the first change.
    std::vector<u8> boot_;
    bool boot_dirty_{false};
};

}  // namespace dc::fs::detail
