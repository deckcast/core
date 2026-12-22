// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of NTFS that the writer of a new volume (ntfs.cpp) and the editor of a volume (ntfs_editor.cpp) build:
/// the MFT file records and their attributes, the $STANDARD_INFORMATION and $FILE_NAME values, and the B+ tree
/// indexes with their INDX blocks, from public documentation of the NTFS 3.1 on-disk format.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/volume.hpp>

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"

#include <cstring>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::ntfs_detail {

using detail::put_le16;
using detail::put_le32;
using detail::put_le64;

/// The bytes of an INDX block.
constexpr u32 kIndexBlock = 4096;
/// The bytes of the update sequence stride.
constexpr usize kStride = 512;
/// The security id of all files.
inline constexpr u32 kSecurityId = 0x100;
/// The bytes of the header of an $SDS entry: the hash, the security ID, the offset and the length.
inline constexpr usize kSdsHeader = 20;
/// The bytes of a block of $SDS; a copy of the block follows it.
inline constexpr usize kSdsBlockBytes = usize{256} << 10U;
/// The attribute types.
enum : u32 {
    kStandardInformation = 0x10,
    kFileName = 0x30,
    kVolumeName = 0x60,
    kVolumeInformation = 0x70,
    kData = 0x80,
    kIndexRoot = 0x90,
    kIndexAllocation = 0xA0,
    kBitmap = 0xB0,
    kEnd = 0xFFFFFFFF,
};

/// The file attribute flags.
constexpr u32 kHidden = 0x02;
constexpr u32 kSystem = 0x04;
constexpr u32 kArchive = 0x20;
constexpr u32 kDirectoryFlag = 0x10000000;
constexpr u32 kViewIndexFlag = 0x20000000;

/// The record flags.
constexpr u16 kInUse = 0x01;
constexpr u16 kDirectoryRecord = 0x02;
constexpr u16 kExtensionRecord = 0x04;  ///< A file in $Extend.
constexpr u16 kViewIndexRecord = 0x08;

/// The collation rules.
constexpr u32 kCollateFileName = 0x01;
constexpr u32 kCollateUlong = 0x10;
constexpr u32 kCollateSid = 0x11;
constexpr u32 kCollateSecurityHash = 0x12;
constexpr u32 kCollateUlongs = 0x13;

/// Puts the low 16 bits of a value, little-endian. The builder keeps its sizes in u64, so these forms take a u64.
inline void put16(u8* p, u64 v) noexcept {
    put_le16(p, static_cast<u32>(v));
}

/// Puts the low 32 bits of a value, little-endian.
inline void put32(u8* p, u64 v) noexcept {
    put_le32(p, static_cast<u32>(v));
}

/// Puts a 64-bit little-endian value.
inline void put64(u8* p, u64 v) noexcept {
    put_le64(p, v);
}

/// Rounds a value up to a multiple of a step.
constexpr u64 round_up(u64 v, u64 step) noexcept {
    return (v + step - 1) / step * step;
}

/// Rounds a size in memory up to a multiple of 8.
constexpr usize align8(usize v) noexcept {
    return (v + 7) / 8 * 8;
}

/// Gives a file reference: the record number in the low 48 bits and the sequence number in the high 16 bits.
constexpr u64 reference(u64 record, u16 sequence) noexcept {
    return record | (u64{sequence} << 48U);
}

/// Gives the sequence number of a record: the record number for the system files ($MFT has 1), else 1.
constexpr u16 sequence_of(u64 record) noexcept {
    return record == 0 ? 1 : (record < 16 ? static_cast<u16>(record) : 1);
}

/// Gives the NTFS time of a date: the 100 ns intervals from 1601-01-01 UTC. A date that is not set gives the
/// fallback.
[[nodiscard]] u64 nt_time(const DateTime& d, const DateTime& fallback) noexcept;

/// Makes a resident attribute with its header: the type, the name, the value and the indexed flag.
[[nodiscard]] std::vector<u8> resident_attribute(u32 type, std::u16string_view name, std::span<const u8> value,
                                                 bool indexed, u16 id);

/// Makes a non-resident attribute with its header and its run list (from VCN 0), its data size and its initialized
/// size.
[[nodiscard]] std::vector<u8> non_resident_attribute(u32 type, std::u16string_view name,
                                                     std::span<const detail::NtfsRunSpec> runs, u64 data_size,
                                                     u64 initialized, u64 cluster_bytes, u16 id);

/// An MFT file record that is being built.
class Record {
public:
    /// Starts a record with its number, sequence number and flags.
    Record(u32 size, u64 number, u16 flags) : bytes_(size, 0) {
        std::memcpy(bytes_.data(), "FILE", 4);
        put16(&bytes_[0x04], 0x30);
        put16(&bytes_[0x06], 1 + size / kStride);
        put16(&bytes_[0x10], sequence_of(number));
        put16(&bytes_[0x12], flags & kInUse ? 1 : 0);
        used_ = align8(0x30 + 2 * (1 + usize{size} / kStride));
        put16(&bytes_[0x14], used_);
        put16(&bytes_[0x16], flags);
        put32(&bytes_[0x1C], size);
        put32(&bytes_[0x2C], number);
    }

    /// Sets the hard link count: the directory entries that point to the record.
    void set_links(u16 links) noexcept { put16(&bytes_[0x12], links); }
    /// Sets the sequence number, which a reused record keeps.
    void set_sequence(u16 sequence) noexcept { put16(&bytes_[0x10], sequence); }

    /// Gives the free bytes, less the end marker.
    [[nodiscard]] usize free() const noexcept { return bytes_.size() - used_ - 8; }

    /// Adds a resident attribute.
    Result<void> resident(u32 type, std::u16string_view name, std::span<const u8> value, bool indexed = false) {
        return add(resident_attribute(type, name, value, indexed, next_id_));
    }

    /// Adds a non-resident attribute with its runs, data size and initialized size.
    Result<void> non_resident(u32 type, std::u16string_view name, const std::vector<detail::NtfsRunSpec>& runs,
                              u64 data_size, u64 initialized, u64 cluster_bytes) {
        return add(non_resident_attribute(type, name, runs, data_size, initialized, cluster_bytes, next_id_));
    }

    /// Ends the attributes, puts the update sequence array and gives the bytes.
    std::vector<u8> finish() {
        put32(&bytes_[used_], kEnd);
        put32(&bytes_[0x18], used_ + 8);
        put16(&bytes_[0x28], next_id_);
        detail::protect_ntfs_block(bytes_, 0x30, 1);
        return std::move(bytes_);
    }

private:
    /// Copies an attribute after the others, or fails when the record has no space.
    Result<void> add(const std::vector<u8>& attribute) {
        if (used_ + attribute.size() + 8 > bytes_.size()) {
            return fail(ErrorCode::invalid_argument, "An NTFS file record is full");
        }
        std::copy(attribute.begin(), attribute.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(used_));
        used_ += attribute.size();
        ++next_id_;
        return {};
    }

    std::vector<u8> bytes_;  ///< The record.
    usize used_{0};          ///< The bytes in use.
    u16 next_id_{0};         ///< The next attribute id.
};

/// Makes a $STANDARD_INFORMATION value (NTFS 3.x, 72 bytes) with the security id of the files.
[[nodiscard]] std::vector<u8> standard_information(u64 time, u32 attributes, u32 security_id = kSecurityId);

/// Makes a $FILE_NAME value.
[[nodiscard]] std::vector<u8> file_name(u64 parent, u64 time, u64 allocated, u64 size, u32 flags,
                                        std::u16string_view name, u8 space);

/// One entry of an index: the bytes of the entry without the sub-node VCN and the flags, and its child.
struct IndexEntry {
    std::vector<u8> bytes;  ///< The entry header and the key (and the data of a view index), 8-byte aligned.
    s64 child{-1};          ///< The INDX block of the sub-node, or -1.
};

/// Makes a file name index entry for a file reference and a $FILE_NAME value.
[[nodiscard]] IndexEntry name_entry(u64 file, std::span<const u8> key);

/// Gives the bytes of an entry in a node: the entry, and the VCN of its sub-node.
[[nodiscard]] usize entry_bytes(const IndexEntry& e) noexcept;

/// One node of an index: its entries and the child of its end entry.
struct IndexNode {
    std::vector<IndexEntry> entries;  ///< The entries in collation order.
    s64 end_child{-1};                ///< The INDX block of the end entry, or -1.

    /// Gives the bytes of the entries and the end entry.
    [[nodiscard]] usize bytes() const noexcept {
        usize n = 0x10 + (end_child >= 0 ? 8 : 0);
        for (const auto& e : entries) {
            n += entry_bytes(e);
        }
        return n;
    }
};

/// Puts the entries of a node, with the flags and the sub-node VCNs, from a place; gives the bytes put.
usize put_entries(const IndexNode& node, u8* out, u64 vcn_per_block);

/// Gives the bytes before the entries of an INDX block: the header with its update sequence array.
constexpr usize index_header_bytes(usize block_bytes) noexcept {
    return align8(0x28 + 2 * (1 + block_bytes / kStride));
}

/// Builds a B+ tree of entries: INDX blocks of block_bytes from the leaves up, until the entries of the top fit in the
/// root. Gives the root node; the blocks get their nodes in the order of their numbers.
[[nodiscard]] IndexNode build_tree(std::vector<IndexEntry> entries, usize root_space, std::vector<IndexNode>& blocks,
                                   usize block_bytes = kIndexBlock);

/// Makes an INDX block of block_bytes of a node at a VCN.
[[nodiscard]] std::vector<u8> index_block(const IndexNode& node, u64 vcn, u64 vcn_per_block,
                                          usize block_bytes = kIndexBlock);

/// Makes an $INDEX_ROOT value with a node, for INDX blocks of block_bytes.
[[nodiscard]] std::vector<u8> index_root(u32 indexed_type, u32 collation, const IndexNode& node, bool large,
                                         u64 vcn_per_block, u32 cluster_bytes, usize block_bytes = kIndexBlock);

/// Makes an entry of a view index ($SII, $SDH, $R, $O, $Q): the key and the data after it, in an entry of length bytes.
[[nodiscard]] IndexEntry view_entry(std::span<const u8> key, std::span<const u8> data, usize length);

/// Makes the $SDS stream of $Secure with one descriptor, of the ID kSecurityId, and its copy: everyone can do all.
[[nodiscard]] std::vector<u8> security_stream();

/// Makes an entry of an index of $Secure.
/// @param header The header of an $SDS entry (kSdsHeader bytes).
/// @param by_hash True for $SDH, false for $SII.
[[nodiscard]] IndexEntry security_entry(std::span<const u8> header, bool by_hash);

/// Makes the $AttrDef table: 15 attribute definitions and an empty one, 160 bytes each.
[[nodiscard]] std::vector<u8> attribute_definitions();

/// Gives the upper case of a name with the table of ntfs_upcase_table().
[[nodiscard]] std::u16string upcase(std::u16string_view name);

/// Tells if a name has a character that Windows does not allow in a file name.
[[nodiscard]] bool bad_name(std::u16string_view name) noexcept;

/// Tells if a name is a valid upper case 8.3 name, which the Win32 and DOS name space can keep in one name.
[[nodiscard]] bool dos_name(std::u16string_view name) noexcept;

/// Tells if a long name needs a second name in the DOS name space: false when the name or its upper-case key is a
/// valid 8.3 name (then one name in the Win32 and DOS name space keeps it, as Windows makes it).
[[nodiscard]] inline bool needs_dos_name(std::u16string_view name, std::u16string_view key) noexcept {
    return !dos_name(name) && !dos_name(key);
}

/// Makes the DOS name of a long name ("LONGNA~1.TXT") that taken() refuses for no name already in the folder. The
/// tails start at first_tail (at least 1); first_tail becomes the tail after the one used, so that the next name
/// with the same start does not try the used tails again. It gives an empty name when no tail below 1000000 is free.
[[nodiscard]] std::u16string make_dos_name(std::u16string_view name, u32& first_tail,
                                           const std::function<bool(const std::u16string&)>& taken);

}  // namespace dc::fs::ntfs_detail
