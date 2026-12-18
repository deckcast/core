// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of the disks of the Ensoniq EPS, EPS-16 Plus, ASR-10, ASR-88, VFX-SD and SD-1 (roadmap of Dub,
/// milestone 5, step 9). The layout comes from the public description "Ensoniq Floppy Diskette Formats" by Gary
/// Giebler: 512-byte blocks (a double density floppy has 1600, a high density ASR floppy 3200), the device ID block
/// (block 1, with the geometry and the EPS-16 Plus label), the operating system block (block 2, which ends in "OS"),
/// the main directory (blocks 3 and 4), and the file allocation blocks from block 5 (170 entries of 3 bytes in each,
/// most significant byte first). A directory has 39 entries of 26 bytes. The reader gives the same Entry values as
/// the ISO 9660 reader, so that the image browser can use it. It reads the files as they are (the instrument, bank,
/// sequence and song files of the keyboard). It reads a raw image of the blocks, and a GKH image (the "Goh King Hock"
/// format: a short tagged header, then the raw blocks) through open_gkh_source(). The Giebler EDE, EDA and EDT images
/// are not read yet.
///
/// The GKH header comes from a black-box study of public GKH images (with the same disks as raw images to compare)
/// and from the public prose note "a short header, followed by the exact contents": the 5 bytes "TDDFI", a version
/// byte, the number of tags (byte 6), then the tags of 10 bytes each from byte 8. The tag with the ID 0Bh holds the
/// byte offset of the blocks (32 bits, least significant byte first) at its byte 6. The blocks run to the end of the
/// file.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The keyboard family of an Ensoniq disk, from the operating system block.
enum class EnsoniqFamily {
    eps,  ///< EPS, EPS-16 Plus, ASR-10 and ASR-88.
    vfx,  ///< VFX-SD and SD-1.
};

/// The facts of an Ensoniq disk.
struct EnsoniqInfo {
    EnsoniqFamily family{EnsoniqFamily::eps};  ///< The keyboard family.
    std::string label;                         ///< The disk label of the EPS-16 Plus and ASR, or empty.
    u32 blocks{0};                             ///< The 512-byte blocks of the disk.
    u32 free_blocks{0};                        ///< The free blocks, from the operating system block.
    u16 sectors{0};                            ///< The sectors in each track.
    u16 heads{0};                              ///< The heads.
    u16 cylinders{0};                          ///< The cylinders (tracks on each side).
    bool has_os{false};                        ///< The disk has an operating system file.
};

/// The Ensoniq facts of a file.
struct EnsoniqFile {
    u8 type{0};          ///< The file type of the directory, for example 3 for an EPS instrument.
    u8 type_info{0};     ///< The type-dependent byte (the bank of a VFX-SD program file).
    u8 number{0};        ///< The file number of the VFX-SD, or the multi-file index of the EPS-16 Plus.
    u32 first_block{0};  ///< The first block of the file.
    u16 blocks{0};       ///< The size of the file in blocks.
    u16 contiguous{0};   ///< The blocks that follow each other from the first block.
};

/// Gives the name of an Ensoniq file type, for example "EPS instrument" or "EPS-16 Plus bank".
[[nodiscard]] const char* ensoniq_type_name(u8 type) noexcept;

/// An open Ensoniq disk. The source must live longer than the volume.
class EnsoniqVolume final : public Volume {
public:
    /// Gives the facts of the disk.
    [[nodiscard]] const EnsoniqInfo& info() const noexcept { return info_; }
    /// Lists a folder: folders first, then files, each by name.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Gives the Ensoniq facts of an entry.
    [[nodiscard]] Result<EnsoniqFile> file_info(const Entry& entry) const;

protected:
    /// Compares a name in a path with the name of an entry: case is not significant.
    [[nodiscard]] bool names_match(std::string_view entry_name, std::string_view path_part) const override;
    /// Gives the depth limit of the read limits.
    [[nodiscard]] int max_depth() const noexcept override;

private:
    /// Lets open_ensoniq fill the volume.
    friend Result<EnsoniqVolume> open_ensoniq(BlockSource& source, const ReadLimits& limits);

    /// One directory entry that the volume has read.
    struct Record {
        Entry entry;       ///< The entry, with the extents of its data (byte offsets).
        EnsoniqFile file;  ///< The Ensoniq facts.
    };

    /// Keeps the source and the limits.
    EnsoniqVolume(BlockSource& source, ReadLimits limits) noexcept : source_(&source), limits_(limits) {}

    /// Gives the FAT entry of a block: 0 free, 1 end of file, 2 bad, else the next block.
    [[nodiscard]] Result<u32> fat_entry(u32 block);
    /// Gives the blocks of a file from its first block, contiguous blocks and size, through the FAT.
    [[nodiscard]] Result<std::vector<Extent>> chain(u32 first, u32 contiguous, u32 blocks);
    /// Reads the directory in the blocks of a folder and adds its records with the parent ID, then the records of its
    /// folders. The parent pointer (type 8) is left out.
    [[nodiscard]] Result<void> read_directory(const std::vector<Extent>& blocks, u64 parent, int depth);
    /// Gives the record of an entry (Entry::id is the index in records_ plus 1; the root has 0).
    [[nodiscard]] Result<const Record*> record_of(const Entry& entry) const;

    BlockSource* source_;
    ReadLimits limits_;
    EnsoniqInfo info_;
    std::vector<Record> records_;         // Each file and folder of the disk, by Entry::id - 1.
    std::multimap<u64, usize> children_;  // The ID of a folder (0 for the root) to the index in records_.
    std::vector<u8> fat_cache_;           // The file allocation block in fat_block_.
    u32 fat_block_{0};                    // The block in fat_cache_, or 0 for none.
};

/// Tells if a source holds an Ensoniq disk: the device ID block ends its first pattern with "ID", and the operating
/// system block ends its first pattern with "OS".
[[nodiscard]] bool has_ensoniq(BlockSource& source);

/// Gives the byte offset of the blocks in a GKH image (see the file comment). It fails with parse when the bytes do not
/// start with a GKH header, or when the offset is not inside the bytes.
[[nodiscard]] Result<usize> gkh_data_offset(std::span<const u8> file);

/// Tells if a file starts with a GKH header.
[[nodiscard]] bool is_gkh_file(const std::filesystem::path& file);

/// Reads a GKH image file and gives its blocks as a source of 512-byte blocks, for open_ensoniq(). It fails with
/// not_found when the file cannot be read and with parse for a bad header.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_gkh_source(const std::filesystem::path& file);

/// Opens the Ensoniq disk of a source. It reads the device ID block, the operating system block and all
/// directories. It fails with parse for a source without an Ensoniq disk.
[[nodiscard]] Result<EnsoniqVolume> open_ensoniq(BlockSource& source, const ReadLimits& limits = {});

}  // namespace dc::fs
