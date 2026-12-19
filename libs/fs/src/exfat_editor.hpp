// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The editor of an exFAT volume on a drive (the VolumeWriter of exFAT), from the exFAT file system specification
/// that Microsoft published in 2019.

#include "volume_editor.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::detail {

/// An exFAT volume that can be changed. The allocation bitmap and the up-case table are in memory; the FAT and the
/// folders go through the sector cache. A file gets a contiguous run of clusters with no FAT chain when the volume
/// has one, else a FAT chain. Each operation sets the VolumeDirty flag first and clears it in flush().
class ExfatEditor final : public VolumeEditor {
public:
    /// Reads the boot sector, the allocation bitmap and the up-case table of the volume of bytes at a byte offset. It
    /// fails with parse for a volume that is not exFAT and with unsupported for a volume with two FATs (TexFAT).
    [[nodiscard]] static Result<std::unique_ptr<ExfatEditor>> open(RawDrive& drive, u64 offset, u64 bytes);

    /// Gives "exFAT".
    [[nodiscard]] std::string file_system() const override { return "exFAT"; }
    /// Gives the free clusters of the bitmap times the cluster size.
    [[nodiscard]] u64 free_bytes() const override;

    /// Takes clusters, writes the data, then the bitmap and the FAT, then the entry set.
    [[nodiscard]] Result<void> add_file(std::string_view path, u64 size, const FileDataReader& read,
                                        const AddFileOptions& options = {}) override;
    using VolumeWriter::add_file;
    /// Makes each missing folder of the path (or only the last one) with one cleared cluster.
    [[nodiscard]] Result<void> make_folder(std::string_view path, const DateTime& modified = {},
                                           bool parents = false) override;
    /// Deletes the files and folders inside a folder first, then the entry set, then frees the clusters.
    [[nodiscard]] Result<void> remove(std::string_view path) override;
    /// Writes a new entry set with the new name and the old values, then deletes the old set.
    [[nodiscard]] Result<void> rename(std::string_view path, std::string_view new_name) override;
    /// Writes the bitmap, the FAT and folder sectors, clears VolumeDirty and flushes the drive.
    [[nodiscard]] Result<void> flush() override;

private:
    /// A folder: its clusters and the place of its entry set in its parent folder.
    struct Folder {
        u32 first{0};            ///< The first cluster.
        bool contiguous{false};  ///< The clusters follow each other with no FAT chain (NoFatChain).
        u64 size{0};             ///< The data length (0 for the root folder, which has a FAT chain).
        std::vector<u64> set;    ///< The byte offsets of the entries of its set (empty for the root folder).
        u32 parent{0};           ///< The first cluster of its parent folder (0 for the root folder).
    };
    /// One name in a folder: its entry set and the values of its stream.
    struct Found {
        std::vector<u64> slots;  ///< The byte offsets of the File entry and its secondary entries.
        std::u16string name;     ///< The name.
        std::u16string key;      ///< The name in upper case, from the up-case table of the volume.
        u16 attributes{0};       ///< The file attributes.
        u32 first{0};            ///< The first cluster, 0 for no clusters.
        bool contiguous{false};  ///< NoFatChain.
        u64 size{0};             ///< The data length.
        u32 parent{0};           ///< The first cluster of the folder that holds the name.

        /// Tells if the name is a folder.
        [[nodiscard]] bool folder() const noexcept { return (attributes & 0x10U) != 0; }
        /// Gives the folder of the name.
        [[nodiscard]] Folder as_folder() const { return Folder{first, contiguous, size, slots, parent}; }
    };
    /// The clusters of a new allocation.
    struct Run {
        std::vector<u32> clusters;  ///< The clusters, in order.
        bool contiguous{false};     ///< The clusters follow each other and have no FAT chain.
    };

    /// Keeps the drive and the place of the volume.
    ExfatEditor(RawDrive& drive, u64 offset) noexcept : VolumeEditor(drive, offset) {}

    /// Gives the byte offset (from the volume start) of a cluster of the cluster heap.
    [[nodiscard]] u64 cluster_offset(u32 cluster) const noexcept override;
    /// Gives the cluster size in bytes.
    [[nodiscard]] u64 cluster_bytes() const noexcept { return u64{sector_bytes_} << cluster_shift_; }
    /// Tells if the bitmap marks a cluster as used.
    [[nodiscard]] bool used(u32 cluster) const noexcept;
    /// Sets the bit of a cluster in the bitmap and counts the free clusters.
    void set_used(u32 cluster, bool on) noexcept;
    /// Gives the FAT entry of a cluster.
    [[nodiscard]] Result<u32> fat_get(u32 cluster) const;
    /// Sets the FAT entry of a cluster.
    [[nodiscard]] Result<void> fat_set(u32 cluster, u32 value);
    /// Gives the clusters of a FAT chain. It fails with parse for a loop or a bad link.
    [[nodiscard]] Result<std::vector<u32>> chain(u32 first) const;
    /// Gives the first cluster of a run of free clusters, or 0 when there is none.
    [[nodiscard]] u32 find_run(u32 count) const noexcept;
    /// Takes count free clusters: a contiguous run when there is one, else a FAT chain. It fails with io.
    [[nodiscard]] Result<Run> allocate(u32 count);
    /// Frees the clusters of a stream (a run or a FAT chain).
    [[nodiscard]] Result<void> release(u32 first, bool contiguous, u64 size);
    /// Gives the byte offsets of the 32-byte entries of a folder.
    [[nodiscard]] Result<std::vector<u64>> folder_slots(const Folder& folder) const;
    /// Gives the name of an entry set at its offsets in a folder.
    [[nodiscard]] Found found_of(std::span<const u8> set, std::vector<u64> slots, u32 parent) const;
    /// Reads the entry sets of a folder. A set with a bad checksum is not used.
    [[nodiscard]] Result<const std::vector<Found>*> entries(const Folder& folder) const;
    /// Finds the folder of a path and the last name. It fails with not_found when a folder is missing.
    [[nodiscard]] Result<std::pair<Folder, std::string>> parent_of(std::string_view path) const;
    /// Finds an entry set by name in a folder. It fails with not_found.
    [[nodiscard]] Result<Found> lookup(const Folder& folder, std::string_view name) const;
    /// Gives the UTF-16 units of a name in upper case, from the up-case table of the volume.
    [[nodiscard]] std::u16string upcase(const std::u16string& name) const;
    /// Makes the entry set of a name: the File entry, the Stream Extension entry and the File Name entries.
    [[nodiscard]] std::vector<u8> make_set(const std::u16string& name, u16 attributes, const DateTime& modified,
                                           bool contiguous, u32 first, u64 size) const;
    /// Writes an entry set in free entries of a folder, and extends the folder when it is full. It gives the byte
    /// offsets of the entries.
    [[nodiscard]] Result<std::vector<u64>> write_set(Folder& folder, std::span<u8> set);
    /// Adds one cleared cluster to a folder, and writes the new size in its entry set.
    [[nodiscard]] Result<void> extend(Folder& folder);
    /// Computes the checksum of the entry set at the offsets again and writes it.
    [[nodiscard]] Result<void> reseal(const std::vector<u64>& slots);
    /// Clears the InUse bit of each entry of the set of a name, or sets it again.
    [[nodiscard]] Result<void> set_in_use(const Found& found, bool on);
    /// Deletes a path without the flush at the end.
    [[nodiscard]] Result<void> remove_now(std::string_view path);
    /// Sets the VolumeDirty flag of the boot sector before the first change after a flush.
    [[nodiscard]] Result<void> begin_change();

    u32 cluster_shift_{0};
    u64 fat_offset_{0};
    u64 heap_offset_{0};
    u32 clusters_{0};
    u32 root_cluster_{0};
    u32 free_{0};
    u32 next_{2};
    std::vector<u8> bitmap_;
    std::vector<u32> bitmap_clusters_;
    DirtySectors bitmap_dirty_;
    mutable FolderListings<Found> listings_;
    std::vector<u16> upcase_;
    std::vector<u8> boot_;
    bool was_dirty_{false};  ///< VolumeDirty was set when the volume opened: it stays set.
    bool changing_{false};   ///< VolumeDirty is set on the drive for the current change.
};

}  // namespace dc::fs::detail
