// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The editor of an NTFS volume on a drive (the VolumeWriter of NTFS), from public documentation of the NTFS 3.1
/// on-disk format.

#include "ntfs_records.hpp"
#include "volume_editor.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::detail {

/// An NTFS volume that can be changed. $MFT, $Bitmap, the bitmap of $MFT and the up-case table are in memory. A
/// change of a folder writes its whole $I30 index again (the B+ tree from the sorted entries); only the INDX blocks
/// that changed go to the drive. The first change fills $LogFile with FFh, as ntfs-3g does, so that Windows starts
/// a new log. The editor refuses a volume that is dirty or that Windows did not close (hibernation, Fast Startup).
class NtfsEditor final : public VolumeEditor {
public:
    /// Reads the boot sector, $MFT, $Bitmap, the bitmap of $MFT and $UpCase of the volume of bytes at a byte offset.
    /// It fails with parse for a volume that is not NTFS and with unsupported for a volume that is not clean, an
    /// index block size other than 4096 bytes, a cluster size of more than 4096 bytes or more than 2^32 clusters.
    [[nodiscard]] static Result<std::unique_ptr<NtfsEditor>> open(RawDrive& drive, u64 offset, u64 bytes);
    /// Tells if the NTFS volume is clean: no dirty flag in $Volume and an empty or closed $LogFile. It fails with the
    /// errors of a damaged volume.
    [[nodiscard]] static Result<bool> clean(RawDrive& drive, u64 offset, u64 bytes);

    /// Gives "NTFS".
    [[nodiscard]] std::string file_system() const override { return "NTFS"; }
    /// Gives the free clusters of $Bitmap times the cluster size.
    [[nodiscard]] u64 free_bytes() const override;

    /// Takes clusters (or keeps a small file in its record), writes the data, then the record and the index entry.
    [[nodiscard]] Result<void> add_file(std::string_view path, u64 size, const FileDataReader& read,
                                        const AddFileOptions& options = {}) override;
    using VolumeWriter::add_file;
    /// Makes each missing folder of the path (or only the last one) with an empty $I30 index.
    [[nodiscard]] Result<void> make_folder(std::string_view path, const DateTime& modified = {},
                                           bool parents = false) override;
    /// Deletes the files and folders inside a folder first, then the record and its clusters, then the entry.
    [[nodiscard]] Result<void> remove(std::string_view path) override;
    /// Gives the record one new $FILE_NAME with the old dates and sizes, and changes the entry of the folder.
    [[nodiscard]] Result<void> rename(std::string_view path, std::string_view new_name) override;
    /// Writes $Bitmap, the bitmap of $MFT and the changed records (and $MFTMirr), then flushes the drive.
    [[nodiscard]] Result<void> flush() override;

private:
    /// One entry of a folder index.
    struct Name {
        std::vector<u8> entry;  ///< The entry header and the $FILE_NAME key, without the sub-node VCN.
        u64 record{0};          ///< The record of the file or the folder.
        std::u16string name;    ///< The name.
        std::u16string key;     ///< The name in upper case, from the up-case table of the volume.
        u8 space{0};            ///< The name space: 0 POSIX, 1 Win32, 2 DOS, 3 Win32 and DOS.
        bool folder{false};     ///< The entry is a folder.
    };
    /// A non-resident stream: its runs and its sizes.
    struct Stream {
        std::vector<NtfsRun> runs;  ///< The runs, from VCN 0.
        u64 size{0};                ///< The data size.
        u64 allocated{0};           ///< The allocated bytes.
    };

    /// Keeps the drive, the place of the volume and its geometry.
    NtfsEditor(RawDrive& drive, u64 offset, const NtfsGeometry& geometry) noexcept
        : VolumeEditor(drive, offset), mft_(drive, offset, geometry), g_(geometry) {}

    /// Gives the byte offset of a cluster.
    [[nodiscard]] u64 cluster_offset(u32 cluster) const noexcept override;
    /// Refuses a dirty volume and a $LogFile that is not clean.
    [[nodiscard]] Result<void> check_clean();
    /// Reads the boot sector and $MFT, and checks the system records, without the check of the log.
    [[nodiscard]] static Result<std::unique_ptr<NtfsEditor>> load(RawDrive& drive, u64 offset, u64 bytes);
    /// Reads the non-resident unnamed $DATA stream of a system record.
    [[nodiscard]] Result<Stream> system_stream(u64 record, u32 type);
    /// Gives the sequence number of a record.
    [[nodiscard]] u16 sequence(u64 record) noexcept;
    /// Gives the file reference of a record: its number and its sequence number.
    [[nodiscard]] u64 reference_of(u64 record) noexcept;

    /// Tells if $Bitmap marks a cluster as used.
    [[nodiscard]] bool used(u64 cluster) const noexcept;
    /// Sets the bit of a cluster in $Bitmap and counts the free clusters.
    void set_used(u64 cluster, bool on);
    /// Takes count free clusters in as few runs as it can (one run when there is one). It fails with io.
    [[nodiscard]] Result<std::vector<NtfsRun>> allocate(u64 count, u64 vcn = 0);
    /// Frees the clusters of runs (sparse runs have none).
    void release(const std::vector<NtfsRun>& runs);
    /// Tells if the bitmap of $MFT marks a record as used.
    [[nodiscard]] bool record_used(u64 record) const noexcept;
    /// Sets the bit of a record in the bitmap of $MFT.
    void set_record_used(u64 record, bool on);
    /// Finds a free record (from record 27), and makes $MFT larger when it has none.
    [[nodiscard]] Result<u64> new_record();
    /// Adds 64 empty records to $MFT and makes its bitmap large enough.
    [[nodiscard]] Result<void> grow_mft();

    /// Reads the entries of a folder: the $INDEX_ROOT and each INDX block in use, sorted as NTFS sorts them.
    [[nodiscard]] Result<const std::vector<Name>*> names(u64 folder) const;
    /// Finds the folder of a path and the last name. It fails with not_found when a folder is missing.
    [[nodiscard]] Result<std::pair<u64, std::string>> parent_of(std::string_view path) const;
    /// Finds an entry by name in a folder. It fails with not_found.
    [[nodiscard]] Result<Name> lookup(u64 folder, std::string_view name) const;
    /// Gives the UTF-16 units of a name in upper case.
    [[nodiscard]] std::u16string upcase(std::u16string_view name) const;
    /// Gives the DOS name ("LONGNA~1.TXT") of a long name that no entry of the folder has, as Windows makes it, or an
    /// empty name when the long name is a valid 8.3 name (one name in the Win32 and DOS name space keeps it).
    [[nodiscard]] std::u16string dos_name_for(const std::vector<Name>& entries, std::u16string_view name) const;
    /// Makes the entry of a name from its record and its $FILE_NAME value.
    [[nodiscard]] Name make_name(u64 record, std::span<const u8> file_name) const;
    /// Writes the $I30 index of a folder again from its sorted entries: the $INDEX_ROOT, and when the entries do
    /// not fit in the record, INDX blocks in $INDEX_ALLOCATION with their $BITMAP.
    [[nodiscard]] Result<void> write_index(u64 folder, std::vector<Name> list);
    /// Makes a new record of a file or a folder, with its $FILE_NAME in the folder, and adds its entry.
    [[nodiscard]] Result<void> add_record(u64 folder, const std::u16string& name, bool is_folder,
                                          const DateTime& modified, const std::vector<NtfsRun>& runs, u64 size,
                                          std::span<const u8> resident_data);
    /// Frees a record: the clusters of its non-resident attributes and its extension records.
    [[nodiscard]] Result<void> free_record(u64 record);
    /// Deletes a path without the flush at the end.
    [[nodiscard]] Result<void> remove_now(std::string_view path);
    /// Forgets the INDX blocks that the editor wrote for a folder (its record or its blocks are free now).
    void forget_blocks(u64 folder);
    /// Fills $LogFile with FFh before the first change.
    [[nodiscard]] Result<void> begin_change();

    NtfsMft mft_;
    NtfsGeometry g_;
    Stream bitmap_stream_;            ///< The $DATA stream of $Bitmap.
    std::vector<u8> bitmap_;          ///< The bits of the clusters.
    DirtySectors bitmap_dirty_;       ///< The changed sectors of bitmap_.
    u64 free_{0};                     ///< The free clusters.
    u64 next_{0};                     ///< The cluster after the last allocation.
    std::optional<Stream> mft_bits_;  ///< The non-resident $BITMAP of $MFT, or none when it is resident.
    std::vector<u8> record_bits_;     ///< The bits of the records.
    bool record_bits_dirty_{false};
    std::vector<NtfsRun> mirror_runs_;  ///< The runs of $MFTMirr.
    std::vector<u16> upcase_;           ///< The up-case table of the volume.
    bool log_reset_{false};
    mutable FolderListings<Name> listings_;
    std::map<std::pair<u64, u64>, std::vector<u8>> written_blocks_;  ///< The last INDX block bytes, by folder and VCN.
};

}  // namespace dc::fs::detail
