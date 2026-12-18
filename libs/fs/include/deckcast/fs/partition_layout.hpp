// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Changes to the partition table of a drive or a disk image. A PartitionLayout is the table in memory: make a new
/// empty table of any scheme that read_partitions() reads (MBR, GPT, Apple, BSD, Sun, SGI, Amiga, Atari or PC-98), or
/// start from the table that read_partitions() gives. Add, remove, resize and move partitions, change their type,
/// name and flags, and convert the table to another scheme. validate() checks the limits of the
/// scheme. render_partition_layout() gives the sectors of the table, and write_partition_layout() writes them to a
/// RawDrive. The changes touch only the table: the data of a partition does not move, and a resize does not change
/// the file system in the partition. To put a new file system in a partition, see volume_format.hpp.
///
/// The MBR rules come from the IBM PC partition table convention: four primary entries, and an extended partition
/// with a chain of extended boot records for the logical partitions. The GPT rules come from the UEFI Specification,
/// chapter 5 ("GUID Partition Table (GPT) Disk Layout"): a protective MBR, the primary header at LBA 1, the entry
/// array, and the backup array and header at the end of the disk. The other labels follow their system headers and
/// GNU Parted (see partition.hpp). Sun, Amiga and PC-98 place partitions on whole cylinders of a geometry
/// (PartitionLayout::cylinder_sectors()); the others use 1 MiB alignment.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// One partition of a PartitionLayout. The places are in sectors of the layout (PartitionLayout::sector_bytes()).
struct LayoutEntry {
    u32 number{0};         ///< MBR: 1 to 4 for a primary partition, 5 and up for a logical one. GPT: the entry from 1.
    u64 first{0};          ///< The first sector.
    u64 sectors{0};        ///< The number of sectors.
    u8 mbr_type{0};        ///< MBR: the type byte, for example 0Ch. GPT: kept for a later conversion to MBR.
    bool logical{false};   ///< MBR: the partition is in the extended partition.
    bool bootable{false};  ///< MBR: the active flag (80h). GPT: the legacy BIOS bootable attribute (bit 2).
    std::array<u8, 16> type_guid{};  ///< GPT: the type GUID, in the byte order of the disk.
    std::array<u8, 16> guid{};       ///< GPT: the unique GUID. All zeros makes a new random GUID at the render.
    u64 attributes{0};               ///< GPT: the attribute bits.
    std::string name;                ///< GPT: the name, up to 36 UTF-16 code units. Apple: the name (31 bytes).
                                     ///< Amiga: the DOS device name (31 bytes). PC-98: the name (16 bytes).
    /// BSD, Sun, SGI, Amiga, PC-98: the type number of the label (see Partition::type_code). 0 takes the type of the
    /// MBR type byte or the GPT type GUID at add().
    u32 type_code{0};
    /// Apple: the type, for example "Apple_HFS". Atari: the three-letter id, for example "BGM". Empty takes the type
    /// of the MBR type byte or the GPT type GUID at add().
    std::string type_id;

    /// Gives the sector after the last sector.
    [[nodiscard]] u64 end() const noexcept { return first + sectors; }
};

/// A kind of partition that a program offers to the user, with its MBR type and its GPT type.
struct PartitionKind {
    std::string_view key;       ///< A short key, for example "fat32" or "efi".
    std::string_view name;      ///< The text for the user, for example "FAT32".
    u8 mbr_type;                ///< The MBR type byte.
    std::string_view gpt_type;  ///< The GPT type GUID text.
};

/// Gives the kinds of partition that a program offers: FAT32, NTFS or exFAT (basic data), FAT16, EFI system, Linux
/// file system, Linux swap, Apple HFS+, Windows recovery and BIOS boot.
[[nodiscard]] std::span<const PartitionKind> partition_kinds() noexcept;

/// Finds a kind by its key. An unknown key gives nullptr.
[[nodiscard]] const PartitionKind* find_partition_kind(std::string_view key) noexcept;

/// Gives the GPT type GUID of an MBR type byte (for example the basic data GUID for 07h or 0Ch), or the basic data
/// GUID for a type that has no GPT type.
[[nodiscard]] std::array<u8, 16> gpt_type_of_mbr_type(u8 mbr_type);

/// Gives the MBR type byte of a GPT type GUID, or 0 for a GUID that has no MBR type (for example Microsoft
/// reserved).
[[nodiscard]] u8 mbr_type_of_gpt_type(const std::array<u8, 16>& type_guid);

class TableScheme;

/// A partition table in memory that a program can change. It keeps its entries in the order of their first sector.
/// Each change checks the limits of the scheme and leaves the layout as it was when it fails.
class PartitionLayout {
public:
    /// The alignment of a new partition: 1 MiB, as current systems use.
    static constexpr u64 align_bytes = 1024 * 1024;

    /// Makes an empty table of a scheme for a disk of disk_bytes with sectors of sector_bytes (512 or 4096 for MBR and
    /// GPT; 512 for the others). Sun, Amiga and PC-98 get a geometry with cylinders of 1 MiB or more. It fails with
    /// invalid_argument for the scheme none, a sector size that the scheme does not allow, and a disk that is too small
    /// or too large for the scheme.
    [[nodiscard]] static Result<PartitionLayout> make(PartitionScheme scheme, u64 disk_bytes, u32 sector_bytes = 512);

    /// Makes a layout from a table of read_partitions(). An MBR keeps its disk signature; a GPT keeps its disk GUID
    /// and the GUIDs of the partitions; Sun and Amiga keep the geometry of the label. Partitions that the label keeps
    /// for itself (Partition::reserved) are left out: the render makes them again. It fails with unsupported for no
    /// table, and with invalid_argument when the table breaks the rules of its scheme (for example, two partitions that
    /// overlap).
    [[nodiscard]] static Result<PartitionLayout> from_table(const PartitionTable& table, u64 disk_bytes,
                                                            u32 sector_bytes = 512);

    /// Copies a layout and its rules.
    PartitionLayout(const PartitionLayout& other);
    /// Copies a layout and its rules.
    PartitionLayout& operator=(const PartitionLayout& other);
    /// Takes the contents of a layout.
    PartitionLayout(PartitionLayout&&) noexcept;
    /// Takes the contents of a layout.
    PartitionLayout& operator=(PartitionLayout&&) noexcept;
    /// Frees the layout.
    ~PartitionLayout();

    /// Gives the scheme.
    [[nodiscard]] PartitionScheme scheme() const noexcept { return scheme_; }
    /// Gives the bytes of a sector.
    [[nodiscard]] u32 sector_bytes() const noexcept { return sector_bytes_; }
    /// Gives the sectors of the disk.
    [[nodiscard]] u64 disk_sectors() const noexcept { return disk_sectors_; }
    /// Gives the first sector that a partition can use (after the table).
    [[nodiscard]] u64 first_usable() const noexcept;
    /// Gives the last sector that a partition can use (before the backup GPT, or the last sector that an MBR can
    /// give).
    [[nodiscard]] u64 last_usable() const noexcept;
    /// Gives the most partitions of the scheme: 128 for GPT, and for MBR 4 primary partitions, or 3 and any number
    /// of logical ones.
    [[nodiscard]] u32 max_partitions() const noexcept;
    /// Gives the heads of the geometry (Sun, Amiga, PC-98), or 0 for a scheme without cylinders.
    [[nodiscard]] u32 heads() const noexcept { return heads_; }
    /// Gives the sectors of a track of the geometry (Sun, Amiga, PC-98), or 0 for a scheme without cylinders.
    [[nodiscard]] u32 track_sectors() const noexcept { return track_sectors_; }
    /// Gives the sectors of a cylinder, or 0 for a scheme without cylinders.
    [[nodiscard]] u64 cylinder_sectors() const noexcept { return u64{heads_} * track_sectors_; }
    /// Sets the geometry of a scheme with cylinders. The entries must still be on whole cylinders. It fails with
    /// unsupported for a scheme without cylinders, and with invalid_argument for values that the label cannot keep
    /// or entries that are not on whole cylinders of the new geometry.
    [[nodiscard]] Result<void> set_geometry(u32 heads, u32 track_sectors);
    /// Gives the alignment of a new partition in sectors: one cylinder for Sun, Amiga and PC-98, else 1 MiB.
    [[nodiscard]] u64 alignment() const noexcept;
    /// Gives the type of an entry as text in the words of the scheme, for example "FAT32 (LBA)", "EFI system",
    /// "4.2BSD", "Linux swap", "DOS\3" or "BGM".
    [[nodiscard]] std::string type_text(const LayoutEntry& entry) const;
    /// Gives the entries, in the order of their first sector.
    [[nodiscard]] const std::vector<LayoutEntry>& entries() const noexcept { return entries_; }
    /// Gives the entry of a number, or nullptr.
    [[nodiscard]] const LayoutEntry* find(u32 number) const noexcept;

    /// Gives the MBR disk signature.
    [[nodiscard]] u32 disk_signature() const noexcept { return disk_signature_; }
    /// Sets the MBR disk signature.
    void set_disk_signature(u32 signature) noexcept { disk_signature_ = signature; }
    /// Gives the GPT disk GUID. All zeros makes a new random GUID at the render.
    [[nodiscard]] const std::array<u8, 16>& disk_guid() const noexcept { return disk_guid_; }
    /// Sets the GPT disk GUID.
    void set_disk_guid(const std::array<u8, 16>& guid) noexcept { disk_guid_ = guid; }

    /// Adds a partition. A number of 0 takes the first free number (MBR: the first free primary number, or the next
    /// logical number when entry.logical is set). A first sector of 0 takes the start of the first free range,
    /// aligned to 1 MiB, that holds the sectors; sectors of 0 takes that range up to its last whole MiB. A GPT entry
    /// with no type GUID gets the type of its MBR type byte; an MBR entry with no type byte gets the type of its GPT
    /// type. It gives the number of the new partition. It fails with invalid_argument for a range outside the usable
    /// sectors, or that overlaps another partition, with conflict for a number that is used, and with unsupported when
    /// the scheme has no room for one more partition.
    [[nodiscard]] Result<u32> add(LayoutEntry entry);

    /// Removes a partition. It fails with not_found for an unknown number. The other partitions keep their numbers.
    [[nodiscard]] Result<void> remove(u32 number);

    /// Changes the sectors of a partition, from the same first sector. It fails with not_found for an unknown
    /// number, and with invalid_argument when the new size is 0, goes past the usable sectors or overlaps another
    /// partition.
    [[nodiscard]] Result<void> resize(u32 number, u64 sectors);

    /// Moves the start of a partition in the table, with the same number of sectors. The data does not move. It
    /// fails as resize() does.
    [[nodiscard]] Result<void> move(u32 number, u64 first);

    /// Changes the fields of a partition other than its place: the types, the flags, the GUID and the name. It fails
    /// with not_found for an unknown number, and with invalid_argument for a name that is too long for GPT.
    [[nodiscard]] Result<void> update(u32 number, const LayoutEntry& fields);

    /// Gives the free ranges of usable sectors, as pairs of the first sector and the sector after the last one, each
    /// start aligned to 1 MiB. Ranges smaller than 1 MiB are left out.
    [[nodiscard]] std::vector<std::pair<u64, u64>> free_ranges() const;

    /// Checks all rules of the scheme: the ranges, the overlaps, the number of partitions, the MBR 32-bit limits and
    /// the room for each extended boot record before a logical partition. It fails with invalid_argument and the
    /// first rule that the layout breaks.
    [[nodiscard]] Result<void> validate() const;

    /// Gives a copy with another scheme. Each partition gets the type of the new scheme that agrees with its MBR type
    /// byte and GPT type GUID, and the numbers are the order of the partitions. To MBR: four partitions or fewer are
    /// primary, else the first three are primary and the others logical. It fails with invalid_argument when a
    /// partition is outside the usable sectors of the new scheme, is not on whole cylinders of a scheme with
    /// cylinders, or the new scheme has no room for it.
    [[nodiscard]] Result<PartitionLayout> converted(PartitionScheme to) const;

private:
    /// Keeps the scheme and the sizes. make() and from_table() use it.
    PartitionLayout(PartitionScheme scheme, u64 disk_sectors, u32 sector_bytes);

    /// Gives the entry of a number to change, or nullptr.
    [[nodiscard]] LayoutEntry* entry(u32 number) noexcept;
    /// Checks one entry against the usable sectors and the other entries (but not the entry with number skip).
    [[nodiscard]] Result<void> check_place(const LayoutEntry& entry, u32 skip) const;
    /// Sorts the entries by their first sector.
    void sort_entries();

    PartitionScheme scheme_;
    u64 disk_sectors_;
    u32 sector_bytes_;
    std::unique_ptr<TableScheme> rules_;
    u32 disk_signature_{0};
    std::array<u8, 16> disk_guid_{};
    u32 heads_{0};
    u32 track_sectors_{0};
    std::vector<LayoutEntry> entries_;

    friend class TableScheme;
};

/// One write of render_partition_layout(): bytes at a byte offset of the disk.
struct TableWrite {
    u64 offset{0};         ///< The byte offset on the disk, a multiple of the sector size.
    std::vector<u8> data;  ///< The bytes, whole sectors.
};

/// The options of render_partition_layout() and write_partition_layout().
struct TableWriteOptions {
    /// The boot code of the MBR (up to 440 bytes) to keep, for example the code that was on the disk. Empty gives
    /// code that calls INT 18h (see no_bios_boot_code()).
    std::vector<u8> boot_code;
    /// The first sectors of the disk before the write (1 KiB or more), when the caller has them. The other labels keep
    /// their boot code and the fields that the layout does not have: the BSD boot code, the Sun label text, the SGI
    /// boot file and volume directory, the Atari boot code and the PC-98 IPL.
    std::vector<u8> previous;
    /// Fills the random GUIDs (a zero disk GUID or partition GUID). The tests set it, so that the result is the same
    /// each time. Empty uses std::random_device.
    std::function<std::array<u8, 16>()> new_guid;
    /// Writes zeros over a table of the other scheme that is on the disk: the GPT headers and arrays for an MBR, and
    /// nothing for a GPT (its protective MBR and both copies replace all that an MBR has).
    bool clear_other{true};
};

/// Gives the sectors of a layout. MBR: sector 0 and an extended boot record in the sector before each logical
/// partition. GPT: the protective MBR, the primary header and array, and the backup array and header in the last
/// sectors, with their CRC-32 values. It fails with invalid_argument when validate() fails.
[[nodiscard]] Result<std::vector<TableWrite>> render_partition_layout(const PartitionLayout& layout,
                                                                      const TableWriteOptions& options = {});

/// Renders a layout and writes it to a drive, then flushes the drive. The sector size of the layout must be the
/// sector size of the drive, and the drive must have the sectors of the layout. It fails with invalid_argument for a
/// layout that does not fit the drive, and with the errors of render_partition_layout() and of the drive.
[[nodiscard]] Result<void> write_partition_layout(RawDrive& drive, const PartitionLayout& layout,
                                                  const TableWriteOptions& options = {});

}  // namespace dc::fs
