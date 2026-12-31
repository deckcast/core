// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader and a maker of the floppy disks of the Akai S900, S950, S1000, S1100, S2000, S2800, S3000 and S3200
/// samplers (roadmap of Dub, milestone 5, step 9). The layout comes from a black-box study of the public Akai factory
/// library disks on the Internet Archive (the S900 SL500, S950 SL5000 and S1000 SL1000 libraries, and S3000 factory
/// disks), and from the public prose note that the S1000 uses its own character code for names. No program source was
/// read.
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
/// - The FAT of an S1000 disk marks 4 system blocks (4000h) on a double density floppy and 5 on a high density floppy.
/// - An S3000 disk marks 17 system blocks (4000h) in the FAT. Its directory is at byte 1400h, after the FAT,
///   with 512 entries. Its names are in the Akai code, and its file types are the S1000 types, often with bit 7 set
///   (F3h is a sample, F0h a program, EDh a multi).
/// - An S1000 or S3000 disk has its label after the FAT: 12 characters in the Akai code, then the version of the
/// system.
///   Bytes 22 and 23 of a directory entry hold the same version.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/record_volume.hpp>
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
class AkaiVolume final : public RecordVolume<u8> {
public:
    /// Gives the facts of the disk.
    [[nodiscard]] const AkaiInfo& info() const noexcept { return info_; }
    /// Lists the root folder in the order of the directory.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Gives the file type byte of an entry (for example 'S' or 's' for a sample, or F3h for an S3000 sample): the
    /// facts of an Akai record.
    [[nodiscard]] Result<u8> file_type(const Entry& entry) const { return file_info(entry); }

private:
    /// Lets open_akai fill the volume.
    friend Result<AkaiVolume> open_akai(BlockSource& source);

    /// Keeps the source.
    explicit AkaiVolume(BlockSource& source) noexcept : RecordVolume(source) {}

    AkaiInfo info_;  ///< The facts of the disk.
};

/// Tells if a source holds an Akai floppy: a size of 800 or 1600 blocks of 1024 bytes, a directory with at least one
/// file of a known type, and a FAT whose first entries mark the system blocks of S900, S1000 or S3000.
[[nodiscard]] bool has_akai(BlockSource& source);

/// Opens the Akai floppy of a source. It fails with parse for a source without an Akai disk. A file whose chain leaves
/// the disk or ends before its size is left out.
[[nodiscard]] Result<AkaiVolume> open_akai(BlockSource& source);

/// The file types of a sample.
inline constexpr u8 kAkaiS900Sample = 'S';
inline constexpr u8 kAkaiS1000Sample = 's';
inline constexpr u8 kAkaiS3000Sample = 0xF3;

/// A file to put on a new Akai image.
struct AkaiNewFile {
    std::string name;  ///< The name. Letters become capitals, and a character that the sampler does not have becomes
                       ///< a space. It has at most 10 characters for S900 and 12 for the others.
    u8 type{0};        ///< The file type (kAkaiS900Sample and others).
    std::vector<u8> data;  ///< The bytes of the file.
};

/// Makes the image of an Akai floppy with the files, one after the other, and a label ("NOT NAMED" when label is empty;
/// an S900 disk has no label). The disk has no system. It fails with
/// invalid_argument for a type that the family does not have, two files with the same name and type, a file without
/// data, more than 64 files (512 for S3000), or files that do not fit.
[[nodiscard]] Result<std::vector<u8>> make_akai_image(AkaiFamily family, bool high_density,
                                                      std::span<const AkaiNewFile> files, std::string_view label = {});

}  // namespace dc::fs
