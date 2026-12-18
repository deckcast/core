// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts that the editors of the FAT, exFAT and NTFS volumes share: a cache of the metadata sectors, the write of
/// file data in runs of next clusters, and the path and name helpers.

#include <deckcast/fs/volume_writer.hpp>

#include <algorithm>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::detail {

/// Splits a path into its names. Empty names (from "//" or a '/' at the start or the end) are not kept.
[[nodiscard]] std::vector<std::string> path_names(std::string_view path);

/// Gives the UTF-8 text of a UTF-16 name. An unpaired surrogate is kept as a 3-byte sequence.
[[nodiscard]] std::string utf8_of(const std::u16string& name);

/// Tells if a name is not valid for Windows: empty, "." or "..", longer than 255 bytes, or with a control character
/// or one of \ / : * ? " < > |.
[[nodiscard]] bool bad_windows_name(std::string_view name) noexcept;

/// Gives the path of a name in a folder path: "/A" and "B" give "/A/B".
[[nodiscard]] std::string child_path(std::string_view folder, std::string_view name);

/// The changed sectors of a table that an editor keeps in memory (a FAT, a bitmap): a mark for each sector and the
/// list of the marked ones, so that a write does not look at each sector.
class DirtySectors {
public:
    /// Sets the count of sectors and clears the marks.
    void reset(usize count) {
        flags_.assign(count, 0);
        list_.clear();
    }
    /// Marks a sector.
    void mark(usize index) {
        if (flags_[index] == 0) {
            flags_[index] = 1;
            list_.push_back(index);
        }
    }
    /// Gives the marked sectors in order and clears the marks.
    [[nodiscard]] std::vector<usize> take() {
        std::vector<usize> out;
        out.swap(list_);
        std::sort(out.begin(), out.end());
        for (const usize i : out) {
            flags_[i] = 0;
        }
        return out;
    }

private:
    std::vector<u8> flags_;
    std::vector<usize> list_;
};

/// The parsed entries of the folders that an editor read last, by the first cluster of the folder. An editor drops
/// the list of a folder when it changes an entry of that folder.
template <class Item>
class FolderListings {
public:
    /// Gives the list of a folder, or nullptr when it is not kept.
    [[nodiscard]] const std::vector<Item>* find(u32 folder) const {
        const auto it = map_.find(folder);
        return it == map_.end() ? nullptr : &it->second;
    }
    /// Keeps the list of a folder (all the lists are dropped first when there are many) and gives it.
    const std::vector<Item>& store(u32 folder, std::vector<Item> items) {
        if (map_.size() >= 64) {
            map_.clear();
        }
        return map_[folder] = std::move(items);
    }
    /// Gives the list of a folder to change it in place (after a change of the folder that the editor knows), or
    /// nullptr when it is not kept.
    [[nodiscard]] std::vector<Item>* edit(u32 folder) {
        const auto it = map_.find(folder);
        return it == map_.end() ? nullptr : &it->second;
    }
    /// Drops the list of a folder.
    void drop(u32 folder) { map_.erase(folder); }

private:
    std::map<u32, std::vector<Item>> map_;
};

/// The base of an editor of a volume on a drive. It keeps metadata sectors (folders, records) in a cache that writes
/// the changed sectors in the order of their place, and it writes the data of a new file in large runs.
class VolumeEditor : public VolumeWriter {
protected:
    /// Keeps the drive and the byte offset of the volume.
    VolumeEditor(RawDrive& drive, u64 offset) noexcept : drive_(drive), offset_(offset) {}

    /// Gives the byte offset (from the volume start) of a cluster of the data area.
    [[nodiscard]] virtual u64 cluster_offset(u32 cluster) const noexcept = 0;

    /// Gives the cached bytes at a byte offset of the volume, reading their sector when needed. The bytes that
    /// follow are valid to the end of that sector.
    [[nodiscard]] Result<u8*> bytes_at(u64 at) const;
    /// Marks the cached sector of a byte offset to write.
    void touch(u64 at);
    /// Puts zeros in the whole sectors of a range, in the cache, and marks them to write.
    void clear_range(u64 at, u64 length);
    /// Removes the sectors of a range from the cache (their data was written past the cache).
    void forget_range(u64 at, u64 length);
    /// Writes the changed cached sectors in the order of their place. Then it makes the cache empty when it is large.
    [[nodiscard]] Result<void> write_cached();

    /// Writes the data of a file to its clusters: each run of next clusters with writes of up to 4 MiB. The bytes
    /// after the end of the data become zero. It sends the progress and stops on a cancel (conflict).
    [[nodiscard]] Result<void> write_runs(std::span<const u32> clusters, u64 cluster_bytes, u64 size,
                                          const FileDataReader& read, const AddFileOptions& options);

    RawDrive& drive_;        ///< The drive of the volume.
    u64 offset_;             ///< The byte offset of the volume on the drive.
    u32 sector_bytes_{512};  ///< The sector size of the volume.

private:
    /// One cached sector.
    struct Sector {
        std::vector<u8> bytes;  ///< The bytes of the sector.
        bool dirty{false};      ///< Changed since the last write.
    };

    /// Marks a cached sector by its index.
    void mark(u64 index, Sector& sector);

    mutable std::map<u64, Sector> sectors_;
    mutable u64 last_index_{~u64{0}};  ///< The sector of the last bytes_at(), for a fast repeat.
    mutable u8* last_bytes_{nullptr};  ///< The cached bytes of that sector.
    std::vector<u64> dirty_;           ///< The changed sectors, in the order of the first change.
};

}  // namespace dc::fs::detail
