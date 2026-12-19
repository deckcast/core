// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rules of each partition table scheme, for PartitionLayout. TableScheme is the base class: its defaults suit a
/// label with one table sector, 32-bit sector numbers and numbered slots. TypedScheme adds a table of the type numbers
/// or type texts of a label and their MBR types. ExtendedScheme adds the primary and logical partitions of the MBR and
/// of the Atari XGM chain. Each label file (labels/*.cpp) gives a reader and a subclass.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/partition_layout.hpp>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs {

/// One type of a label and the MBR type byte that agrees with it.
struct LabelType {
    u32 code;               ///< The type number of the label. 0 for a label with type texts.
    std::string_view id;    ///< The type text of the label (Apple, Atari). Empty for a label with type numbers.
    u8 mbr_type;            ///< The MBR type byte that agrees with the type, or 0.
    std::string_view name;  ///< The text for the user. Empty for a row that only adds one more MBR type to the type
                            ///< of an earlier row.
};

/// The rules of one partition table scheme: its usable sectors, its numbers, its types, its geometry, its own checks
/// and its render. PartitionLayout keeps one subclass for its scheme. A subclass can keep state from the table that
/// it read (adopt()), for example the size of the SGI volume header.
class TableScheme {
public:
    /// Frees the rules.
    virtual ~TableScheme() = default;
    /// Gives a copy of the rules and their state.
    [[nodiscard]] virtual std::unique_ptr<TableScheme> clone() const = 0;
    /// Gives the scheme.
    [[nodiscard]] virtual PartitionScheme scheme() const noexcept = 0;
    /// Tells if the scheme can use sectors of this size. The default is 512 bytes only.
    [[nodiscard]] virtual bool allows_sector_size(u32 sector_bytes) const noexcept { return sector_bytes == 512; }
    /// Gives the first sector that a partition can use. The default is sector 1, after the label in sector 0.
    [[nodiscard]] virtual u64 first_usable(const PartitionLayout& layout) const noexcept;
    /// Gives the last sector that a partition can use. The default is the last sector that 32 bits give.
    [[nodiscard]] virtual u64 last_usable(const PartitionLayout& layout) const noexcept;
    /// Gives the most partitions.
    [[nodiscard]] virtual u32 max_partitions() const noexcept = 0;
    /// Gives the highest number of a partition. The default is max_partitions().
    [[nodiscard]] virtual u32 max_number() const noexcept { return max_partitions(); }
    /// Tells if the label keeps a number for itself (for example slot 3 of a Sun label, the whole disk).
    [[nodiscard]] virtual bool reserved_number(u32 /*number*/) const noexcept { return false; }
    /// Tells if the scheme has logical partitions in an extended partition.
    [[nodiscard]] virtual bool has_logical() const noexcept { return false; }
    /// Gives the most bytes of a name, or 0 when the label keeps no names.
    [[nodiscard]] virtual usize max_name_bytes() const noexcept { return 0; }
    /// Tells if each partition starts on a whole cylinder of the geometry.
    [[nodiscard]] virtual bool uses_cylinders() const noexcept { return false; }
    /// Tells if each partition also ends on a whole cylinder.
    [[nodiscard]] virtual bool whole_cylinder_ends() const noexcept { return false; }
    /// Gives the most heads of the geometry that the label keeps.
    [[nodiscard]] virtual u32 max_heads() const noexcept { return 0; }
    /// Gives the most sectors of a track that the label keeps.
    [[nodiscard]] virtual u32 max_track_sectors() const noexcept { return 0; }
    /// Gives the most cylinders that the label keeps.
    [[nodiscard]] virtual u64 max_cylinders() const noexcept { return 0; }
    /// Gives the first free number for a new entry. The default is the first number from 1 that is not used and not
    /// reserved.
    [[nodiscard]] virtual Result<u32> free_number(const std::vector<LayoutEntry>& entries, bool logical) const;
    /// Checks the rules of the scheme that the common checks do not cover. The default checks the numbers, the
    /// logical flags, the names and the cylinders.
    [[nodiscard]] virtual Result<void> check(const PartitionLayout& layout) const;
    /// Fills the types that an entry does not have from the types that it has. The default fills the GPT type from the
    /// MBR type and the MBR type from the GPT type.
    virtual void fill_type(LayoutEntry& entry) const;
    /// Gives the type of an entry as text. The default is the text of the MBR type byte.
    [[nodiscard]] virtual std::string type_text(const LayoutEntry& entry) const;
    /// Keeps the state of the scheme from a table that read_partitions() gave. The default keeps nothing.
    virtual void adopt(const PartitionTable& /*table*/) {}
    /// Gives the sectors of the table.
    [[nodiscard]] virtual Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                                 const TableWriteOptions& options) const = 0;

    /// Gives the rules of a layout.
    [[nodiscard]] static const TableScheme& of(const PartitionLayout& layout) noexcept { return *layout.rules_; }

protected:
    /// Copies the base state. The subclasses use it in clone().
    TableScheme() = default;
    /// Copies the base state.
    TableScheme(const TableScheme&) = default;
    /// Copies the base state.
    TableScheme& operator=(const TableScheme&) = default;
};

/// Fills the GPT type of an entry from its MBR type and the MBR type from its GPT type (07h and basic data when the
/// entry has neither).
void fill_mbr_and_gpt_types(LayoutEntry& entry);

/// A table of LabelType rows: the type numbers or the type texts of a label and their MBR types. The first row is
/// the type of a new partition that has no other type.
class LabelTypeTable {
public:
    /// Keeps the rows. With by_id, the label names its types with LayoutEntry::type_id, else with
    /// LayoutEntry::type_code.
    constexpr LabelTypeTable(std::span<const LabelType> rows, bool by_id) noexcept : rows_(rows), by_id_(by_id) {}

    /// Tells if the entry has a type of the label.
    [[nodiscard]] bool has_own(const LayoutEntry& entry) const noexcept;
    /// Finds the first row of the type text of an entry, or of a type number (key), or nullptr.
    [[nodiscard]] const LabelType* find(const LayoutEntry& entry, u32 key) const noexcept;
    /// Finds the first row of an MBR type byte, or nullptr.
    [[nodiscard]] const LabelType* find_mbr(u8 mbr_type) const noexcept;
    /// Fills the MBR type from the type of the label (with the key of its number), then the GPT type, then the type
    /// of the label from the MBR type.
    void fill(LayoutEntry& entry, u32 key) const;
    /// Gives the text of a type that the table does not have: the type text, or "Type 12h".
    [[nodiscard]] std::string unknown_text(const LayoutEntry& entry) const;

private:
    std::span<const LabelType> rows_;
    bool by_id_;
};

/// A mixin that gives a scheme the types of a LabelTypeTable: Typed<TableScheme> for most labels,
/// Typed<ExtendedScheme> for the Atari table.
template <class Base>
class Typed : public Base {
public:
    /// Fills the MBR type from the type of the label, then the GPT type, then the type of the label from the MBR type.
    void fill_type(LayoutEntry& entry) const override { types_.fill(entry, type_key(entry.type_code)); }

    /// Gives the name of the type of the label, or unknown_text() for a type that the table does not have.
    [[nodiscard]] std::string type_text(const LayoutEntry& entry) const override {
        const auto* row = find(entry);
        return row != nullptr && !row->name.empty() ? std::string(row->name) : unknown_text(entry);
    }

    /// Finds the row of the type of an entry, or nullptr.
    [[nodiscard]] const LabelType* find(const LayoutEntry& entry) const noexcept {
        return types_.find(entry, type_key(entry.type_code));
    }
    /// Finds the first row of an MBR type byte, or nullptr.
    [[nodiscard]] const LabelType* find_mbr(u8 mbr_type) const noexcept { return types_.find_mbr(mbr_type); }

protected:
    /// Keeps the table of types.
    Typed(std::span<const LabelType> types, bool by_id) noexcept : types_(types, by_id) {}
    /// Gives the text of a type that the table does not have.
    [[nodiscard]] virtual std::string unknown_text(const LayoutEntry& entry) const {
        return types_.unknown_text(entry);
    }
    /// Gives the number to compare with the table: the type number without its flag bits. The default is the number.
    [[nodiscard]] virtual u32 type_key(u32 code) const noexcept { return code; }

private:
    LabelTypeTable types_;
};

/// The base of a label with a table of types and no logical partitions.
using TypedScheme = Typed<TableScheme>;

/// One extended boot record (MBR) or extended root sector (Atari) of a chain of logical partitions. The record is in
/// the sector before its logical partition. Its first entry gives the partition from the record; its second entry
/// gives the next record from the start of the extended partition.
struct ChainRecord {
    u64 record{0};                      ///< The sector of the record.
    const LayoutEntry* entry{nullptr};  ///< The logical partition.
    u64 link_offset{0};                 ///< The next record, from the start of the extended partition. 0 at the end.
    u64 link_sectors{0};                ///< The sectors of the next record and its partition.
};

/// The chain of logical partitions of a layout: the extended partition and one record for each logical partition.
struct LogicalChain {
    u64 first{0};                      ///< The first sector of the extended partition (the first record).
    u64 sectors{0};                    ///< The sectors of the extended partition.
    std::vector<ChainRecord> records;  ///< The records, in the order of the disk.
};

/// The rules of a scheme with four primary slots and logical partitions behind a chain of records in an extended
/// partition: the MBR and the Atari AHDI table (XGM).
class ExtendedScheme : public TableScheme {
public:
    /// Gives true.
    [[nodiscard]] bool has_logical() const noexcept override { return true; }
    /// Gives the first free primary slot from 1 to 4 (then extra_primary_numbers() when there is no logical
    /// partition), or the next logical number from 5.
    [[nodiscard]] Result<u32> free_number(const std::vector<LayoutEntry>& entries, bool logical) const override;
    /// Checks the numbers, the slots, the order of the logical partitions and their record sectors.
    [[nodiscard]] Result<void> check(const PartitionLayout& layout) const override;

    /// Gives the chain of the logical partitions of a layout (no records when it has none).
    [[nodiscard]] static LogicalChain chain(const PartitionLayout& layout);

protected:
    /// Gives the highest number of a primary partition after slot 4 (Atari ICD: 12), or 4.
    [[nodiscard]] virtual u32 extra_primary_numbers() const noexcept { return 4; }
    /// Gives the name of the scheme for the messages, for example "MBR".
    [[nodiscard]] virtual const char* label_name() const noexcept = 0;
};

/// Gives the bytes of the disk before the write at a byte offset (TableWriteOptions::previous), or an empty span when
/// the caller did not give that part of the disk.
[[nodiscard]] inline std::span<const u8> previous_bytes(const TableWriteOptions& options, u64 offset,
                                                        usize size) noexcept {
    if (offset > options.previous.size() || size > options.previous.size() - offset) {
        return {};
    }
    return std::span<const u8>(options.previous).subspan(static_cast<usize>(offset), size);
}

/// Makes the rules of a scheme, or nullptr for the scheme none.
[[nodiscard]] std::unique_ptr<TableScheme> make_table_scheme(PartitionScheme scheme);

/// Makes the rules of the Apple partition map.
[[nodiscard]] std::unique_ptr<TableScheme> make_apple_scheme();
/// Makes the rules of the BSD disk label.
[[nodiscard]] std::unique_ptr<TableScheme> make_bsd_scheme();
/// Makes the rules of the Sun disk label.
[[nodiscard]] std::unique_ptr<TableScheme> make_sun_scheme();
/// Makes the rules of the SGI disk volume header.
[[nodiscard]] std::unique_ptr<TableScheme> make_sgi_scheme();
/// Makes the rules of the Amiga Rigid Disk Block.
[[nodiscard]] std::unique_ptr<TableScheme> make_amiga_scheme();
/// Makes the rules of the Atari AHDI root sector.
[[nodiscard]] std::unique_ptr<TableScheme> make_atari_scheme();
/// Makes the rules of the NEC PC-98 table.
[[nodiscard]] std::unique_ptr<TableScheme> make_pc98_scheme();

/// The result of a label reader: a table, or nothing when the source has no label of that kind.
using LabelRead = Result<std::optional<PartitionTable>>;

/// Reads an Apple partition map. Each reader gets the first bytes of the source in head: 512 bytes at least, and up
/// to 8 KiB when the source has them.
[[nodiscard]] LabelRead read_apple_label(BlockSource& source, std::span<const u8> head);
/// Reads a BSD disk label: at byte 64 of sector 0 (GNU Parted, Alpha) or at the start of sector 1 (i386).
[[nodiscard]] LabelRead read_bsd_label(BlockSource& source, std::span<const u8> head);
/// Reads a Sun disk label in sector 0.
[[nodiscard]] LabelRead read_sun_label(BlockSource& source, std::span<const u8> head);
/// Reads an SGI disk volume header in sector 0.
[[nodiscard]] LabelRead read_sgi_label(BlockSource& source, std::span<const u8> head);
/// Reads an Amiga Rigid Disk Block in one of the first 16 blocks.
[[nodiscard]] LabelRead read_amiga_label(BlockSource& source, std::span<const u8> head);
/// Reads an Atari AHDI root sector. It has no magic number, so the checks are strict.
[[nodiscard]] LabelRead read_atari_label(BlockSource& source, std::span<const u8> head);
/// Reads an NEC PC-98 table: the IPL in sector 0 and the entries in sector 1.
[[nodiscard]] LabelRead read_pc98_label(BlockSource& source, std::span<const u8> head);

/// Gives the geometry (heads, sectors of a track) that a new table of a scheme with cylinders gets for a disk: the
/// first of 4 x 32 (as GNU Parted gives an image file), 16 x 32, 64 x 32, 128 x 64, 128 x 128 and 255 x 255 that
/// the label can keep and that gives no more cylinders than the label can keep.
[[nodiscard]] std::pair<u32, u32> default_geometry(const TableScheme& rules, u64 disk_sectors) noexcept;

}  // namespace dc::fs
