// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Acorn ADFS file system (BBC Micro, Master, Archimedes and RISC OS) on disk images.
///
/// The layouts come from public prose descriptions: the ADFS structure notes of mdfs.net ("Acorn 8-Bit ADFS
/// Filesystem Structure") and the E format design document of Acorn (Nick Reeves, 1990), which gives the new map,
/// the zone check byte and the directory check byte. No program source was read.
///
/// - A disk has logical sectors of 256 bytes (formats S, M and L, and old hard disks) or 1024 bytes (formats D, E,
///   F and G). An image file holds the logical sectors in order.
/// - Old map (S, M, L and D): sector 0 holds the start sectors of the free spaces (3 bytes each), the total sectors
///   (bytes FCh to FEh) and a check byte; sector 1 holds the lengths of the free spaces, the disk identifier, the boot
///   option, the end of the free space list and a check byte. A file is one run of sectors from its start sector
///   (counted in 256 bytes).
/// - New map (E, F, G and new hard disks): the map is one or more zones of one sector, written twice. Zone 0 holds a
///   disc record of 32 bytes (sector size, ID length, bytes for each map bit, zones, root directory and disk name).
///   The rest of each zone is a stream of bits; each object starts with an ID field and ends at a set bit, and each
///   bit stands for a fixed number of bytes of the disk. An object of a file has the file number as ID, a free space
///   the offset to the next free space, and a defect the ID 1. The disc address of a file in a directory is its file
///   number (bits 8 to 23) and, when the file shares a fragment, the sector offset + 1 (bits 0 to 7). A floppy disk
///   of more than one zone and a hard disk have a boot block at byte C00h with a copy of the disc record at byte
///   DC0h; the map is in the zone (zones / 2).
/// - Directories are 1280 bytes with up to 47 entries ("Hugo", 256-byte sectors) or 2048 bytes with up to 77
///   entries ("Hugo" or "Nick", 1024-byte sectors). An entry has the name (10 bytes, ended by 0Dh or 00h), the load
///   address, the execution address, the length, the start sector or disc address (3 bytes) and the sequence number
///   or the access byte. In 1280-byte directories bit 7 of the first name bytes holds the access bits (R, W, L, D,
///   E); in 2048-byte directories the last byte holds them (%00wrDLWR). The end of the directory has the name, the
///   parent and the title of the directory, and a check byte.
/// - A load address FFFtttddh holds a RISC OS file type (ttt) and the high byte of a date; the execution address
///   holds the low 32 bits of the date, in centiseconds from 1 January 1900.
///
/// The reader gives the same Entry values as the ISO 9660 reader. A "/" in a RISC OS name (for example "Read/Me")
/// is given as "." ("Read.Me"). The directories with a name heap of RISC OS 4 ("SBPr") are not read.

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

/// The facts of an ADFS volume.
struct AdfsInfo {
    std::string label;     ///< The disk name, or "$" when the disk has none.
    std::string format;    ///< "S", "M", "L", "D", "E", "F" or "hard disk" by the map and the size.
    bool new_map{false};   ///< The volume has a new map (E and later).
    u32 sector_bytes{0};   ///< The bytes of a logical sector: 256 or 1024.
    u32 dir_bytes{0};      ///< The bytes of a directory: 1280 or 2048.
    u64 disk_bytes{0};     ///< The size of the disk from the map.
    u32 zones{0};          ///< The zones of a new map, or 0.
    u32 id_bits{0};        ///< The bits of an ID field of a new map, or 0.
    u32 map_bit_bytes{0};  ///< The bytes of the disk for each bit of a new map, or 0.
    u8 boot_option{0};     ///< The boot option (*OPT 4): 0 none, 1 load, 2 run, 3 exec.
    u16 disk_id{0};        ///< The disk identifier.
};

/// The ADFS facts of a file.
struct AdfsFile {
    u32 load{0};          ///< The load address.
    u32 exec{0};          ///< The execution address.
    u32 access{0};        ///< The access bits: 1 R, 2 W, 4 L, 8 D (directory), 16 public R, 32 public W.
    bool typed{false};    ///< The load address holds a file type and a date.
    u32 file_type{0};     ///< The RISC OS file type (for example FFFh for text), when typed.
    u64 centiseconds{0};  ///< The date in centiseconds from 1 January 1900, when typed.
    u32 disc_address{0};  ///< The start sector (old map) or the disc address (new map) of the directory entry.
};

/// One file or folder for make_adfs_image().
struct AdfsNewFile {
    std::string path;      ///< The path in the image, for example "Games/Elite". The parent folder comes first.
    bool folder{false};    ///< True for a folder.
    std::vector<u8> data;  ///< The bytes of a file.
    u32 file_type{0xFFD};  ///< The RISC OS file type (FFDh is data).
    u64 centiseconds{0};   ///< The date in centiseconds from 1 January 1900.
};

/// The disk formats that make_adfs_image() writes.
enum class AdfsFormat {
    s,  ///< 160 KB: 40 tracks, 1 side, 16 sectors of 256 bytes. Old map.
    m,  ///< 320 KB: 80 tracks, 1 side. Old map.
    l,  ///< 640 KB: 80 tracks, 2 sides. Old map.
    d,  ///< 800 KB: 80 tracks, 2 sides, 5 sectors of 1024 bytes. Old map, 2048-byte directories.
    e,  ///< 800 KB: as D, with a new map of one zone.
};

/// An open ADFS volume. The source must live longer than the volume.
class AdfsVolume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const AdfsInfo& info() const noexcept { return info_; }
    /// Gives the root folder ("$").
    [[nodiscard]] const Entry& root() const noexcept { return root_; }
    /// Lists a folder in the order of its directory.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) const;
    /// Finds the entry of a path such as "/Games/Elite". Case is ignored.
    [[nodiscard]] Result<Entry> find(std::string_view path) const;
    /// Reads bytes of a file from a byte offset.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out);
    /// Gives the ADFS facts of an entry.
    [[nodiscard]] Result<AdfsFile> file_info(const Entry& entry) const;
    /// Calls visit for each file and folder with its path, folders before their contents. visit returns false to stop.
    [[nodiscard]] Result<void> walk(
        const std::function<bool(const std::string& path, const Entry& entry)>& visit) const;

private:
    /// Lets open_adfs fill the volume.
    friend Result<AdfsVolume> open_adfs(BlockSource& source);
    /// Lets the reader of the structures fill the volume.
    friend struct AdfsBuilder;
    /// One file or folder.
    struct Record {
        Entry entry;            ///< The entry, with the extents of its data (byte offsets in the source).
        AdfsFile file;          ///< The ADFS facts.
        std::vector<u64> kids;  ///< The Entry::id values of the contents of a folder.
    };
    /// Keeps the source.
    explicit AdfsVolume(BlockSource& source) noexcept : source_(&source) {}
    /// Gives the contents of a folder by its Entry::id.
    [[nodiscard]] const std::vector<u64>& kids_of(u64 id) const noexcept;

    BlockSource* source_;
    AdfsInfo info_;
    Entry root_;
    std::vector<u64> root_kids_;
    std::vector<Record> records_;  ///< The entries, by Entry::id - 1.
};

/// Tells if a source holds an ADFS volume (old map or new map). Give a source with blocks of 1, 256, 512 or 1024
/// bytes.
[[nodiscard]] bool has_adfs(BlockSource& source);

/// Opens the ADFS volume of a source. It fails with parse for a source without a volume and with unsupported for a
/// volume with RISC OS 4 directories.
[[nodiscard]] Result<AdfsVolume> open_adfs(BlockSource& source);

/// Makes an ADFS disk image of a format with files and folders. A file type and a date go into the load and
/// execution addresses. It fails with invalid_argument for a bad path, a name of more than 10 characters, a folder
/// of more than 47 (S, M, L) or 77 (D, E) entries, or files that do not fit.
[[nodiscard]] Result<std::vector<u8>> make_adfs_image(AdfsFormat format, std::string_view label,
                                                      std::span<const AdfsNewFile> files);

}  // namespace dc::fs
