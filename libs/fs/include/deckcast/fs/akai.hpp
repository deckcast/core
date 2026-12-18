// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of the floppy disks of the Akai S900, S950, S1000, S1100, S2000, S2800, S3000 and S3200 samplers (roadmap
/// of Dub, milestone 5, step 9). The layout comes from a black-box study of the public Akai factory library disks on
/// the Internet Archive (the S900 SL500, S950 SL5000 and S1000 SL1000 libraries, and S3000 factory disks), and from the
/// public prose note that the S1000 uses its own character code for names. No program source was read.
///
/// The layout:
/// - The disk has blocks of 1024 bytes: 800 on a double density floppy, 1600 on a high density floppy.
/// - The directory is at byte 0: 64 entries of 24 bytes. An entry has the name (bytes 0 to 11), the file type (byte
///   16), the size in bytes (bytes 17 to 19, least significant byte first) and the first block (bytes 20 and 21). An
///   entry with type 0 is empty.
/// - The file allocation table is at byte 600h: one 16-bit value (least significant byte first) for each block, the
///   next block of the file. On an S900 disk 8000h ends a file. On an S1000 disk C000h ends a file and 4000h marks a
///   block of the system.
/// - An S900 name is 10 ASCII characters and an S900 type is an ASCII capital ("S" sample, "P" program, "O" overall
///   settings, "D" drum settings). An S1000 name is 12 characters in the Akai code (0 to 9 are the digits, 10 is a
///   space, 11 to 36 are A to Z, then "#", "+", "-" and ".") and an S1000 type is a lowercase letter ("s" sample, "p"
///   program, "d" drum settings, "x" effects, "q" cue list, "t" take list, "m" multi).
/// - An S3000 disk marks 17 system blocks (4000h) in the FAT, not 5. Its directory is at byte 1400h, after the FAT,
///   with 512 entries. Its names are in the Akai code, and its file types are the S1000 types, often with bit 7 set
///   (F3h is a sample, F0h a program, EDh a multi).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/volume.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The bytes of one block of an Akai floppy.
inline constexpr u32 kAkaiBlockBytes = 1024;

/// The sampler family of an Akai disk.
enum class AkaiFamily {
    s900,   ///< S900 and S950.
    s1000,  ///< S1000 and S1100.
    s3000,  ///< S2000, S2800, S3000 and S3200 (the layout with 17 system blocks).
};

/// The facts of an Akai disk.
struct AkaiInfo {
    AkaiFamily family{AkaiFamily::s900};  ///< The sampler family.
    u32 blocks{0};                        ///< The 1024-byte blocks of the disk.
};

/// Gives the text of an S1000 name in the Akai character code, without the spaces at the end. A code outside the
/// table gives "_".
[[nodiscard]] std::string akai_name(std::span<const u8> code);

/// An open Akai floppy. All files are in the root folder. The source must live longer than the volume.
class AkaiVolume final : public Volume {
public:
    /// Gives the facts of the disk.
    [[nodiscard]] const AkaiInfo& info() const noexcept { return info_; }
    /// Lists the root folder in the order of the directory.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Gives the file type byte of an entry (for example 'S' or 's' for a sample, or F3h for an S3000 sample).
    [[nodiscard]] Result<u8> file_type(const Entry& entry) const;

protected:
    /// Compares a name in a path with the name of an entry: case is not significant.
    [[nodiscard]] bool names_match(std::string_view entry_name, std::string_view path_part) const override;

private:
    /// Lets open_akai fill the volume.
    friend Result<AkaiVolume> open_akai(BlockSource& source);

    /// Keeps the source.
    explicit AkaiVolume(BlockSource& source) noexcept : source_(&source) {}

    BlockSource* source_;       ///< The source of the disk.
    AkaiInfo info_;             ///< The facts of the disk.
    std::vector<Entry> files_;  ///< The files; Entry::id is the index + 1.
    std::vector<u8> types_;     ///< The file type of each file.
};

/// Tells if a source holds an Akai floppy: a size of 800 or 1600 blocks of 1024 bytes, a directory with at least one
/// file of a known type, and a FAT whose first entries mark the system blocks of S900, S1000 or S3000.
[[nodiscard]] bool has_akai(BlockSource& source);

/// Opens the Akai floppy of a source. It fails with parse for a source without an Akai disk. A file whose chain leaves
/// the disk or ends before its size is left out.
[[nodiscard]] Result<AkaiVolume> open_akai(BlockSource& source);

}  // namespace dc::fs
