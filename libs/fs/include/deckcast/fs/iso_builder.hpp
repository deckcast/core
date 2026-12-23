// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A builder for ISO 9660 volumes with the Joliet extension, and for UDF volumes (revisions 1.02 to
/// 2.60) alone or as a bridge with ISO 9660. It writes a data disc, an ISO file or one session of a
/// multisession disc through a BlockSink. It keeps the date of each file and
/// folder, and writes each field of the VolumeHeader. Files of 4 GiB and more get more than one
/// extent at level 3. A bootable disc gets an El Torito boot catalog with BIOS and UEFI entries.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume_header.hpp>

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// Reads bytes of a file from a byte offset into out. The builder calls it from offset 0 to the end
/// of the file, in order, and asks for exactly out.size() bytes each time.
using FileReader = std::function<Result<void>(u64 offset, std::span<u8> out)>;

/// Gives a FileReader for a file on disk. The file is opened at the first read.
[[nodiscard]] FileReader file_reader(const std::filesystem::path& file);

/// Gives a FileReader for bytes in memory. The reader keeps the bytes.
[[nodiscard]] FileReader bytes_reader(std::vector<u8> bytes);

/// The UDF revisions that the builder writes. The value is the revision as BCD.
enum class UdfRevision : u16 {
    none = 0,        ///< No UDF volume.
    r1_02 = 0x0102,  ///< UDF 1.02: the revision that most players and old systems read.
    r1_50 = 0x0150,  ///< UDF 1.50.
    r2_00 = 0x0200,  ///< UDF 2.00: descriptor version 3 ("NSR03").
    r2_01 = 0x0201,  ///< UDF 2.01.
    r2_50 = 0x0250,  ///< UDF 2.50: the file entries and the folders are in a metadata partition with a mirror.
    r2_60 = 0x0260,  ///< UDF 2.60: as 2.50.
};

/// The platform of a boot entry (El Torito platform ID).
enum class BootPlatform : u8 {
    x86 = 0x00,       ///< A PC with a BIOS.
    power_pc = 0x01,  ///< PowerPC.
    mac = 0x02,       ///< Mac.
    efi = 0xEF,       ///< A computer with UEFI firmware.
};

/// The emulation of a boot entry (El Torito boot media type).
enum class BootEmulation : u8 {
    none = 0,         ///< No emulation: the firmware loads the image into memory and runs it.
    floppy_1_2 = 1,   ///< A 1.2 MB floppy disk image (1,228,800 bytes).
    floppy_1_44 = 2,  ///< A 1.44 MB floppy disk image (1,474,560 bytes).
    floppy_2_88 = 3,  ///< A 2.88 MB floppy disk image (2,949,120 bytes).
    hard_disk = 4,    ///< A hard disk image with a master boot record and one partition.
};

/// One boot image of a bootable disc (El Torito). The image is on the disc, but not in the folders.
struct BootEntry {
    BootPlatform platform{BootPlatform::x86};      ///< The platform.
    BootEmulation emulation{BootEmulation::none};  ///< The emulation.
    u16 load_segment{0};                           ///< The memory segment of the load. 0 is the default, 0x07C0.
    u16 sectors{0};          ///< The number of 512-byte sectors that the firmware loads, with no emulation. 0 gives 4
                             ///< for x86 and the whole image (at most 65535 sectors) for the other platforms.
    std::string id;          ///< The ID string of the platform: the developer, up to 24 characters for the first
                             ///< entry and 28 for a section.
    u64 size{0};             ///< The size of the image in bytes.
    FileReader read;         ///< The data of the image.
    bool info_table{false};  ///< Write the boot information table into bytes 8 to 63 of the image (no emulation
                             ///< only), as ISOLINUX needs.
};

/// Options for IsoBuilder::build.
struct IsoBuildOptions {
    VolumeHeader header;   ///< The identifiers and the dates of the volume.
    s32 level{3};          ///< The ISO 9660 interchange level: 1 (8.3 names), 2 (31 characters) or 3 (as 2, and
                           ///< files in more than one extent).
    bool joliet{true};     ///< Also write a Joliet tree with the full Unicode names, up to 64 characters.
    u64 session_start{0};  ///< The first block of the session on the disc. The extents are absolute.
    u64 max_extent_bytes{0xFFFFF800};  ///< The largest extent. A multiple of 2048. The tests use small values.
    u64 path_table_blocks{1};          ///< The least number of blocks for each path table. The Photo CD writer uses 2,
                                       ///< as the Photo CD sample discs do.
    UdfRevision udf{UdfRevision::none};  ///< Also write a UDF volume of this revision over the same file data. The
                                         ///< UDF volume needs the first 257 blocks of the session.
    std::vector<BootEntry> boot;  ///< The boot entries, at most 8: the first is the default entry. Needs ISO 9660.
    /// Write a hybrid partition table into the first 512 bytes, so that the image also boots from a USB drive. The
    /// first UEFI boot entry becomes an EFI system partition (type 0xEF). Needs a UEFI entry, or hybrid_code.
    bool hybrid{false};
    /// The BIOS boot code of a hybrid image, such as the isohdpfx.bin file of SYSLINUX: its first 432 bytes go into
    /// the master boot record, with the 512-byte sector of the BIOS boot image at byte 432. Partition 1 is then an
    /// active partition of type 0x17 over the whole image. Needs a BIOS (x86) boot entry. Empty: UEFI only.
    std::vector<u8> hybrid_code;
    bool iso9660{true};    ///< Write the ISO 9660 volume (and Joliet). False writes a UDF volume alone; udf must
                           ///< then name a revision.
    u64 data_align{1};     ///< The first block of the file data is a multiple of this number of blocks (from the
                           ///< disc start). DVD-Video discs use 16, the size of an ECC block.
    u64 data_padding{0};   ///< Empty blocks after the alignment, before the first file data. The DVD-Video image uses
                           ///< them to put a layer break on the start of an ECC block.
    bool xa{false};        ///< Write a CD-ROM XA volume: "CD-XA001" in the primary volume descriptor, and the 14-byte
                           ///< XA system use field in each directory record (a Mode 2 Form 1 file, read and execute for
                           ///< all). Photo CD and CD-i Bridge discs need it.
    u64 volume_blocks{0};  ///< The least size of the volume in blocks. The builder writes nothing in the added blocks.
};

/// A file whose data the caller writes, at a block that the caller chooses. Video CD discs need it: their tables have
/// fixed places, and their MPEG files are in Form 2 sectors and in other tracks.
struct IsoPlacedFile {
    u64 block{0};       ///< The first block on the disc.
    u64 size{0};        ///< The size in the directory record.
    bool form2{false};  ///< The XA attributes of a Mode 2 Form 2 file, on an XA volume.
    u8 xa_file{0};      ///< The XA file number, on an XA volume.
};

/// The first block of a file on the disc.
struct IsoFileBlock {
    std::string path;  ///< The path of the file, as add_file got it, with a "/" at the start.
    u64 block{0};      ///< The first block of the file data on the disc (session start included). 0 for an
                       ///< empty file.
};

/// The result of a build.
struct IsoBuildResult {
    u64 blocks{0};                 ///< The number of blocks that the build wrote, from the session start.
    u64 files{0};                  ///< The number of files.
    u64 folders{0};                ///< The number of folders, without the root.
    std::vector<u64> record_ends;  ///< The blocks (from the session start), in order, that end a record: the last
                                   ///< block of each file and folder, and the volume descriptor set terminator. A
                                   ///< Mode 2 disc marks these sectors (XA submode bits "end of record" and "end of
                                   ///< file").
    std::vector<IsoFileBlock> file_blocks;  ///< The first block of each file, in the order of add_file.
};

/// Collects files and folders, then writes them as one ISO 9660 volume.
class IsoBuilder {
public:
    /// Makes a builder with an empty root folder.
    IsoBuilder();

    /// Adds a folder from a path such as "/PHOTOS/2026". The parent folders are added when they are
    /// not there, with the same date. A second add of a folder changes its date and its hidden flag.
    Result<void> add_folder(std::string_view path, const DateTime& modified, bool hidden = false);

    /// Adds a file from a path such as "/PHOTOS/IMG_0412.JPG", with its size, its date and a reader
    /// for its data. The parent folders are added when they are not there.
    Result<void> add_file(std::string_view path, u64 size, const DateTime& modified, FileReader read,
                          bool hidden = false);

    /// Adds a file of an earlier session, for a multisession disc. The extents give the blocks of the data on the
    /// disc, and the sum of their lengths must be the size. The builder writes no data for the file: the new
    /// directories point to the old blocks. Each extent must end before options.session_start. A volume with such a
    /// file cannot have UDF.
    Result<void> add_existing_file(std::string_view path, u64 size, const DateTime& modified,
                                   std::vector<Extent> extents, bool hidden = false);

    /// Adds a file whose data the caller writes. The builder writes only its directory record. The file must be after
    /// the folders and the data of the other files; it can be after the end of the volume. A volume with such a file
    /// cannot have UDF.
    Result<void> add_placed_file(std::string_view path, const DateTime& modified, const IsoPlacedFile& placed);

    /// Writes the volume to the sink, from block 0 of the sink. Block 0 of the sink is block
    /// options.session_start of the disc.
    [[nodiscard]] Result<IsoBuildResult> build(BlockSink& sink, const IsoBuildOptions& options);

    /// Places the volume as build does, but writes and reads nothing. Use it to find the blocks of the
    /// files before the build, for a file that holds the blocks of other files.
    [[nodiscard]] Result<IsoBuildResult> plan(const IsoBuildOptions& options);

    /// Gives the ISO 9660 name of a file or a folder name at a level, without the version and
    /// without a fix for names that are the same. Exposed for the tests.
    [[nodiscard]] static std::string iso_name(std::string_view name, bool folder, s32 level);

private:
    /// One file or folder of the tree.
    struct Node {
        std::string name;              ///< The name in UTF-8.
        bool folder{false};            ///< True for a folder.
        bool hidden{false};            ///< The hidden flag.
        DateTime modified;             ///< The date of the entry.
        u64 size{0};                   ///< The size of a file in bytes.
        FileReader read;               ///< The data of a file.
        std::vector<Extent> existing;  ///< The blocks of a file of an earlier session. Not empty: no data is written.
        bool placed{false};            ///< The caller writes the data at existing[0].
        bool form2{false};             ///< The XA attributes of a Form 2 file.
        u8 xa_file{0};                 ///< The XA file number.
        usize parent{0};               ///< The index of the parent folder.
        std::vector<usize> children;   ///< The indexes of the entries of a folder.
    };

    /// Adds a file node to its folder. It fails with conflict when the folder has the name already.
    Result<void> add_node(std::string_view path, Node file);

    /// Finds or adds the folders of a path and gives the index of the last folder and the last name.
    Result<std::pair<usize, std::string>> parent_of(std::string_view path, const DateTime& modified);

    /// Places the volume, and writes it to the sink when the sink is not null.
    Result<IsoBuildResult> run(BlockSink* sink, const IsoBuildOptions& options);

    std::vector<Node> nodes_;
};

}  // namespace dc::fs
