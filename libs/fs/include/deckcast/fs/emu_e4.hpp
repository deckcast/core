// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of the volumes of the E-mu E4 samplers (EOS: E4, E4X, E4XT, E6400, E-Synth, Emulator 4 and the Ultra
/// series), as on the E-mu sound library CD-ROMs. No public description of this format exists: the layout comes from a
/// black-box study of library CD-ROMs that the requester owns. No program source was read.
///
/// The volume has blocks of 512 bytes. Block 0 starts with "EMU3" and has 32-bit little-endian fields: the blocks of
/// the volume, the start and the blocks of the folder table, of the file table and of the cluster map, the first block
/// of the data, the clusters, and the blocks in each cluster (2048 on the CD-ROMs: 1 MiB). The folder table has
/// entries of 32 bytes: the name (16 bytes) and the blocks of the file table that list the files of the folder. A file
/// entry has the name, the first cluster, the clusters, the blocks in the last cluster, the bytes in the last block and
/// a type of 4 characters ("E4B0" for a bank). The cluster map has one 16-bit entry for each cluster: the next cluster
/// of the file, or 7FFFh for the last one. The reader gives the folders and the files as Entry values, as the other
/// readers of dc_fs do. A bank file ("E4B0") has the presets and the samples; see formats::read_emu_bank().

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The facts of an E4 volume, from block 0.
struct EmuE4Info {
    u64 blocks{0};              ///< The 512-byte blocks of the volume (a CD-ROM holds only the used part).
    u32 first_data_block{0};    ///< The block of cluster 1.
    u32 clusters{0};            ///< The clusters of the volume.
    u32 blocks_per_cluster{0};  ///< The 512-byte blocks in each cluster.
    usize folders{0};           ///< The folders.
    usize files{0};             ///< The files of all folders.
};

/// The E4 facts of a file.
struct EmuE4File {
    std::string type;      ///< The 4 characters of the type, for example "E4B0" for a bank.
    std::string raw_name;  ///< The name of the entry, without the padding.
    u32 first_cluster{0};  ///< The first cluster.
    u32 clusters{0};       ///< The clusters of the file.
};

/// An open E4 volume. The source must live longer than the volume.
class EmuE4Volume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const EmuE4Info& info() const noexcept { return info_; }
    /// Gives the root folder. It holds the folders of the volume.
    [[nodiscard]] const Entry& root() const noexcept { return root_; }
    /// Lists the folders of the root, or the files of a folder.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) const;
    /// Finds the entry of a path such as "/Winds/Bansuris.E4B". Case is ignored.
    [[nodiscard]] Result<Entry> find(std::string_view path) const;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out);
    /// Gives the E4 facts of a file.
    [[nodiscard]] Result<EmuE4File> file_info(const Entry& file) const;
    /// Calls visit for each folder and file with its path. visit returns false to stop.
    [[nodiscard]] Result<void> walk(
        const std::function<bool(const std::string& path, const Entry& entry)>& visit) const;

private:
    /// Lets open_emu_e4 fill the volume.
    friend Result<EmuE4Volume> open_emu_e4(BlockSource& source);

    /// One file of a folder.
    struct Record {
        Entry entry;     ///< The entry, with the extents of its data (byte offsets in the source).
        EmuE4File file;  ///< The E4 facts.
    };
    /// One folder of the root.
    struct Folder {
        Entry entry;               ///< The entry of the folder.
        std::vector<usize> files;  ///< The indexes of its records.
    };

    /// Keeps the source.
    explicit EmuE4Volume(BlockSource& source) noexcept : source_(&source) {}

    /// Reads the folder table, the file table and the cluster map, and makes the records.
    [[nodiscard]] Result<void> read_tables(std::span<const u8> header);

    BlockSource* source_;
    EmuE4Info info_;
    Entry root_;
    std::vector<Folder> folders_;
    std::vector<Record> records_;
};

/// Tells if a source holds an E4 volume: block 0 starts with "EMU3", and its table fields are in order.
[[nodiscard]] bool has_emu_e4(BlockSource& source);

/// Opens the E4 volume of a source. It fails with parse for a source without an E4 volume or with damaged tables.
[[nodiscard]] Result<EmuE4Volume> open_emu_e4(BlockSource& source);

}  // namespace dc::fs
