// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD-i (Green Book) discs: Mode 2 sectors with their EDC and ECC, a reader for the disc label,
/// the path table and the folders, and a builder that writes a CD-i track as raw 2352-byte
/// sectors (a BIN file).
///
/// The code is written from the clean-room description `dub/clean-room/cdi-format.md` (see
/// docs/specs/cdi.md), not from the code of other programs.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/volume_header.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The size of a raw CD-i sector in a BIN file.
inline constexpr u32 kCdiRawSector = 2352;
/// The user data of a Form 1 sector.
inline constexpr u32 kCdiForm1Bytes = 2048;
/// The user data of a Form 2 sector.
inline constexpr u32 kCdiForm2Bytes = 2324;
/// The block of the first disc label record.
inline constexpr u32 kCdiLabelBlock = 16;
/// The smallest number of message sectors after the disc label.
inline constexpr u32 kCdiMessageSectors = 2250;
/// The longest file name.
inline constexpr usize kCdiMaxName = 28;

/// The bits of the submode byte of a sector subheader.
namespace cdi_submode {
inline constexpr u8 eor = 0x01;       ///< The last sector of a record.
inline constexpr u8 video = 0x02;     ///< Video data.
inline constexpr u8 audio = 0x04;     ///< ADPCM audio. Form 2 only.
inline constexpr u8 data = 0x08;      ///< Program-related data. Form 1 only.
inline constexpr u8 trigger = 0x10;   ///< The sector causes an interrupt in the player.
inline constexpr u8 form2 = 0x20;     ///< Form 2 (2324 data bytes, no ECC).
inline constexpr u8 realtime = 0x40;  ///< A real-time sector.
inline constexpr u8 eof = 0x80;       ///< The last sector of a file.
}  // namespace cdi_submode

/// The attribute bits of a file or folder.
namespace cdi_attr {
inline constexpr u16 read_all = 0x0111;   ///< Read for the owner, the group and all users.
inline constexpr u16 exec_all = 0x0444;   ///< Execute for the owner, the group and all users.
inline constexpr u16 cdda = 0x4000;       ///< The file is a CD-DA track.
inline constexpr u16 directory = 0x8000;  ///< The entry is a folder.
}  // namespace cdi_attr

/// The 4 bytes of a sector subheader. The sector stores them two times.
struct CdiSubheader {
    u8 file{0};     ///< The file number, 0 to 255.
    u8 channel{0};  ///< The channel number, 0 to 31.
    u8 submode{0};  ///< The submode bits (cdi_submode).
    u8 coding{0};   ///< The coding information: audio, video or 0 for data.

    /// Tells if the sector is Form 2.
    [[nodiscard]] bool form2() const noexcept { return (submode & cdi_submode::form2) != 0; }
    /// Gives the number of user data bytes: 2048 or 2324.
    [[nodiscard]] u32 data_bytes() const noexcept { return form2() ? kCdiForm2Bytes : kCdiForm1Bytes; }
    /// Compares all fields.
    friend bool operator==(const CdiSubheader&, const CdiSubheader&) = default;
};

/// The subheader of a message sector.
inline constexpr CdiSubheader kCdiMessage{0, 0, cdi_submode::form2, 0};

/// Gives the 32-bit EDC of bytes: the CRC of the CD-ROM and CD-i sectors.
[[nodiscard]] u32 cdi_edc(std::span<const u8> bytes) noexcept;

/// Writes a complete raw sector for block lbn: sync, header, subheader, the data (zero padded),
/// the EDC, and the P and Q parity for Form 1. data.size() must not be larger than
/// sub.data_bytes().
void cdi_encode_sector(u32 lbn, const CdiSubheader& sub, std::span<const u8> data,
                       std::span<u8, kCdiRawSector> out) noexcept;

/// Computes the P and Q parity of a Form 1 sector into bytes 2076 to 2351. The header counts as zero.
void cdi_fill_ecc(std::span<u8, kCdiRawSector> sector) noexcept;

/// The result of a check of one raw sector.
enum class CdiSectorState : u8 {
    ok,             ///< The sector is good.
    bad_sync,       ///< The sync pattern is wrong.
    bad_address,    ///< The header time or mode does not agree with the block number.
    bad_subheader,  ///< The two copies of the subheader are different.
    bad_edc,        ///< The EDC is wrong.
    bad_ecc,        ///< The EDC is right but the P or Q parity is wrong (Form 1).
};

/// Checks a raw sector of block lbn. A Form 2 sector with an EDC of zero is good.
[[nodiscard]] CdiSectorState cdi_check_sector(u32 lbn, std::span<const u8, kCdiRawSector> sector) noexcept;

/// Gives the subheader of a raw sector (the first copy).
[[nodiscard]] CdiSubheader cdi_subheader(std::span<const u8, kCdiRawSector> sector) noexcept;

/// The disc label: the first file structure volume descriptor.
struct CdiLabel {
    u8 record_type{1};               ///< 1 standard, 2 coded character set.
    std::string system;              ///< The system identifier: "CD-RTOS".
    std::string volume;              ///< The volume identifier.
    std::string album;               ///< The album identifier.
    std::string publisher;           ///< The publisher.
    std::string preparer;            ///< The data preparer.
    std::string application;         ///< The program that the player starts, for example "CMDS/cdi_app".
    std::string copyright_file;      ///< The copyright file.
    std::string abstract_file;       ///< The abstract file.
    std::string bibliographic_file;  ///< The bibliographic file.
    DateTime created;                ///< The creation date. Not set when the label holds zeros.
    DateTime modified;               ///< The modification date.
    DateTime expires;                ///< The expiration date.
    DateTime effective;              ///< The effective date.
    u32 volume_blocks{0};            ///< The usable blocks of the volume.
    u16 album_size{1};               ///< The number of discs in the album.
    u16 album_sequence{1};           ///< The number of this disc in the album, from 1.
    u32 path_table_block{0};         ///< The block of the path table.
    u32 path_table_bytes{0};         ///< The size of the path table.
    u32 label_blocks{0};             ///< The blocks of the label, with the terminator.
};

/// A file or folder of a CD-i volume.
struct CdiEntry {
    std::string name;      ///< The name, as stored (ISO 8859-1 for a standard label).
    bool folder{false};    ///< True for a folder.
    bool hidden{false};    ///< The hidden flag.
    u32 block{0};          ///< The first block.
    u32 size{0};           ///< The size in bytes. A Form 2 sector counts as 2048 bytes.
    DateTime modified;     ///< The date of the record.
    u16 attributes{0};     ///< The attribute bits (cdi_attr).
    u8 file_number{0};     ///< The subheader file number of the sectors of the file.
    u8 interleave_in{0};   ///< Interleave: sectors of the file in each group.
    u8 interleave_out{0};  ///< Interleave: other sectors in each group.
};

/// One sector of a file: its subheader and its user data (2048 or 2324 bytes).
struct CdiSector {
    u32 block{0};          ///< The block number.
    CdiSubheader sub;      ///< The subheader.
    std::vector<u8> data;  ///< The user data.
};

/// Limits for damaged volumes.
struct CdiReadLimits {
    u32 max_depth{64};                    ///< The deepest folder.
    u32 max_folder_bytes{16u << 20};      ///< The largest folder.
    u32 max_path_table_bytes{16u << 20};  ///< The largest path table.
};

/// An open CD-i volume on a source of raw 2352-byte sectors.
class CdiVolume {
public:
    /// Gives the disc label.
    [[nodiscard]] const CdiLabel& label() const noexcept { return label_; }
    /// Gives the paths of the folders, in path table order. The root is "/".
    [[nodiscard]] const std::vector<std::string>& folders() const noexcept { return folders_; }
    /// Gives the entries of a folder, without the self and parent records, in disc order.
    [[nodiscard]] Result<std::vector<CdiEntry>> list(std::string_view path);
    /// Finds an entry from a path such as "/CMDS/cdi_app". Names compare exactly.
    [[nodiscard]] Result<CdiEntry> find(std::string_view path);
    /// Visits all entries below the root, folders before their contents. The visitor returns false to stop.
    Result<void> walk(const std::function<bool(const std::string& path, const CdiEntry&)>& visit);
    /// Reads the sectors of a file: from its first block, the sectors with its file number, to the
    /// sector with EOF or to its size, whichever comes first.
    [[nodiscard]] Result<std::vector<CdiSector>> read_sectors(const CdiEntry& entry);
    /// Reads the Form 1 data of a file, cut to its size. Form 2 sectors are left out.
    [[nodiscard]] Result<std::vector<u8>> read(const CdiEntry& entry);
    /// Tells if a bad record or a loop was found and left out.
    [[nodiscard]] bool damaged() const noexcept { return damaged_; }

private:
    /// Reads the label records to the terminator, then the path table.
    friend Result<CdiVolume> open_cdi(BlockSource& source, const CdiReadLimits& limits);
    /// Keeps the source.
    CdiVolume(BlockSource& source, CdiReadLimits limits) noexcept : source_(&source), limits_(limits) {}
    /// Reads the records of the folder at block, with the self and parent records.
    Result<std::vector<CdiEntry>> read_folder(u32 block);

    BlockSource* source_;
    CdiReadLimits limits_;
    CdiLabel label_;
    std::vector<std::string> folders_;
    std::vector<u32> folder_blocks_;
    u32 root_block_{0};
    bool damaged_{false};
};

/// Tells if a source of 2352-byte sectors holds a CD-i track: block 16 is a Form 1 label record
/// with "CD-I " and the system "CD-RTOS".
[[nodiscard]] bool has_cdi(BlockSource& source);

/// Opens the CD-i volume of a source of 2352-byte sectors (block 0 = 00:02:00).
[[nodiscard]] Result<CdiVolume> open_cdi(BlockSource& source, const CdiReadLimits& limits = {});

/// The sectors of a real-time file, as the author laid them out (audio, video, data and empty
/// sectors in play order). The builder sets the file number and the EOF bit of the last sector.
struct CdiRealtimeFile {
    std::vector<CdiSubheader> subheaders;  ///< One subheader for each sector.
    std::vector<std::vector<u8>> data;     ///< The user data of each sector, at most 2048 or 2324 bytes.
};

/// Options for CdiBuilder::build.
struct CdiBuildOptions {
    VolumeHeader header;         ///< Volume, publisher, preparer, the three file names and the dates.
    std::string album;           ///< The album identifier. Empty gives the volume label.
    std::string application;     ///< The program that the player starts, for example "CMDS/cdi_app".
    u16 album_size{1};           ///< The number of discs in the album.
    u16 album_sequence{1};       ///< The number of this disc, from 1.
    u32 min_track_blocks{300};   ///< Pad the track with empty sectors to this length (4 s).
    u32 tail_message_blocks{0};  ///< Message sectors at the end, 2250 when CD-DA tracks follow.
};

/// The result of a build.
struct CdiBuildResult {
    u32 blocks{0};         ///< The sectors written.
    u32 volume_blocks{0};  ///< The usable blocks in the label.
    u32 files{0};          ///< The number of files.
    u32 folders{0};        ///< The number of folders, without the root.
};

/// Collects files and folders, then writes one CD-i track as raw 2352-byte sectors from block 0.
class CdiBuilder {
public:
    /// Makes a builder with an empty root folder.
    CdiBuilder();
    /// Adds a folder from a path such as "/CMDS". Parent folders are added when they are not there.
    Result<void> add_folder(std::string_view path, const DateTime& modified);
    /// Adds a file of Form 1 data sectors (program or application data). attributes are cdi_attr
    /// bits; programs need cdi_attr::exec_all as well as read.
    Result<void> add_file(std::string_view path, u64 size, const DateTime& modified, FileReader read,
                          u16 attributes = cdi_attr::read_all);
    /// Adds a real-time file with the sectors in the order the player reads them. file_number is
    /// 1 to 255 and must be unique among the files that are interleaved with it.
    Result<void> add_realtime_file(std::string_view path, CdiRealtimeFile sectors, u8 file_number,
                                   const DateTime& modified, u16 attributes = cdi_attr::read_all);
    /// Writes the track to a sink of 2352-byte blocks.
    [[nodiscard]] Result<CdiBuildResult> build(BlockSink& sink, const CdiBuildOptions& options);
    /// Tells if a name is a legal CD-i file name: 1 to 28 of A-Z, a-z, 0-9, '_', '.', '$', with a
    /// letter or digit.
    [[nodiscard]] static bool valid_name(std::string_view name) noexcept;

private:
    /// One file or folder of the tree.
    struct Node {
        std::string name;             ///< The name.
        bool folder{false};           ///< True for a folder.
        DateTime modified;            ///< The date.
        u16 attributes{0};            ///< The attribute bits without the directory bit.
        u64 size{0};                  ///< The size of a Form 1 file in bytes.
        FileReader read;              ///< The data of a Form 1 file.
        bool realtime{false};         ///< True for a real-time file.
        CdiRealtimeFile rt;           ///< The sectors of a real-time file.
        u8 file_number{0};            ///< The subheader file number.
        usize parent{0};              ///< The parent folder.
        std::vector<usize> children;  ///< The entries of a folder.
        u32 block{0};                 ///< The first block, set by build.
        u32 blocks{0};                ///< The number of blocks, set by build.
        u32 bytes{0};                 ///< The size in the record, set by build.
    };
    /// Finds or adds the folders of a path and gives the parent index and the last name.
    Result<std::pair<usize, std::string>> parent_of(std::string_view path, const DateTime& modified);
    std::vector<Node> nodes_;
};

}  // namespace dc::fs
