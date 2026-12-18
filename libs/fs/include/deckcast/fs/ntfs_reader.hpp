// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An NTFS reader, from public documentation of the NTFS on-disk format: the boot sector, the MFT file records with
/// their update sequence arrays, the attributes (resident and non-resident, with run lists and attribute lists), the
/// $I30 B+ tree indexes of the folders, and the LZNT1 compression of Microsoft "[MS-XCA] Xpress Compression
/// Algorithm", section 2.5. Hard disks of Windows computers and USB drives with large files use it. The reader gives
/// the same Entry values as the ISO 9660 reader. It reads the unnamed data stream of each file: plain, sparse or
/// compressed. Encrypted files (EFS) give unsupported.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/recover.hpp>
#include <deckcast/fs/volume.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The facts of an NTFS volume, from its boot sector and $Volume.
struct NtfsInfo {
    std::string label;      ///< The volume label of $Volume, or empty.
    u64 serial{0};          ///< The volume serial number.
    u32 sector_bytes{512};  ///< The bytes of one sector.
    u32 cluster_bytes{0};   ///< The bytes of one cluster.
    u64 clusters{0};        ///< The clusters of the volume.
    u32 record_bytes{0};    ///< The bytes of one MFT file record.
    u32 index_bytes{0};     ///< The bytes of one index block (INDX).
    u8 major{0};            ///< The NTFS version of $Volume, for example 3.
    u8 minor{0};            ///< The minor version, for example 1.
};

/// One run of clusters of a non-resident stream. A sparse run has no clusters on the volume and reads as zeros.
struct NtfsRun {
    u64 vcn{0};          ///< The first cluster of the run in the stream.
    u64 lcn{0};          ///< The first cluster of the run on the volume. Not used for a sparse run.
    u64 length{0};       ///< The clusters of the run.
    bool sparse{false};  ///< The run has no clusters.
};

/// A data stream of a file: in the MFT record (resident) or in runs of clusters.
struct NtfsStream {
    u64 size{0};                ///< The bytes of the stream.
    u64 initialized{0};         ///< The bytes that were written. The bytes after them read as zeros.
    bool resident{false};       ///< The data is in the record.
    std::vector<u8> data;       ///< The data of a resident stream.
    std::vector<NtfsRun> runs;  ///< The runs of a non-resident stream, in the order of their VCN.
    bool compressed{false};     ///< The runs hold LZNT1 compression units.
    bool encrypted{false};      ///< The stream is encrypted (EFS). The reader does not read it.
    u32 compression_unit{0};    ///< The clusters of one compression unit (16 for NTFS compression).
};

/// An open NTFS volume. The source must live longer than the volume. Entry::id is the number of the MFT file record,
/// and Entry::extents is empty: read() follows the runs. Dates are UTC (Entry::modified has an offset of 0).
class NtfsVolume final : public Volume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const NtfsInfo& info() const noexcept { return info_; }
    /// Lists a folder from its $I30 index: the Win32 or POSIX name of each entry, without the DOS 8.3 names and,
    /// in the root folder, without the system files ($MFT, $Extend and the others). The hidden and the system flags
    /// set Entry::hidden. The size of a file comes from its record, because the index can keep an old size.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result is the number of
    /// bytes read. An encrypted file gives unsupported. Damaged runs or compressed data give parse.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Gives the unnamed data stream of a file record.
    [[nodiscard]] Result<NtfsStream> data_stream(u64 record);
    /// Finds the deleted files and folders (docs/specs/disc-storage.md, section 6.1). A delete clears the in-use
    /// flag of the MFT record and the bits of its clusters in $Bitmap, so the record keeps the name, the parent
    /// folder and the runs. The scan reads each record that is not in use and not an extension record. The path
    /// comes from the parent references: live folders, then deleted folders; "/?" stands for a parent that is not
    /// known any more. The data of a small file is in the record (Entry::data); the data of a larger file is in its
    /// runs (Entry::extents). The confidence is low when a live file uses some of its clusters. The scan drops a file
    /// whose first cluster is in use, a file without data or with data of one byte value only, and compressed,
    /// encrypted and sparse files. It does not write to the source.
    [[nodiscard]] Result<std::vector<RecoveredFile>> deleted();
    /// Gives the byte ranges of the free clusters of $Bitmap, joined where they follow each other, for
    /// find_lost_files(). Extent::block is a byte offset in the source.
    [[nodiscard]] Result<std::vector<Extent>> free_space() override;

    /// One attribute of a file record, with the parts of an attribute list put together.
    struct Attribute {
        u32 type{0};                ///< The attribute type, for example 80h ($DATA).
        std::u16string name;        ///< The name of the attribute, for example "$I30", or empty.
        u16 flags{0};               ///< The flags: 0001h compressed, 4000h encrypted, 8000h sparse.
        bool resident{false};       ///< The value is in the record.
        std::vector<u8> value;      ///< The value of a resident attribute.
        u64 size{0};                ///< The bytes of a non-resident value.
        u64 initialized{0};         ///< The bytes of a non-resident value that were written.
        u8 compression_unit{0};     ///< The base-2 logarithm of the clusters of a compression unit, or 0.
        std::vector<NtfsRun> runs;  ///< The runs of a non-resident value.
    };

protected:
    /// Compares a name in a path with the name of an entry: NTFS ignores the case of the letters.
    [[nodiscard]] bool names_match(std::string_view entry_name, std::string_view path_part) const override;
    /// Gives the depth limit of the read limits.
    [[nodiscard]] int max_depth() const noexcept override;
    /// Gives the plan of a secure erase: the clusters of the unnamed data stream of each file and of each file below a
    /// folder. The plan has no writes that delete entries: the files stay in their folders. A file whose data is in
    /// its MFT record is in ErasePlan::kept.
    [[nodiscard]] Result<ErasePlan> plan_erase(const std::vector<std::string>& paths) override;

private:
    /// Adds the clusters of the data of a file to a plan, or the file to its kept list.
    [[nodiscard]] Result<void> add_runs(const std::string& path, const Entry& file, ErasePlan& plan);
    /// Lets open_ntfs fill the volume.
    friend Result<NtfsVolume> open_ntfs(BlockSource& source, const ReadLimits& limits);

    /// Keeps the source and the limits.
    NtfsVolume(BlockSource& source, ReadLimits limits) noexcept;

    /// Reads an MFT file record and applies its update sequence array. A record that is not in use gives not_found.
    [[nodiscard]] Result<std::vector<u8>> read_record(u64 number);
    /// Reads $Bitmap: one bit for each cluster of the volume.
    [[nodiscard]] Result<std::vector<u8>> cluster_bitmap();
    /// Reads an MFT file record and applies its update sequence array, also when it is not in use.
    [[nodiscard]] Result<std::vector<u8>> read_any_record(u64 number);
    /// Gives the attributes of a file record, with those of its extension records (attribute list).
    [[nodiscard]] Result<std::vector<Attribute>> attributes(u64 number);
    /// Reads the whole value of an attribute (resident or non-resident), up to a limit of bytes.
    [[nodiscard]] Result<std::vector<u8>> attribute_value(const Attribute& attribute, u64 limit);
    /// Makes the stream of an attribute.
    [[nodiscard]] NtfsStream stream_of(const Attribute& attribute) const;

    BlockSource* source_;
    ReadLimits limits_;
    NtfsInfo info_;
    std::vector<NtfsRun> mft_runs_;   ///< The runs of the $DATA stream of $MFT.
    u64 mft_bytes_{0};                ///< The bytes of the $DATA stream of $MFT.
    u64 last_record_{~u64{0}};        ///< read(): the record of the last file read.
    NtfsStream last_stream_;          ///< read(): the stream of the last file read.
    u64 last_unit_{~u64{0}};          ///< read(): the compression unit in last_unit_data_.
    std::vector<u8> last_unit_data_;  ///< read(): the bytes of the last compression unit that was expanded.
};

/// Opens the NTFS volume at the start of a source. It checks the boot sector, reads $MFT and $Volume (the label and
/// the version), and checks that the root folder has an index. It fails with parse for a source without NTFS.
[[nodiscard]] Result<NtfsVolume> open_ntfs(BlockSource& source, const ReadLimits& limits = {});

/// Tells if the first sector of a source is an NTFS boot sector that open_ntfs() accepts.
[[nodiscard]] bool has_ntfs(BlockSource& source);

/// Reads bytes of a stream from a byte offset, on a volume with clusters of cluster_bytes. It reads sparse runs and
/// the bytes after the initialized size as zeros, and expands compressed units with LZNT1. unit_cache keeps the last
/// expanded unit (pass the same values to the next call to read the next bytes fast). The result is the number of
/// bytes read: it stops at the end of the stream.
[[nodiscard]] Result<usize> read_ntfs_stream(BlockSource& source, u32 cluster_bytes, const NtfsStream& stream,
                                             u64 offset, std::span<u8> out, u64& unit_index,
                                             std::vector<u8>& unit_cache);

/// Expands LZNT1 data ([MS-XCA] section 2.5): chunks of up to 4096 bytes, each with a 2-byte header, compressed with
/// flag bytes and back references, or stored. A chunk that gives fewer than 4096 bytes and is not the last one is
/// padded with zeros to 4096 bytes. The result is the number of bytes put in out; the output stops at its end. Bad
/// data (a back reference before the start of the chunk, a chunk past the end of the input) gives parse.
[[nodiscard]] Result<usize> lznt1_decompress(std::span<const u8> in, std::span<u8> out);

}  // namespace dc::fs
