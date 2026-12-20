// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Apple II file systems DOS 3.3 and ProDOS on disk images (DSK, DO, PO and 2MG).
///
/// The layouts come from public prose descriptions: the DOS 3.3 and ProDOS technical reference manuals of Apple and
/// the 2MG format notes of the Apple II community.
///
/// - A 5.25-inch disk has 35 tracks of 16 sectors of 256 bytes (143360 bytes). An image file holds the sectors in
///   "DOS order" (.dsk, .do) or "ProDOS order" (.po), two different software interleaves of the same physical
///   sectors. A 3.5-inch disk (800 KB) and a hard disk image hold ProDOS blocks of 512 bytes in order. A 2MG file has a
///   header of 64 bytes ("2IMG") that gives the order and the offset of the data.
/// - DOS 3.3: the VTOC (track 17, sector 0) gives the first catalog sector, the volume number and the free sector
///   bitmap. Each catalog sector has seven entries of 35 bytes: the track and sector of the first track/sector list,
///   the file type (bit 7: locked), the name (30 characters with bit 7 set) and the length in sectors. A track/sector
///   list holds 122 pairs and the next list. A pair 0/0 is a part without storage.
/// - ProDOS: block 2 is the key block of the volume directory. A directory block has the previous and next block,
///   then 13 entries of 39 bytes. An entry has the storage type and the name length, the name (15 characters), the
///   file type, the key block, the blocks used, the end of file (24 bits), the dates, the access byte and the
///   auxiliary type. A seedling file is one data block, a sapling file has an index block of 256 pointers (the low
///   bytes, then the high bytes), a tree file has a master index block of index blocks, and a subdirectory has its own
///   directory blocks. A block pointer 0 is a part without storage. An extended file (storage type 5) gives its data
///   fork.
///
/// The reader gives the same Entry values as the ISO 9660 reader. A DOS 3.3 file is read as its sectors without
/// change, cut to the length in its header: binary files (B) keep their 4-byte header (address and length), Applesoft
/// and Integer BASIC files (A, I) their 2-byte length, and text files (T) end at the first 00h.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The bytes of a 5.25-inch Apple II disk image: 35 tracks of 16 sectors of 256 bytes.
inline constexpr u64 kApple2DiskBytes = 143360;

/// The order of the sectors in an Apple II image file.
enum class Apple2Order {
    dos,     ///< DOS order (.dsk, .do).
    prodos,  ///< ProDOS order (.po, 800 KB disks and hard disk images).
};

/// The facts of an Apple II volume.
struct Apple2Info {
    bool prodos{false};                   ///< ProDOS, else DOS 3.3.
    std::string label;                    ///< The ProDOS volume name, or "DOS 3.3 VOLUME n".
    u32 volume{0};                        ///< The DOS 3.3 volume number (1 to 254), or 0.
    Apple2Order order{Apple2Order::dos};  ///< The sector order of the image.
    u32 blocks{0};                        ///< The 512-byte blocks of the volume (280 for a 5.25-inch disk).
    u32 free_blocks{0};                   ///< The free blocks (DOS 3.3: free sectors / 2) from the bitmap.
    u64 data_offset{0};                   ///< The offset of the sectors in the source (64 in most 2MG files).
    DateTime created;                     ///< The creation date of a ProDOS volume.
};

/// The Apple II facts of a file.
struct Apple2File {
    u8 type{0};             ///< The file type: the DOS 3.3 type byte without bit 7, or the ProDOS file type.
    std::string type_name;  ///< The type as the catalog shows it, for example "B" (DOS 3.3) or "SYS" (ProDOS).
    u16 aux_type{0};        ///< The ProDOS auxiliary type (often the load address), or 0.
    bool locked{false};     ///< DOS 3.3: the file is locked. ProDOS: the access byte denies write.
    u8 storage{0};          ///< The ProDOS storage type (1 seedling, 2 sapling, 3 tree, 5 extended, 13 folder), or 0.
};

/// An open Apple II volume. The source must live longer than the volume.
class Apple2Volume final : public Volume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const Apple2Info& info() const noexcept { return info_; }
    /// Lists a folder in the order of its directory.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of a file from a byte offset. A part without storage reads as zeros.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Gives the Apple II facts of an entry.
    [[nodiscard]] Result<Apple2File> file_info(const Entry& entry) const;

protected:
    /// Compares a name in a path with the name of an entry: case is not significant.
    [[nodiscard]] bool names_match(std::string_view entry_name, std::string_view path_part) const override;

private:
    /// Lets open_apple2 fill the volume.
    friend Result<Apple2Volume> open_apple2(BlockSource& source);

    /// One file or folder.
    struct Record {
        Entry entry;            ///< The entry, with the extents of its data (byte offsets in the source).
        Apple2File file;        ///< The Apple II facts.
        std::vector<u64> kids;  ///< The Entry::id values of the contents of a folder.
    };

    /// Keeps the source.
    explicit Apple2Volume(BlockSource& source) noexcept : source_(&source) {}

    /// Gives the contents of a folder by its Entry::id.
    [[nodiscard]] const std::vector<u64>& kids_of(u64 id) const noexcept;

    BlockSource* source_;
    Apple2Info info_;
    std::vector<u64> root_kids_;
    std::vector<Record> records_;  ///< The entries, by Entry::id - 1.

    friend struct Apple2Builder;
};

/// Tells if a source holds a DOS 3.3 or ProDOS volume, in either sector order or in a 2MG file. Give a source with
/// blocks of 1, 256 or 512 bytes.
[[nodiscard]] bool has_apple2(BlockSource& source);

/// Opens the DOS 3.3 or ProDOS volume of a source. It finds the order of the sectors from the volume structures. It
/// fails with parse for a source without a volume.
[[nodiscard]] Result<Apple2Volume> open_apple2(BlockSource& source);

/// A file or a folder to put on a new Apple II image.
struct Apple2NewFile {
    std::string path;      ///< ProDOS: the path, for example "GAMES/HELLO". DOS 3.3: the name (no folders).
    bool folder{false};    ///< A ProDOS folder (subdirectory).
    u8 type{0x06};         ///< The file type: the DOS 3.3 type byte without bit 7 (0 T, 1 I, 2 A, 4 B), or ProDOS.
    u16 aux_type{0};       ///< The ProDOS auxiliary type (for example the load address of a BIN file).
    bool locked{false};    ///< DOS 3.3: locked. ProDOS: the access byte denies write, rename and delete.
    std::vector<u8> data;  ///< The bytes of a file. DOS 3.3 keeps them as they are (with the header of a B or A file).
};

/// Makes a 5.25-inch DOS 3.3 image (143360 bytes) with a volume number (1 to 254) and the files, in the sector order
/// of the image. Tracks 0 to 2 are marked as used, as on a disk that INIT made, but they hold no DOS, so the disk does
/// not start the computer. Track 17 holds the VTOC and the catalog (15 sectors, 105 files). It fails with
/// invalid_argument for a bad volume number, a name of more than 30 characters or with a character that is not
/// printable ASCII or is a comma, a folder, two files with the same name, too many files, or files that do not fit.
[[nodiscard]] Result<std::vector<u8>> make_dos33_image(u32 volume, std::span<const Apple2NewFile> files,
                                                       Apple2Order order = Apple2Order::dos);

/// Makes a ProDOS image of a number of 512-byte blocks (280 for a 5.25-inch disk, 1600 for a 3.5-inch disk, up to
/// 65535) with a volume name and the files and folders, in the sector order of the image (DOS order is only for 280
/// blocks). Blocks 0 and 1 hold no boot code. The volume directory takes blocks 2 to 5 and the bitmap follows. Files
/// are seedling, sapling or tree files. All dates are the date created. It fails with invalid_argument for a bad
/// name (1 to 15 letters, digits and periods, starting with a letter), a path whose folder is not in the list before
/// it, two entries with the same path, more than 51 entries in the volume directory, or files that do not fit.
[[nodiscard]] Result<std::vector<u8>> make_prodos_image(std::string_view label, u32 blocks,
                                                        std::span<const Apple2NewFile> files, const DateTime& created,
                                                        Apple2Order order = Apple2Order::prodos);

}  // namespace dc::fs
