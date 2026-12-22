// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The NTFS checker (check_ntfs()) and its repair mode (repair_volume()). The steps of the check are in three files:
/// ntfs_check.cpp (the boot sector, the MFT records, the attributes, $MFTMirr, the bitmaps, the names and the
/// clusters), ntfs_check_index.cpp (one walker of the B+ tree indexes for the $I30 folder indexes and the view indexes)
/// and ntfs_check_extend.cpp ($Secure, the $Extend files, the reparse points, the extended attributes, the folder tree
/// from the root, and hibernation). The repair mode is in two files: ntfs_repair.cpp (the edits of the records and the
/// attributes, the clusters, the attribute lists, the system files and the end of a pass) and ntfs_repair_index.cpp
/// (the indexes, $Secure and the files that no folder names).
///
/// The steps follow the passes of the open-source NTFS checkers: $MFT and its bitmap first, then each record, then
/// the system files, then each index from the root, then the records that no index reaches.

#include "volume_checker.hpp"

#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/ntfs_reader.hpp>

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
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
inline constexpr u32 kAttrLast = 0x100;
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
inline constexpr u64 kRecordBoot = 7;
inline constexpr u64 kRecordBadClus = 8;
inline constexpr u64 kRecordSecure = 9;
inline constexpr u64 kRecordUpcase = 10;
inline constexpr u64 kRecordExtend = 11;
/// The records below this one are system files; their attributes stay in memory.
inline constexpr u64 kSystemRecords = 16;
/// The records below this one are system or reserved records, which can be in use without a name.
inline constexpr u64 kFirstUserRecord = 24;
/// The name spaces of a $FILE_NAME.
inline constexpr u8 kNamespacePosix = 0;
inline constexpr u8 kNamespaceWin32 = 1;
inline constexpr u8 kNamespaceDos = 2;
inline constexpr u8 kNamespaceLast = 3;  ///< Win32 and DOS in one name.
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
/// The bytes of $Boot at the start of the volume.
inline constexpr u64 kBootFileBytes = 8192;
/// The records that $MFTMirr always has.
inline constexpr u64 kMirrorRecords = 4;

}  // namespace ntfs_check

/// Gives UTF-8 text of a UTF-16 name for a finding. An unpaired surrogate becomes '?'.
[[nodiscard]] std::string ntfs_text_of(std::u16string_view units);

/// Gives the UTF-16 code units of little-endian bytes.
[[nodiscard]] std::u16string ntfs_units_of(const u8* p, usize count);

struct NtfsKeptAttribute;

/// Sets or clears a bit of a bitmap. A bit past the end of the bitmap does not change.
inline void set_bit(std::span<u8> bitmap, u64 bit, bool on) noexcept {
    if (bit / 8 < bitmap.size()) {
        u8& b = bitmap[static_cast<usize>(bit / 8)];
        const auto mask = static_cast<u8>(1U << (bit % 8));
        b = static_cast<u8>(on ? b | mask : b & ~mask);
    }
}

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
    bool has_si{false};               ///< The file has a $STANDARD_INFORMATION.
    bool holds_si{false};             ///< The record itself has a $STANDARD_INFORMATION: it is a base record.
    bool has_data{false};             ///< The record has an unnamed $DATA.
    bool has_reparse{false};          ///< The record has a $REPARSE_POINT.
    bool has_object_id{false};        ///< The record has an $OBJECT_ID.
    bool has_efs{false};              ///< The record itself has a $LOGGED_UTILITY_STREAM, which holds the keys of EFS.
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
    std::vector<u64> list;            ///< The file references that the attribute list names.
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
    u64 initialized{0};    ///< The bytes that were written (in the part with VCN 0).
    u64 compressed{0};     ///< The compressed bytes (in the part with VCN 0 of a compressed or sparse attribute).
    u64 real_clusters{0};  ///< The clusters of the runs that are not sparse.
    u16 flags{0};          ///< The attribute flags.
};

/// Tells if a program must have written all the bytes of the attribute: the unnamed streams of the system files, thus
/// not the $Bad stream of $BadClus. A program reads zeros after the initialized size.
/// @param part The first part of the attribute.
[[nodiscard]] inline bool fully_initialized(const NtfsPart& part) noexcept {
    return part.base < ntfs_check::kSystemRecords && part.name.empty() &&
           (part.type == ntfs_check::kAttrData || part.type == ntfs_check::kAttrBitmap);
}

/// An attribute that the check keeps: of a system file, an index attribute, or an attribute read again later.
struct NtfsKeptAttribute {
    u32 type{0};                ///< The attribute type.
    std::u16string name;        ///< The attribute name.
    bool resident{false};       ///< The value is in the record.
    u16 flags{0};               ///< The attribute flags.
    std::vector<u8> value;      ///< The value of a resident attribute.
    u64 allocated{0};           ///< The allocated bytes, or the compressed bytes of a compressed or sparse attribute.
    u64 size{0};                ///< The data bytes.
    u64 initialized{0};         ///< The bytes that were written.
    u64 start_vcn{0};           ///< The first VCN of this part.
    u8 compression_unit{0};     ///< The base-2 logarithm of the clusters of a compression unit.
    std::vector<NtfsRun> runs;  ///< The runs of a non-resident attribute.
};

/// One attribute of a file, as an entry of its attribute list names it.
struct NtfsListItem {
    u32 type{0};          ///< The attribute type.
    std::u16string name;  ///< The attribute name.
    u64 start_vcn{0};     ///< The first VCN of the part, or 0 for a resident attribute.
    u64 reference{0};     ///< The file reference of the record that holds the attribute.
    u16 id{0};            ///< The attribute ID in that record.

    /// Compares each field, in the order of an attribute list.
    [[nodiscard]] auto operator<=>(const NtfsListItem&) const = default;
};

/// The header of an $SDS entry, or of the data of an $SII or $SDH entry.
struct NtfsSecureHeader {
    u32 hash{0};    ///< The hash of the descriptor.
    u32 id{0};      ///< The security ID.
    u64 offset{0};  ///< The byte offset of the entry in $SDS.
    u32 length{0};  ///< The bytes of the entry, with its header.

    /// Compares each field.
    [[nodiscard]] bool operator==(const NtfsSecureHeader&) const = default;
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
    /// the view indexes and the records that no index reaches, then the clusters. In the repair mode it then writes the
    /// indexes, the lists and the bitmaps of the pass.
    Result<void> check() override;

    /// Gives one of the two files its own copy of the shared clusters (ntfs_repair.cpp).
    void on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count) override;
    /// Frees the clusters, but not those that the repair took in this pass.
    void on_lost(u64 first, u64 count) override;
    /// Marks the clusters as used.
    void on_free_in_use(u64 first, u64 count) override;

private:
    /// What check_record_header() finds.
    enum class HeaderState : u8 {
        good,     ///< The record is in use and its header is valid.
        free,     ///< The record is not in use.
        damaged,  ///< The record cannot be used.
    };

    // ntfs_check.cpp: the boot sector, the records and the bitmaps.

    /// Runs the passes of the check, up to the clusters.
    Result<void> run_passes();

    /// Reads and checks the boot sector and its backup.
    Result<void> check_boot();
    /// Reads record 0 and the runs of $MFT (also the parts in extension records). When record 0 is damaged, it uses
    /// the copy in $MFTMirr.
    Result<void> load_mft_runs();
    /// Takes the runs of $MFT from the bytes of record 0 (before the fixups). $MFT must start at a cluster.
    Result<void> use_mft_record(std::vector<u8> r0, u64 first_cluster);
    /// Reads each record of $MFT and checks it.
    Result<void> scan_records();
    /// Checks one record (its bytes before the fixups).
    void check_record(u64 n, std::span<u8> r);
    /// Checks the signature, the update sequence array and the header of a record, and applies its fixups.
    HeaderState check_record_header(u64 n, std::span<u8> r);
    /// Checks the attributes of a record in use and keeps their facts. In the repair mode it corrects or removes the
    /// attributes that are not valid, in r and on the volume.
    void check_attributes(u64 n, std::span<u8> r);
    /// Checks the value of a resident attribute and keeps its facts. It gives false for a value that is not valid.
    bool check_resident(u64 n, u64 base, u32 type, std::span<const u8> v, u64 offset);
    /// Notes that a base record has an attribute list, and checks the entries of its value.
    void read_list(u64 n, std::span<const u8> v, u64 offset);
    /// Finds the extension records of each base record, and those without a base record.
    void find_extensions();
    /// Checks the parts of each non-resident attribute together.
    void check_parts();
    /// Checks the attribute lists against the extension records.
    void check_extensions();
    /// Compares the attribute list of a base record with the attributes of its records.
    void check_list(u64 base);
    /// Checks the size of $MFT and the bitmap of $MFT against the in-use flags.
    Result<void> check_mft_bitmap();
    /// Compares $MFTMirr with the first records of $MFT.
    Result<void> check_mirror();
    /// Checks $Volume, $AttrDef, $Boot, $BadClus, $LogFile and $UpCase, and the names of the system files.
    Result<void> check_system_files();
    /// Checks $LogFile and the dirty flag.
    void check_log();
    /// Checks $UpCase and keeps its table.
    void check_upcase();
    /// Checks that each system file has its name.
    void check_system_names();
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
    /// Adds a finding of an index. In the repair mode, the end of the pass writes the index again.
    void add_index(u64 record, std::u16string_view name, FindingLevel level, std::string_view code, std::string text,
                   u64 offset);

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
    /// Finds hiberfil.sys of a hibernated Windows in the root folder, and tells if it is there.
    bool check_hibernation();
    /// Counts the extended attributes of an $EA value that a program must know. The result is empty when the chain is
    /// not valid.
    [[nodiscard]] static std::optional<u32> count_needed_ea(std::span<const u8> ea);
    /// Checks the $EA_INFORMATION and the $EA chain of a record. It gives false when they are not valid.
    bool check_ea(u64 n, std::span<const u8> info, std::span<const u8> ea);
    /// Gives the length field that a $REPARSE_POINT value must have, or nothing for a value that is too short.
    [[nodiscard]] static std::optional<u16> reparse_data_length(std::span<const u8> v);
    /// Checks the $REPARSE_POINT value of a record. It gives false when it is not valid.
    bool check_reparse_value(u64 n, std::span<const u8> v, u64 offset);
    /// Reads each compression unit of the compressed files (CheckOptions::deep).
    void check_compressed_data();

    // ntfs_repair.cpp: the edits of the records and the clusters.

    /// Reads one record as it is on the volume, before its fixups.
    [[nodiscard]] Result<std::vector<u8>> raw_record(u64 n);
    /// Gives a record that is damaged its valid form: from the copy in $MFTMirr, or from its own bytes when only the
    /// signature, the update sequence array or the header is damaged. Else it clears the record. r gets the record
    /// after the fixups. It gives false when the record cannot be used.
    bool rescue_record(u64 n, std::span<u8> r);
    /// Tells if a record of $MFTMirr is valid, and gives its bytes after the fixups.
    [[nodiscard]] std::optional<std::vector<u8>> mirror_record(u64 n);
    /// Tells if a record after the fixups has a valid header and valid attributes with valid runs.
    [[nodiscard]] bool record_valid(std::span<const u8> r) const;
    /// Writes a record (after its fixups) with a new update sequence number.
    void write_record(u64 n, std::span<const u8> r);
    /// Changes the bytes of a record after its fixups, and writes it. The change tells if it changed the record.
    bool edit_record(u64 n, const std::function<bool(std::span<u8>)>& change);
    /// Changes one attribute (the part that starts at a VCN) of a record. The change gets the record and the offset.
    bool edit_attribute(u64 record, u32 type, std::u16string_view name, u64 start_vcn,
                        const std::function<bool(std::span<u8>, usize)>& change);
    /// Removes one attribute (the part that starts at a VCN) of a record.
    bool drop_attribute(u64 record, u32 type, std::u16string_view name, u64 start_vcn);
    /// Removes all the parts of an attribute from the records of a file.
    bool drop_all(u64 base, u32 type, std::u16string_view name);
    /// Puts the attributes of a record in the order of their types, their names and their first VCN.
    void sort_attributes(std::span<u8> r) const;
    /// Moves the value of a resident attribute to an offset that is a multiple of 8.
    static bool align_value(std::span<u8> r, usize at);
    /// Puts an attribute in one record with an attribute ID that no other attribute of the record has. It gives false
    /// when the record has no room.
    bool put_attribute(std::span<u8> r, const std::vector<u8>& attribute) const;
    /// Puts an attribute in a record of a file: the base record, or an extension record when the base is full.
    bool insert_attribute(u64 base, const std::vector<u8>& attribute);
    /// Gives the base record and its extension records.
    [[nodiscard]] std::vector<u64> records_of(u64 base) const;
    /// Gives a record back as an empty record that is not in use, with the next sequence number.
    void clear_record(u64 n);
    /// Reads the kept attributes of a base record again after a change.
    void reload(u64 base);
    /// Notes that the attributes of a file changed, so that its attribute list needs a new form.
    void touch(u64 base);
    /// Gives the sizes of the first part of an attribute the values that its runs allow.
    void fix_sizes(const NtfsPart& head, u64 end_vcn, u64 real_clusters);
    /// Changes each $FILE_NAME value of a file, on the volume and in its facts. The change tells if it changed the
    /// value.
    bool edit_names(u64 base, const std::function<bool(std::span<u8>)>& change);
    /// Puts a $FILE_NAME value in a file, on the volume and in its facts.
    bool insert_name(u64 base, const std::vector<u8>& value);
    /// Makes the $FILE_NAME value of a system file.
    [[nodiscard]] std::vector<u8> system_name_value(u64 n) const;
    /// Removes the first $FILE_NAME with a value from a file, on the volume and in its facts.
    bool remove_name(u64 base, std::span<const u8> value);
    /// Changes the $STANDARD_INFORMATION value of a file.
    bool edit_standard_information(u64 base, const std::function<bool(std::span<u8>)>& change);
    /// Gives a value to the flags of $STANDARD_INFORMATION.
    void set_si_flags(u64 base, u32 flags);
    /// Gives each name with a name space that is not valid the name space that agrees with its form.
    void fix_name_spaces();
    /// Gives a file a new $STANDARD_INFORMATION with the dates and the flags of its name.
    void add_standard_information(u64 base);
    /// Decides if a record is a folder or a file, and makes its directory flag, its index and its data agree.
    void fix_folder_flag(u64 base);
    /// Removes the encryption or the compression from the flags of an unnamed $DATA that has the two.
    void fix_data_flags(u64 base);
    /// Makes a system record (1 to 15, without 9) again. It gives false for a record that it cannot make.
    bool rebuild_system_record(u64 n);
    /// Writes the contents of a system file again: $MFTMirr, $LogFile, $AttrDef, $Boot, $BadClus or $UpCase.
    bool rebuild_system_data(u64 n);
    /// Writes a new record of a file or a folder, and its facts. The attributes follow with insert_attribute().
    void start_record(u64 n, u16 flags, u16 sequence);
    /// Makes a non-resident attribute with bytes in new clusters. The result is empty when there is no space.
    [[nodiscard]] std::vector<u8> stream_attribute(u32 type, std::u16string_view name, std::span<const u8> bytes);
    /// Gives a system file the bytes of a stream: in its clusters when they are enough, else in new clusters.
    bool store_stream(u64 base, u32 type, std::u16string_view name, std::span<const u8> bytes);
    /// Writes bytes at an offset of the value of a kept attribute.
    bool patch_value(u64 base, u32 type, std::u16string_view name, u64 at, std::span<const u8> bytes);
    /// Writes bytes at a byte offset of a stream through its runs.
    bool patch_runs(const std::vector<NtfsRun>& runs, u64 at, std::span<const u8> bytes);
    /// Writes a 64-bit field of the boot sector and of its backup.
    void patch_boot(usize field, u64 value);
    /// Reads $Bitmap into memory, or makes it from the runs of the files when it cannot be read.
    void load_bitmap();
    /// Marks clusters in the bitmap in memory.
    void mark_clusters(u64 first, u64 count, bool used);
    /// Takes free clusters: one run when there is one, else the free runs in order, up to a limit of runs. The runs
    /// start at a VCN. The result is empty when the volume does not have the clusters.
    [[nodiscard]] std::vector<NtfsRun> allocate(u64 count, u64 vcn = 0);
    /// Gives the clusters of runs back, but not those that another file uses too.
    void release(const std::vector<NtfsRun>& runs);
    /// Tells if no other file uses the clusters of the runs.
    [[nodiscard]] bool exclusive(const std::vector<NtfsRun>& runs) const;
    /// What move_clusters() did.
    enum class MoveResult : u8 {
        moved,     ///< The clusters have a new place.
        gone,      ///< The attribute does not use the clusters any more.
        no_space,  ///< The volume or the record has no space.
    };
    /// Moves clusters of a part of an attribute to free clusters.
    MoveResult move_clusters(const NtfsPart& part, u64 vcn, u64 lcn, u64 count);
    /// Cuts a part of an attribute at a VCN, or removes the attribute when it is not the data of a file.
    void cut_part(const NtfsPart& part, u64 vcn);
    /// Marks a record in the bitmap of $MFT in memory.
    void mark_record(u64 n, bool used);
    /// Gives a free record for a new file or folder, after it makes $MFT larger when no record is free.
    [[nodiscard]] std::optional<u64> new_record();
    /// Makes $MFT larger.
    bool grow_mft();
    /// Gives the attributes of a file that its attribute list must name.
    [[nodiscard]] std::vector<NtfsListItem> list_items(u64 base);
    /// Reads the value of the attribute list of a file. The result is empty when the file has none.
    [[nodiscard]] std::vector<u8> list_value(u64 base);
    /// Writes the attribute list of a file again, or removes it from a file with one record.
    void rebuild_list(u64 base);
    /// Moves one attribute from a full base record to an extension record.
    bool move_attribute_out(u64 base);
    /// Makes $MFT give the records that its size hides, or marks them as free.
    void show_hidden_records(u64 first, u64 end);
    /// Writes the changed bytes of a bitmap in memory to its attribute.
    void write_bits(u64 base, u32 type, std::vector<u8>& before, const std::vector<u8>& now);
    /// Writes the lists, the bitmaps, $LogFile, the dirty flag and $MFTMirr at the end of a pass.
    void finish_repair();
    /// Fills $LogFile with FFh, so that Windows starts a new log.
    void reset_log();
    /// Writes the first records of $MFT to $MFTMirr where they are different.
    void sync_mirror();

    // ntfs_repair_index.cpp: the indexes, $Secure and the files that no folder names.

    /// Notes that an index must be written again, with the code of the first finding.
    void mark_index(u64 record, std::u16string_view name, std::string_view code);
    /// Writes each marked index again.
    void rebuild_indexes();
    /// Writes the $I30 index of a folder again from the names of the records.
    bool rebuild_folder(u64 folder, usize& entries);
    /// Writes a view index again from its source.
    bool rebuild_view(u64 record, const std::u16string& name, usize& entries);
    /// Writes a sorted list of entries as an index of a record: $INDEX_ROOT, and INDX blocks when the root is full.
    bool write_index(u64 record, std::u16string_view name, u32 indexed_type, u32 rule,
                     std::vector<std::vector<u8>> entries);
    /// Reads all the valid entries of the root and of each INDX block of an index, in no order.
    [[nodiscard]] std::vector<std::vector<u8>> salvage_entries(u64 record, std::u16string_view name);
    /// Makes the index entry of a $FILE_NAME of a file, with the dates, the sizes and the flags of its attributes.
    [[nodiscard]] std::vector<u8> name_entry_of(u64 file, std::span<const u8> file_name,
                                                const std::vector<NtfsKeptAttribute>& attributes) const;
    /// Reads all the attributes of a file from its records.
    [[nodiscard]] std::vector<NtfsKeptAttribute> attributes_of(u64 base);
    /// Gives a file a name that no other file of the folder has, in place of a name that two files have. It gives the
    /// new $FILE_NAME value, or an empty one when it removed the name.
    [[nodiscard]] std::vector<u8> rename_duplicate(u64 file, std::span<const u8> file_name,
                                                   const std::set<std::u16string>& taken);
    /// Restores $SDS from its copies and reads its valid descriptors.
    void repair_secure(std::vector<u8> sds, std::map<u32, NtfsSecureHeader>& ids);
    /// Writes an $SDS stream with one security descriptor when the old one has none, and gives its ID.
    void new_secure_stream(std::map<u32, NtfsSecureHeader>& ids);
    /// Gives a file a security ID that $Secure has: that of its folder, or that of the root folder.
    void fix_security_id(u64 base);
    /// Gives the folder found.000 of the root, and makes it when it is not there.
    [[nodiscard]] std::optional<u64> lost_folder();
    /// Makes a folder with a name in a folder, in a record (or a free record).
    [[nodiscard]] std::optional<u64> make_folder(const std::u16string& name, u64 parent, std::optional<u64> record,
                                                 u16 sequence);
    /// Gives a name with a prefix and a number ("FILE0000.CHK") that found.000 does not have.
    [[nodiscard]] std::u16string lost_name(std::u16string_view prefix);
    /// Finds the file that names a folder, for the folders that the names of the records give.
    void find_parents();
    /// Finds a loop of folders above a folder and moves one folder of it to found.000.
    void repair_unreachable(u64 folder);
    /// Corrects the names of a file that check_names() found.
    void repair_names(u64 file);
    /// Puts a name in the folder of its lost parent, which the repair makes again: with its name when a folder still
    /// has an entry for it, else in found.000.
    void adopt_name(u64 file, const NtfsNameInfo& name);
    /// Gives a file the name of an index entry, when the file lost the name of this name space in the folder.
    void restore_name(u64 folder, u64 file, std::span<const u8> key, u16 sequence);
    /// Gives a file without a name a name in found.000, or clears its record when it has no data.
    void name_or_clear(u64 file);
    /// Moves a folder of a loop to found.000.
    void break_loop(u64 folder);

    // Helpers.

    /// Gives the kept attribute of a record with a type and a name, its parts joined in the order of their VCN.
    [[nodiscard]] std::optional<NtfsKeptAttribute> kept(u64 record, u32 type, std::u16string_view name) const;
    /// Reads the attributes of a base record (with its extension records) and keeps them in place of those that the
    /// scan kept. It does nothing when it did so before.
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
    std::deque<NtfsRecordInfo> records_;  ///< A deque: a new record of the repair mode does not move the others.
    std::vector<NtfsPart> parts_;
    std::unordered_map<u64, std::vector<NtfsKeptAttribute>> kept_;  ///< By base record.
    std::vector<std::vector<u8>> first_records_;                    ///< The fixed-up bytes of the records of $MFTMirr.
    std::vector<u64> folders_;                                      ///< The base records with an $I30 index.
    std::vector<u64> compressed_;                         ///< The base records with a compressed unnamed $DATA.
    std::unordered_map<u64, std::vector<u64>> children_;  ///< The folders and files of each folder (not DOS names).
    std::unordered_map<u64, std::vector<std::pair<std::u16string, u64>>> named_children_;  ///< Root and $Extend.
    std::unordered_set<u64> loaded_;                        ///< The records whose attributes load_attributes() read.
    std::unordered_map<u64, std::vector<u64>> extensions_;  ///< The extension records of each base record.
    std::vector<u16> upcase_{ntfs_upcase_table()};          ///< The table of the volume after check_upcase().
    ExtentLedger ledger_;

    // The repair mode.

    /// One run of a part of an attribute, for the repair of shared clusters.
    struct RunRef {
        usize part{0};  ///< The index in repair_parts_.
        NtfsRun run;    ///< The run.
    };
    std::vector<NtfsPart> repair_parts_;                        ///< The parts that run_refs_ names.
    std::unordered_map<u64, std::vector<RunRef>> run_refs_;     ///< The runs of each base record.
    std::set<u64> rewritten_;                                   ///< The system files that on_shared() wrote again.
    std::vector<std::pair<usize, std::pair<u64, u64>>> moved_;  ///< The part, the first VCN and the end of each move.
    std::vector<LedgerExtent> shared_;                          ///< The clusters that two files use, sorted.
    std::vector<LedgerExtent> allocated_;                       ///< The clusters that the repair took, sorted.
    std::vector<u8> bitmap_;                                    ///< $Bitmap.
    std::vector<u8> bitmap_before_;                             ///< $Bitmap as it is on the volume, or empty.
    std::vector<u8> mft_bits_;                                  ///< The bitmap of $MFT.
    std::vector<u8> mft_bits_before_;  ///< The bitmap of $MFT as it is on the volume, or empty.
    std::set<u64> touched_;            ///< The base records whose attribute list needs a new form.
    std::set<u64> bad_spaces_;         ///< The base records with a name space that is not valid.
    std::map<std::pair<u64, std::u16string>, std::string> marked_;  ///< The indexes to write again, with their code.
    std::map<u32, NtfsSecureHeader> security_ids_;                  ///< The descriptors of $Secure.
    std::unordered_map<u64, std::vector<u64>> by_parent_;           ///< The files that name each folder.
    /// The folder and the name in the entry of a folder whose record is lost, by the file reference of the entry.
    std::map<u64, std::pair<u64, std::u16string>> lost_entries_;
    std::map<u64, u64> adopted_;           ///< The new folder of each lost parent, by the file reference.
    std::optional<u64> lost_;              ///< The record of found.000.
    std::set<std::u16string> lost_names_;  ///< The names in found.000.
    std::set<u64> broken_loops_;           ///< The folders that break_loop() moved.
    u64 volume_bytes_{0};                  ///< The byte offset of the backup boot sector, or 0 without one.
    u64 next_free_record_{0};              ///< Where new_record() continues.
    bool secure_damaged_{false};           ///< $SDS, $SII or $SDH has a finding.
    bool log_unclean_{false};              ///< $LogFile has changes that the system did not apply.
    bool dirty_{false};                    ///< $Volume has the dirty flag.
    bool unresolved_{false};  ///< A record stays damaged: the clusters that no file uses can be its clusters.
    bool finished_{false};    ///< The bitmaps of the pass are written: no more clusters can be taken.
};

}  // namespace dc::fs::detail
