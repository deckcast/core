// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of GameCube discs, and of the data of a decrypted Wii partition, which has the same layout. The layout
/// comes from the public documents "Yet Another GameCube Documentation" (chapter 13) and the WiiBrew page "Wii disc".
/// All numbers are big-endian.
///
/// The disc starts with a header (the game ID, the maker, the title and the magic number), then has the apploader, the
/// main program (DOL) and the file table (FST). The FST has entries of 12 bytes, then the names. A folder entry gives
/// the number of the entry after its contents, so the table is a tree in depth-first order. On a Wii disc the offsets
/// of files, the DOL and the FST are in units of 4 bytes.
///
/// The volume shows two folders, as other tools extract a disc: "sys" with the header, the apploader, the program and
/// the file table, and "files" with the files of the disc.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/record_volume.hpp>

#include <optional>
#include <string>

namespace dc::fs {

/// The console of a Nintendo optical disc.
enum class NintendoDiscKind : u8 {
    gamecube,  ///< A GameCube disc.
    wii,       ///< A Wii disc, or the data of a Wii partition.
};

/// The facts of the header of a GameCube or Wii disc.
struct NintendoDiscInfo {
    NintendoDiscKind kind{NintendoDiscKind::gamecube};  ///< The console.
    std::string game_id;                                ///< The game code and the maker code, for example "GALE01".
    std::string title;                                  ///< The title of the header.
    u8 disc_number{0};                                  ///< The disc of a set, from 0.
    u8 version{0};                                      ///< The version of the disc.
    bool damaged{false};                                ///< The reader left out a damaged entry of the file table.
};

/// The facts of an entry: none, because the file table has only the name, the place and the size.
struct NintendoFile {};

/// An open GameCube disc or the data of a Wii partition. The source must live longer than the volume.
class NintendoVolume final : public RecordVolume<NintendoFile> {
public:
    /// Gives the facts of the header.
    [[nodiscard]] const NintendoDiscInfo& info() const noexcept { return info_; }

private:
    /// Lets open_nintendo_disc fill the volume.
    friend Result<NintendoVolume> open_nintendo_disc(BlockSource& source);

    /// Keeps the source.
    explicit NintendoVolume(BlockSource& source) noexcept : RecordVolume(source) {}

    /// Adds a file at a byte offset of the source to a folder. A file past the end of the source is left out.
    void add_file(u64 folder, std::string name, u64 offset, u64 bytes);
    /// Adds an empty folder to a folder and gives its ID.
    u64 add_folder(u64 parent, std::string name);
    /// Adds the files of the "sys" folder: the header, the apploader, the program and the file table.
    [[nodiscard]] Result<void> add_system_files(u64 dol_offset, u64 fst_offset, u64 fst_bytes);
    /// Adds the files of the file table to a folder.
    [[nodiscard]] Result<void> read_file_table(u64 offset, u64 bytes, u32 offset_shift, u64 folder);

    NintendoDiscInfo info_;
};

/// Reads the header of a GameCube or Wii disc, or gives nothing for another source.
[[nodiscard]] std::optional<NintendoDiscInfo> read_nintendo_header(BlockSource& source);

/// Tells if a source is a full Wii disc, with a partition table and encrypted partitions. encrypted_disc.hpp opens it.
[[nodiscard]] bool has_wii_partitions(BlockSource& source);

/// Opens a GameCube disc, or the decrypted data of a Wii partition. It fails with parse for another source or a damaged
/// file table, with unsupported for a full Wii disc (its partitions are encrypted), and with the errors of the source.
[[nodiscard]] Result<NintendoVolume> open_nintendo_disc(BlockSource& source);

}  // namespace dc::fs
