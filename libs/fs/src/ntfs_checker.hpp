// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The read-only NTFS checker (check_ntfs()). Its steps are in three files: ntfs_check.cpp (the boot sector, the MFT
/// records, the attributes, $MFTMirr, the bitmaps, the names and the clusters), ntfs_check_index.cpp (one walker of
/// the B+ tree indexes for the $I30 folder indexes and the view indexes) and ntfs_check_extend.cpp ($Secure, the
/// $Extend files, the reparse points, the extended attributes, the folder tree from the root, and hibernation).
///
/// The steps follow the passes of the open-source NTFS checkers: $MFT and its bitmap first, then each record, then
/// the system files, then each index from the root, then the records that no index reaches.

#include "volume_checker.hpp"

#include <deckcast/fs/ntfs_reader.hpp>

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dc::fs::detail {

namespace ntfs_check {

/// The attribute types that the check uses.
inline constexpr u32 kAttrStandardInformation = 0x10;
inline constexpr u32 kAttrAttributeList = 0x20;
inline constexpr u32 kAttrFileName = 0x30;
inline constexpr u32 kAttrObjectId = 0x40;
inline constexpr u32 kAttrSecurityDescriptor = 0x50;
inline constexpr u32 kAttrVolumeName = 0x60;
inline constexpr u32 kAttrVolumeInformation = 0x70;
inline constexpr u32 kAttrData = 0x80;
inline constexpr u32 kAttrIndexRoot = 0x90;
inline constexpr u32 kAttrIndexAllocation = 0xA0;
inline constexpr u32 kAttrBitmap = 0xB0;
inline constexpr u32 kAttrReparsePoint = 0xC0;
inline constexpr u32 kAttrEaInformation = 0xD0;
inline constexpr u32 kAttrEa = 0xE0;
inline constexpr u32 kAttrEnd = 0xFFFFFFFF;
/// The flags of a file record header.
inline constexpr u16 kRecordInUse = 0x0001;
inline constexpr u16 kRecordDirectory = 0x0002;
/// The flags of an attribute.
inline constexpr u16 kAttrCompressed = 0x0001;
inline constexpr u16 kAttrCompressionMask = 0x00FF;
inline constexpr u16 kAttrEncrypted = 0x4000;
inline constexpr u16 kAttrSparse = 0x8000;
/// The file attribute flags of $STANDARD_INFORMATION and $FILE_NAME.
inline constexpr u32 kFileSparse = 0x0200;
inline constexpr u32 kFileReparse = 0x0400;
inline constexpr u32 kFileCompressed = 0x0800;
inline constexpr u32 kFileEncrypted = 0x4000;
inline constexpr u32 kFileDirectory = 0x10000000;
/// The dirty flag of $VOLUME_INFORMATION.
inline constexpr u16 kVolumeDirty = 0x0001;
/// The record number bits of a file reference.
inline constexpr u64 kRecordMask = 0x0000FFFFFFFFFFFFULL;
/// The records of the system files.
inline constexpr u64 kRecordMft = 0;
inline constexpr u64 kRecordMirror = 1;
inline constexpr u64 kRecordLog = 2;
inline constexpr u64 kRecordVolume = 3;
inline constexpr u64 kRecordAttrDef = 4;
inline constexpr u64 kRecordRoot = 5;
inline constexpr u64 kRecordBitmap = 6;
inline constexpr u64 kRecordSecure = 9;
inline constexpr u64 kRecordUpcase = 10;
inline constexpr u64 kRecordExtend = 11;
/// The records below this one are system files; their attributes stay in memory.
inline constexpr u64 kSystemRecords = 16;
/// The records below this one are system or reserved records, which can be in use without a name.
inline constexpr u64 kFirstUserRecord = 24;
/// The DOS name space of a $FILE_NAME, and the largest name space.
inline constexpr u8 kNamespaceDos = 2;
inline constexpr u8 kNamespaceLast = 3;
/// The bytes of $UpCase: one UTF-16 code unit for each of the 65,536 code units.
inline constexpr u64 kUpcaseBytes = 131072;
/// The deepest B+ tree index that the check follows.
inline constexpr int kMaxIndexDepth = 32;
/// The bytes of $MFT that one read gives.
inline constexpr u64 kMftChunk = u64{1} << 20U;
/// The collation rules of an index root.
inline constexpr u32 kCollateBinary = 0x00;
inline constexpr u32 kCollateFileName = 0x01;
inline constexpr u32 kCollateUlong = 0x10;
inline constexpr u32 kCollateSid = 0x11;
inline constexpr u32 kCollateSecurityHash = 0x12;
inline constexpr u32 kCollateUlongs = 0x13;
/// The bytes of a $STANDARD_INFORMATION of NTFS 3.0 and later (with the security ID and the USN).
inline constexpr usize kStandardInformationV3 = 72;
/// The bytes of one block of $SDS; each block has a copy in the next block.
inline constexpr u64 kSdsBlock = u64{256} << 10U;

}  // namespace ntfs_check

/// Gives UTF-8 text of a UTF-16 name for a finding. An unpaired surrogate becomes '?'.
[[nodiscard]] std::string ntfs_text_of(std::u16string_view units);

/// Gives the UTF-16 code units of little-endian bytes.
[[nodiscard]] std::u16string ntfs_units_of(const u8* p, usize count);

struct NtfsKeptAttribute;

/// Reads the attributes of one record (after the fixups) as kept attributes: the resident values and the runs. It
/// stops at the first attribute that is not valid (the scan of the records gives the finding).
void ntfs_parse_attributes(std::span<const u8> record, u64 clusters, u32 cluster_bytes,
                           std::vector<NtfsKeptAttribute>& out);

/// One $FILE_NAME of a record.
struct NtfsNameInfo {
    u64 parent{0};        ///< The file reference of the parent folder.
    std::u16string name;  ///< The name.
    u8 space{0};          ///< The name space: 0 POSIX, 1 Win32, 2 DOS, 3 Win32 and DOS.
    u32 flags{0};         ///< The file attribute flags of the $FILE_NAME.
    u64 created{0};       ///< The creation time.
    bool indexed{false};  ///< The index of the parent folder has an entry for this name.
};

/// The facts of one MFT record that the later steps use.
struct NtfsRecordInfo {
    bool in_use{false};               ///< The record is in use and its header is valid.
    bool folder_flag{false};          ///< The header has the directory flag.
    bool view_flag{false};            ///< The header has the view index flag ($Secure, $Quota, $ObjId, $Reparse).
    bool has_index{false};            ///< The record has an $I30 $INDEX_ROOT.
    bool has_list{false};             ///< The record has an $ATTRIBUTE_LIST.
    bool has_si{false};               ///< The record has a $STANDARD_INFORMATION.
    bool has_data{false};             ///< The record has an unnamed $DATA.
    bool has_reparse{false};          ///< The record has a $REPARSE_POINT.
    bool has_object_id{false};        ///< The record has an $OBJECT_ID.
    bool reached{false};              ///< The walk from the root folder reached the record.
    u16 sequence{0};                  ///< The sequence number.
    u16 links{0};                     ///< The hard link count of the header.
    u16 data_flags{0};                ///< The flags of the unnamed $DATA.
    u32 si_flags{0};                  ///< The file attribute flags of $STANDARD_INFORMATION.
    u32 security_id{0};               ///< The security ID of $STANDARD_INFORMATION (NTFS 3.0), or 0.
    u32 reparse_tag{0};               ///< The tag of the reparse point.
    u64 base{0};                      ///< The file reference of the base record, or 0 for a base record.
    u64 si_created{0};                ///< The creation time of $STANDARD_INFORMATION.
    u64 usn{0};                       ///< The USN of $STANDARD_INFORMATION (NTFS 3.0), or 0.
    u64 data_size{0};                 ///< The bytes of the unnamed $DATA.
    std::array<u8, 16> object_id{};   ///< The object ID of $OBJECT_ID.
    std::vector<u64> list;            ///< The records that the attribute list names.
    std::vector<NtfsNameInfo> names;  ///< The $FILE_NAME attributes (of an extension record: they go to the base).
};

/// One part of a non-resident attribute, without its runs.
struct NtfsPart {
    u64 base{0};           ///< The base record.
    u64 record{0};         ///< The record that holds the part.
    u32 type{0};           ///< The attribute type.
    std::u16string name;   ///< The attribute name.
    u64 start_vcn{0};      ///< The first VCN of the part.
    u64 end_vcn{0};        ///< The VCN after the part (last VCN + 1).
    u64 allocated{0};      ///< The allocated bytes (in the part with VCN 0).
    u64 size{0};           ///< The data bytes (in the part with VCN 0).
    u64 compressed{0};     ///< The compressed bytes (in the part with VCN 0 of a compressed or sparse attribute).
    u64 real_clusters{0};  ///< The clusters of the runs that are not sparse.
    u16 flags{0};          ///< The attribute flags.
};

/// An attribute that the check keeps: of a system file, an index attribute, or an attribute read again later.
struct NtfsKeptAttribute {
    u32 type{0};                ///< The attribute type.
    std::u16string name;        ///< The attribute name.
    bool resident{false};       ///< The value is in the record.
    u16 flags{0};               ///< The attribute flags.
    std::vector<u8> value;      ///< The value of a resident attribute.
    u64 size{0};                ///< The data bytes.
    u64 initialized{0};         ///< The bytes that were written.
    u64 start_vcn{0};           ///< The first VCN of this part.
    u8 compression_unit{0};     ///< The base-2 logarithm of the clusters of a compression unit.
    std::vector<NtfsRun> runs;  ///< The runs of a non-resident attribute.
};

/// One entry of an index, as the index walker gives it.
struct NtfsIndexEntry {
    const u8* entry{nullptr};  ///< The entry header: for $I30 the file reference, else the data offset and length.
    usize length{0};           ///< The bytes of the entry.
    std::span<const u8> key;   ///< The key.
    std::span<const u8> data;  ///< The data of a view index entry (empty for $I30).
    u64 offset{0};             ///< The byte offset of the node of the entry, for a finding.
};

/// The NTFS checker.
class NtfsChecker final : public VolumeChecker {
public:
    /// Keeps the source and the options.
    NtfsChecker(BlockSource& source, const CheckOptions& options) : VolumeChecker(source, options, "NTFS") {}

protected:
    /// Runs the passes in order: the boot sector and $MFT, the records, the system files, the indexes from the root,
    /// the view indexes and the records that no index reaches, then the clusters.
    Result<void> check() override;

private:
    // ntfs_check.cpp: the boot sector, the records and the bitmaps.

    /// Reads and checks the boot sector and its backup.
    Result<void> check_boot();
    /// Reads record 0 and the runs of $MFT (also the parts in extension records).
    Result<void> load_mft_runs();
    /// Reads each record of $MFT and checks it.
    Result<void> scan_records();
    /// Checks one record (its bytes before the fixups).
    void check_record(u64 n, std::span<u8> r);
    /// Checks the attributes of a record in use and keeps their facts.
    void check_attributes(u64 n, std::span<const u8> r, usize first, usize used);
    /// Checks the value of a resident attribute and keeps its facts.
    void check_resident(u64 n, u64 base, u32 type, std::span<const u8> v, u64 offset);
    /// Checks the parts of each non-resident attribute together.
    void check_parts();
    /// Checks the extension records and the attribute lists.
    void check_extensions();
    /// Checks the size of $MFT and the bitmap of $MFT against the in-use flags.
    Result<void> check_mft_bitmap();
    /// Compares $MFTMirr with the first records of $MFT.
    Result<void> check_mirror();
    /// Checks $Volume, $AttrDef, $LogFile and $UpCase.
    Result<void> check_system_files();
    /// Checks the flags of each base record: directory, $DATA, $STANDARD_INFORMATION and reparse flags.
    void check_record_flags();
    /// Checks the names of each record against the indexes, the link counts and the dates.
    void check_names();
    /// Reads $Bitmap and compares it with the clusters of the files.
    Result<void> check_clusters();

    // ntfs_check_index.cpp: the B+ tree indexes.

    /// Checks the $I30 index of each folder.
    void check_indexes();
    /// Checks the $I30 index of one folder.
    void check_folder_index(u64 folder);
    /// Walks the B+ tree of the index of a record with a name ($I30, $SII, $SDH, $R, $O, $Q): the root, the INDX
    /// blocks, the order of the keys by the collation rule of the root, the depth of the leaves and the index bitmap.
    /// It calls the function for each entry with a key. It gives false when the index is missing or too damaged to walk
    /// (and adds the finding).
    bool walk_index(u64 record, std::u16string_view name, const std::function<void(const NtfsIndexEntry&)>& entry);
    /// Compares two keys by a collation rule.
    [[nodiscard]] int collate_keys(u32 rule, std::span<const u8> a, std::span<const u8> b) const noexcept;

    // ntfs_check_extend.cpp: $Secure, $Extend, the reparse points, the EAs, the tree and hibernation.

    /// Checks $SDS, $SII and $SDH of $Secure and the security ID of each file.
    void check_secure();
    /// Finds the files of $Extend ($ObjId, $Quota, $Reparse, $UsnJrnl, $Deleted) and checks their indexes.
    void check_extend();
    /// Checks the $R index of $Reparse against the reparse points of the records.
    void check_reparse_index(u64 record);
    /// Checks the $O index of $ObjId against the object IDs of the records.
    void check_object_id_index(u64 record);
    /// Checks the USN of each file against the size of the $J stream of $UsnJrnl.
    void check_usn(u64 record);
    /// Walks the folders from the root through the $I30 entries and finds the base records that it does not reach.
    void check_reachability();
    /// Finds hiberfil.sys of a hibernated Windows in the root folder.
    void check_hibernation();
    /// Checks the $EA_INFORMATION and the $EA chain of a record.
    void check_ea(u64 n, std::span<const u8> info, std::span<const u8> ea);
    /// Checks the $REPARSE_POINT value of a record.
    void check_reparse_value(u64 n, std::span<const u8> v, u64 offset);
    /// Reads each compression unit of the compressed files (CheckOptions::deep).
    void check_compressed_data();

    // Helpers.

    /// Gives the kept attribute of a record with a type and a name, its parts joined in the order of their VCN.
    [[nodiscard]] std::optional<NtfsKeptAttribute> kept(u64 record, u32 type, std::u16string_view name) const;
    /// Reads the attributes of a base record again (with its extension records) and keeps them, for a record whose
    /// attributes the scan did not keep. It does nothing when they are kept already.
    void load_attributes(u64 record);
    /// Reads the value of a kept attribute, up to a limit of bytes.
    [[nodiscard]] Result<std::vector<u8>> value_of(const NtfsKeptAttribute& a, u64 limit);
    /// Reads one record through the runs of $MFT and applies its fixups.
    [[nodiscard]] Result<std::vector<u8>> read_record(u64 n);
    /// Gives the record of a name in the root folder or in $Extend, or nothing (the names that the index walk kept).
    [[nodiscard]] std::optional<u64> child_of(u64 folder, std::u16string_view name) const;
    /// Gives the byte offset of a record in the volume, or 0 when $MFT does not reach it.
    [[nodiscard]] u64 record_offset(u64 n) const noexcept;
    /// Gives the text of a record for a finding: "MFT record N" and its first name.
    [[nodiscard]] std::string describe(u64 n) const;
    /// Compares two names as $I30 does: each code unit through the up-case table.
    [[nodiscard]] int collate(std::u16string_view a, std::u16string_view b) const noexcept;
    /// Tells if a record number is in $MFT and in use as a base record.
    [[nodiscard]] bool live_base(u64 n) const noexcept;

    u32 sector_bytes_{512};
    u64 cluster_bytes_{0};
    u64 clusters_{0};
    u64 total_sectors_{0};
    u64 record_bytes_{0};
    u64 index_bytes_{0};
    u64 mft_lcn_{0};
    u64 mirror_lcn_{0};
    std::vector<NtfsRun> mft_runs_;
    u64 mft_bytes_{0};
    u64 mft_allocated_{0};
    u64 record_count_{0};
    std::vector<NtfsRecordInfo> records_;
    std::vector<NtfsPart> parts_;
    std::unordered_map<u64, std::vector<NtfsKeptAttribute>> kept_;  ///< By base record.
    std::vector<std::vector<u8>> first_records_;                    ///< The fixed-up bytes of the records of $MFTMirr.
    std::vector<u64> folders_;                                      ///< The base records with an $I30 index.
    std::vector<u64> compressed_;                         ///< The base records with a compressed unnamed $DATA.
    std::unordered_map<u64, std::vector<u64>> children_;  ///< The folders and files of each folder (not DOS names).
    std::unordered_map<u64, std::vector<std::pair<std::u16string, u64>>> named_children_;  ///< Root and $Extend.
    std::unordered_set<u64> loaded_;  ///< The records whose attributes load_attributes() read.
    std::vector<u16> upcase_;
    ExtentLedger ledger_;
};

}  // namespace dc::fs::detail
