// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of the readers that keep all entries of a volume in a table in memory: the floppy and sampler
/// readers (ADFS, Akai, Amiga, Apple II, CP/M, Commodore, E-mu E4, Ensoniq) and the game disc readers (3DO, Xbox,
/// GameCube). Each record holds an entry, with the
/// byte extents of its data in the source, and the facts that the file system keeps for it. The base class reads
/// files through the extents, gives the facts of an entry, lists the folders of a tree of records, and compares names
/// without the case of ASCII letters. A reader gives only what is different for its file system.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/extent_read.hpp>
#include <deckcast/fs/volume.hpp>

#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs {

namespace detail {

/// Tells if two names are equal when the case of ASCII letters is ignored. The non-template part of
/// RecordVolume::names_match().
[[nodiscard]] bool record_names_match(std::string_view entry_name, std::string_view path_part) noexcept;

}  // namespace detail

/// One entry of a RecordVolume.
template <class Facts>
struct VolumeRecord {
    Entry entry;            ///< The entry, with the extents of its data (byte offsets in the source).
    Facts file{};           ///< The facts that the file system keeps for the entry.
    std::vector<u64> kids;  ///< The Entry::id values of the contents of a folder, for a reader that uses list_kids().
};

/// A volume whose entries are a table of records in memory. By default Entry::id n (from 1) names records_[n - 1],
/// and the root has the ID 0. The source must live longer than the volume.
template <class Facts>
class RecordVolume : public Volume {
public:
    /// Reads bytes of a file from a byte offset through its extents. The read stops at the end of the file. A part
    /// without storage (kHoleExtent) reads as zeros.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override {
        return read_byte_extents(*source_, file, offset, out);
    }

    /// Lists a folder in the order of its kids (see list_kids()). A reader that keeps its folders in another way
    /// overrides it.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override { return list_kids(folder); }

    /// Gives the facts of an entry. It fails with invalid_argument for the root and for an entry that is not a
    /// record of this volume.
    [[nodiscard]] Result<Facts> file_info(const Entry& entry) const {
        const Record* rec = record_of(entry);
        if (rec == nullptr) {
            return fail(ErrorCode::invalid_argument, "The entry is not a file or folder of this volume");
        }
        return rec->file;
    }

protected:
    /// One record of the table.
    using Record = VolumeRecord<Facts>;

    /// Keeps the source.
    explicit RecordVolume(BlockSource& source) noexcept : source_(&source) {}

    /// Compares a name in a path with the name of an entry: the case of ASCII letters is not significant.
    [[nodiscard]] bool names_match(std::string_view entry_name, std::string_view path_part) const override {
        return detail::record_names_match(entry_name, path_part);
    }

    /// Gives the index in records_ of an entry, or no index for the root and for an entry of another volume. The
    /// default takes Entry::id - 1. A reader with another ID scheme overrides it.
    [[nodiscard]] virtual std::optional<usize> record_index(const Entry& entry) const noexcept {
        if (entry.id == 0 || entry.id > records_.size()) {
            return std::nullopt;
        }
        return static_cast<usize>(entry.id - 1);
    }

    /// Gives the record of an entry, or nullptr for the root and for an entry of another volume.
    [[nodiscard]] const Record* record_of(const Entry& entry) const noexcept {
        const auto index = record_index(entry);
        return index ? &records_[*index] : nullptr;
    }

    /// Gives the contents of a folder by its Entry::id: root_kids_ for the root, else the kids of its record. The ID
    /// must be 0 or a record of this volume.
    [[nodiscard]] const std::vector<u64>& kids_of(u64 id) const noexcept {
        return id == 0 ? root_kids_ : records_[static_cast<usize>(id - 1)].kids;
    }

    /// Lists a folder in the order of its kids. It fails with invalid_argument for a file and for an entry of
    /// another volume.
    [[nodiscard]] Result<std::vector<Entry>> list_kids(const Entry& folder) const {
        if (!folder.folder || folder.id > records_.size()) {
            return fail(ErrorCode::invalid_argument, "The entry is not a folder of this volume");
        }
        const auto& kids = kids_of(folder.id);
        std::vector<Entry> out;
        out.reserve(kids.size());
        for (const u64 k : kids) {
            out.push_back(records_[static_cast<usize>(k - 1)].entry);
        }
        return out;
    }

    /// Adds a record to the end of the table and to the contents of a folder (0 for the root). It sets Entry::id and
    /// gives it.
    u64 add_record(u64 folder, Record record) {
        const u64 id = records_.size() + 1;
        record.entry.id = id;
        records_.push_back(std::move(record));
        (folder == 0 ? root_kids_ : records_[static_cast<usize>(folder - 1)].kids).push_back(id);
        return id;
    }

    /// Gives the entries of all records, in the order of the table.
    [[nodiscard]] std::vector<Entry> all_entries() const {
        std::vector<Entry> out;
        out.reserve(records_.size());
        for (const auto& rec : records_) {
            out.push_back(rec.entry);
        }
        return out;
    }

    BlockSource* source_;          ///< The source of the volume.
    std::vector<Record> records_;  ///< The records, by record_index().
    std::vector<u64> root_kids_;   ///< The contents of the root, for a reader that uses list_kids().
};

}  // namespace dc::fs
