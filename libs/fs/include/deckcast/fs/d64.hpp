// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of Commodore 1541 disk images (D64), from the public description "D64 (Electronic form of a physical 1541
/// disk)" by Peter Schepers. A D64 file holds the 256-byte sectors of the disk, track by track: 35 tracks (174848
/// bytes) or 40 tracks (196608 bytes), each optionally followed by one error byte for each sector. Tracks 1 to 17 have
/// 21 sectors, 18 to 24 have 19, 25 to 30 have 18 and 31 to 40 have 17. Sector 18/0 holds the block availability map
/// (BAM), the disk name and the ID. The directory starts at 18/1 and follows a chain of sectors with 8 entries of 32
/// bytes in each. A file is a chain of sectors: the first two bytes of a sector give the next track and sector, and
/// track 0 marks the last sector, whose second byte is the last used byte. The reader gives the same Entry values as
/// the ISO 9660 reader. It also reads any sector by its track and sector, for devices that write their own layout on
/// 1541 disks (for example the E-mu SP-12 drum machine).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume.hpp>

#include <array>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The bytes of one 1541 sector.
inline constexpr usize kD64SectorBytes = 256;

/// Gives the sectors of a 1541 track (1 to 40), or 0 for a track that does not exist.
[[nodiscard]] u32 d64_sectors_in_track(u32 track) noexcept;

/// Gives the byte offset of a sector in a D64 file, or no value for a track or sector that does not exist.
[[nodiscard]] Result<u64> d64_sector_offset(u32 track, u32 sector) noexcept;

/// The facts of a D64 image.
struct D64Info {
    u32 tracks{35};               ///< The tracks of the image: 35 or 40.
    bool has_error_bytes{false};  ///< The image has one error byte for each sector after the sectors.
    std::string label;            ///< The disk name, without the $A0 padding.
    std::string id;               ///< The two characters of the disk ID.
    std::string dos_type;         ///< The DOS type, usually "2A".
    u32 free_blocks{0};  ///< The free sectors of tracks 1 to 35, from the BAM (the directory track is left out).
    usize deleted{0};    ///< The directory entries of scratched (deleted) files.
};

/// The Commodore facts of a file.
struct D64File {
    u8 type{0};            ///< The file type byte of the directory entry, for example $82 for a closed PRG file.
    bool locked{false};    ///< Bit 6: the file is locked (">").
    bool closed{true};     ///< Bit 7: the file was closed. A file that was not closed is a "splat" file ("*").
    u8 first_track{0};     ///< The first track of the file.
    u8 first_sector{0};    ///< The first sector of the file.
    u16 blocks{0};         ///< The size in sectors from the directory entry.
    u8 record_length{0};   ///< The record length of a REL file, else 0.
    std::string raw_name;  ///< The 16 bytes of the PETSCII name, without the $A0 padding.
};

/// Gives the name of the file type in the low three bits: "DEL", "SEQ", "PRG", "USR" or "REL".
[[nodiscard]] const char* d64_type_name(u8 type) noexcept;

/// An open D64 image. The source must live longer than the volume.
class D64Volume final : public Volume {
public:
    /// Gives the facts of the image.
    [[nodiscard]] const D64Info& info() const noexcept { return info_; }
    /// Lists the files of the root folder in the order of the directory.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Finds the entry of a path such as "/GAME.prg". Case is ignored.
    [[nodiscard]] Result<Entry> find(std::string_view path) override;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Gives the Commodore facts of a file.
    [[nodiscard]] Result<D64File> file_info(const Entry& file) const;
    /// Reads the 256 bytes of a sector by its track (1 to 40) and sector.
    [[nodiscard]] Result<void> read_sector(u32 track, u32 sector, std::span<u8, kD64SectorBytes> out);
    /// Gives the error byte of a sector (1 is no error), or 1 when the image has no error bytes.
    [[nodiscard]] Result<u8> error_byte(u32 track, u32 sector);

private:
    /// Lets open_d64 fill the volume.
    friend Result<D64Volume> open_d64(BlockSource& source);

    /// One file of the directory.
    struct Record {
        Entry entry;   ///< The entry, with the extents of its data (byte offsets in the image).
        D64File file;  ///< The Commodore facts.
    };

    /// Keeps the source.
    explicit D64Volume(BlockSource& source) noexcept : source_(&source) {}

    /// Follows the sector chain of a file from its first sector and gives the extents of its bytes.
    [[nodiscard]] Result<std::vector<Extent>> chain(u32 track, u32 sector);
    /// Reads the directory chain from 18/1 and makes the records.
    [[nodiscard]] Result<void> read_directory();

    BlockSource* source_;
    D64Info info_;
    std::vector<Record> records_;  // The files in the order of the directory, by Entry::id - 1.
};

/// Tells if a source holds a D64 image. Give a source with blocks of 1 byte (or of 256 bytes for an image without
/// error bytes), so that the size of the source is the size of the file. The source holds a D64 image when its size is
/// one of the four D64 sizes (or at least 35 tracks and less than 40), and sector 18/0 has a BAM with the DOS version
/// "A" (or 0) and a DOS type of a digit and a letter.
[[nodiscard]] bool has_d64(BlockSource& source);

/// Opens the D64 image of a source. It reads the BAM and the directory. It fails with parse for a source without a
/// D64 image.
[[nodiscard]] Result<D64Volume> open_d64(BlockSource& source);

/// A file to put on a new D64 image.
struct D64NewFile {
    std::string name;      ///< The name, at most 16 characters of printable ASCII (letters are stored as capitals).
    u8 type{0x82};         ///< The file type byte: $81 SEQ, $82 PRG or $83 USR, with bit 7 (closed) and bit 6 (locked).
    std::vector<u8> data;  ///< The bytes of the file.
};

/// Makes a 35-track D64 image (174848 bytes) with a disk name, a two-character ID and the files, as a 1541 formats
/// and saves them: the BAM at 18/0 with DOS type "2A", the directory from 18/1 with an interleave of 3, and the
/// sectors of each file from the tracks next to track 18 out, with an interleave of 10. It fails with invalid_argument
/// for a name of more than 16 characters or a character that is not printable ASCII, a type that is not SEQ, PRG or
/// USR, two files with the same name, more than 144 files, or files that do not fit (664 blocks of 254 bytes).
[[nodiscard]] Result<std::vector<u8>> make_d64_image(std::string_view label, std::string_view id,
                                                     std::span<const D64NewFile> files);

}  // namespace dc::fs
