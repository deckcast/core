// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The $MFT of an NTFS volume in memory, for the tools that change a volume in place: the resize
/// (ntfs_resize.cpp) and the editor (ntfs_editor.cpp). It reads the boot sector fields, all the file records, finds
/// attributes in a record, changes the runs and the sizes of a non-resident attribute, and writes the changed
/// records to $MFT and $MFTMirr with a new update sequence number.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::detail {

/// The places and the sizes of an NTFS volume, from its boot sector.
struct NtfsGeometry {
    u32 bps{0};            ///< The bytes of a sector.
    u32 spc{0};            ///< The sectors of a cluster.
    u64 cluster_bytes{0};  ///< The bytes of a cluster.
    u64 total{0};          ///< The sectors of the volume (without the backup boot sector).
    u64 clusters{0};       ///< The clusters of the volume.
    u64 record_bytes{0};   ///< The bytes of an MFT record.
    u64 index_bytes{0};    ///< The bytes of an INDX block.
    u64 mft_lcn{0};        ///< The first cluster of $MFT.
};

/// Reads the fields of an NTFS boot sector. It is false for another boot sector, a sector size that is not the size
/// of the drive sectors, or fields that do not fit in bytes.
[[nodiscard]] bool read_ntfs_boot(std::span<const u8> boot, u32 drive_sector, u64 bytes, NtfsGeometry& out) noexcept;

/// The records of $MFT in memory. A record that is in use has its update sequence array applied.
class NtfsMft {
public:
    /// The attribute types that the users of the class find.
    static constexpr u32 kAttributeList = 0x20;
    static constexpr u32 kFileName = 0x30;
    static constexpr u32 kVolumeInformation = 0x70;
    static constexpr u32 kData = 0x80;
    static constexpr u32 kIndexRoot = 0x90;
    static constexpr u32 kIndexAllocation = 0xA0;
    static constexpr u32 kBitmap = 0xB0;
    static constexpr u32 kEnd = 0xFFFFFFFF;
    /// The records of the system files.
    static constexpr u64 kRecordMft = 0;
    static constexpr u64 kRecordMirror = 1;
    static constexpr u64 kRecordLog = 2;
    static constexpr u64 kRecordVolume = 3;
    static constexpr u64 kRecordRoot = 5;
    static constexpr u64 kRecordBitmap = 6;
    static constexpr u64 kRecordBadClus = 8;
    static constexpr u64 kRecordUpcase = 10;

    /// Keeps the drive, the byte offset of the volume and its geometry.
    NtfsMft(RawDrive& drive, u64 offset, const NtfsGeometry& geometry) noexcept
        : drive_(drive), offset_(offset), g_(geometry) {}

    /// Reads record 0, the runs of $MFT and then all the records (up to max_bytes). It fails with unsupported for
    /// a $MFT with an attribute list or more bytes than max_bytes, and with parse for a damaged record.
    [[nodiscard]] Result<void> load(u64 max_bytes);

    /// Gives the bytes of a record.
    [[nodiscard]] std::span<u8> record(u64 n) noexcept;
    /// Tells if a record is in use (its flag was set when it was read, or set_in_use() set it).
    [[nodiscard]] bool in_use(u64 n) const noexcept { return n < in_use_.size() && in_use_[static_cast<usize>(n)]; }
    /// Sets the in-use mark of a record (not its flag).
    void set_in_use(u64 n, bool on) { in_use_[static_cast<usize>(n)] = on; }
    /// Gives the records in memory.
    [[nodiscard]] u64 count() const noexcept { return in_use_.size(); }
    /// Gives the runs of the $DATA stream of $MFT.
    [[nodiscard]] const std::vector<NtfsRun>& runs() const noexcept { return runs_; }
    /// Sets the runs of $MFT after a move or a growth.
    void set_runs(std::vector<NtfsRun> runs) { runs_ = std::move(runs); }
    /// Adds count empty records (all zeros, not in use) at the end.
    void grow(u64 count);
    /// Gives the geometry.
    [[nodiscard]] const NtfsGeometry& geometry() const noexcept { return g_; }

    /// Gives the offset of the first attribute of a type and name in a record, or 0.
    [[nodiscard]] static usize find(std::span<const u8> r, u32 type, std::u16string_view name);
    /// Gives the offset of the part of an attribute that starts at a VCN (0 for a resident attribute), or 0.
    [[nodiscard]] static usize find_part(std::span<const u8> r, u32 type, std::u16string_view name, u64 start_vcn);
    /// Gives the name of the attribute at an offset.
    [[nodiscard]] static std::u16string name_of(std::span<const u8> r, usize at);
    /// Reads the runs of the non-resident attribute at an offset.
    [[nodiscard]] Result<std::vector<NtfsRun>> runs_of(std::span<const u8> r, usize at) const;
    /// Writes new runs into a non-resident attribute of a record: the attribute becomes longer or shorter, and the
    /// attributes after it move. It fails with invalid_argument when the record has no room.
    [[nodiscard]] Result<void> put_runs(u64 n, u32 type, std::u16string_view name, const std::vector<NtfsRun>& runs);
    /// Sets the last VCN (from the runs), the allocated, data and initialized bytes of a non-resident attribute.
    void put_sizes(u64 n, u32 type, std::u16string_view name, const std::vector<NtfsRun>& runs, u64 allocated,
                   u64 size);
    /// Writes new runs into the non-resident attribute at an offset of a record: the attributes after it move, and the
    /// lengths change. It fails with invalid_argument when the record has no room, and then changes nothing.
    [[nodiscard]] static Result<void> replace_runs(std::span<u8> r, usize at, const std::vector<NtfsRun>& runs);
    /// Removes the attribute at an offset of a record: the attributes after it move back.
    static void remove_attribute(std::span<u8> r, usize at);
    /// Puts an attribute in a record in the order of the types, with the next attribute id of the record. It fails
    /// with io when the record has no room.
    [[nodiscard]] static Result<void> insert_attribute(std::span<u8> r, std::vector<u8> attribute);
    /// Marks a record to write.
    void mark(u64 n) { dirty_.push_back(n); }

    /// Writes each marked record with a new update sequence number to $MFT, and the first records to $MFTMirr when
    /// one of them changed (or always, with force_mirror).
    [[nodiscard]] Result<void> write_records(const std::vector<NtfsRun>& mirror, bool force_mirror = false);
    /// Reads or writes bytes of a stream at a byte offset through its runs. The bytes must be inside the runs.
    [[nodiscard]] Result<void> stream_io(const std::vector<NtfsRun>& runs, u64 at, std::span<u8> data, bool write);
    /// Fills $LogFile with FFh, as ntfsresize and ntfsfix do: Windows makes a new log at the next mount.
    [[nodiscard]] Result<void> reset_log();

private:
    /// Reads or writes bytes at a byte offset of the drive, also when they are not whole sectors.
    [[nodiscard]] Result<void> io_at(u64 disk, std::span<u8> data, bool write);

    RawDrive& drive_;
    u64 offset_;
    NtfsGeometry g_;
    std::vector<NtfsRun> runs_;
    std::vector<u8> mft_;
    std::vector<bool> in_use_;
    std::vector<u64> dirty_;
};

}  // namespace dc::fs::detail
