// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of HFE floppy images of the HxC Floppy Emulator, from the public document "HFE HxC Floppy Emulator file
/// format" (revision 3.1). An HFE file holds the bit cells of each track: a 512-byte header ("HXCPICFE" for HFEv1 and
/// HFEv2, "HXCHFEV3" for HFEv3), a table of track offsets and lengths, and the track data. The data of a track is in
/// blocks of 512 bytes: 256 bytes of side 0, then 256 bytes of side 1. The bits go to the floppy controller with the
/// least significant bit first. The reader decodes the sectors of ISO/IBM MFM tracks (PC, Atari ST, E-mu E4, Ensoniq
/// and Akai floppies) and FM tracks (the 8-inch floppies of the Fairlight CMI): the address marks, the sector headers,
/// the data and their CRCs. Tracks of the Amiga MFM
/// encoding give Amiga sectors (see amiga_track.hpp), numbered from 0. It gives the sectors as a flat
/// image of the disk, track by track and side by side, which the other readers of dc_fs open.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// The track encoding of an HFE file.
enum class HfeEncoding : u8 {
    isoibm_mfm = 0x00,  ///< ISO/IBM MFM (PC, Atari ST and most samplers).
    amiga_mfm = 0x01,   ///< Amiga MFM.
    isoibm_fm = 0x02,   ///< ISO/IBM FM (single density).
    emu_fm = 0x03,      ///< The FM of the E-mu Emulator I and II.
    unknown = 0xFF,     ///< Not known.
};

/// The facts of the header of an HFE file.
struct HfeInfo {
    int version{1};                                 ///< 1, 2 or 3 (HFEv1, HFEv2 or HFEv3).
    u32 tracks{0};                                  ///< The tracks (cylinders) of the file.
    u32 sides{0};                                   ///< The sides.
    HfeEncoding encoding{HfeEncoding::isoibm_mfm};  ///< The track encoding.
    u32 bitrate_kbps{0};                            ///< The bit rate in kbit/s, for example 250 or 500.
    u32 rpm{0};                                     ///< The rotation speed, or 0.
    u8 interface_mode{0};                           ///< The floppy interface mode of the header.
};

/// One sector that the reader decoded from a track.
struct HfeSector {
    u32 cylinder{0};        ///< The track of the sector header.
    u32 head{0};            ///< The side of the sector header.
    u32 sector{0};          ///< The sector number of the header, usually from 1.
    u32 size{0};            ///< The bytes of the data (128 << N).
    bool header_ok{false};  ///< The CRC of the sector header is good.
    bool data_ok{false};    ///< The CRC of the data is good.
    bool deleted{false};    ///< The data has the deleted data mark (F8h).
    std::vector<u8> data;   ///< The data.
    usize cell{0};          ///< The cell of the track where the sync marks of the ID field end.
};

/// The sectors of an HFE file as a flat disk image.
struct HfeDisk {
    HfeInfo info;                        ///< The header facts.
    u32 cylinders{0};                    ///< The cylinders of the image.
    u32 heads{0};                        ///< The sides of the image.
    u32 first_sector{1};                 ///< The lowest sector number found: 1 on PC disks, 0 on Ensoniq disks.
    u32 sectors_per_track{0};            ///< The sectors on each track side, from the lowest to the highest number.
    u32 sector_size{0};                  ///< The bytes of each sector (the most common size).
    u32 missing{0};                      ///< The sectors of the geometry that no track holds with a good CRC.
    std::vector<u8> image;               ///< The sectors, cylinder by cylinder, side by side, lowest sector first.
    std::vector<HfeSector> bad_sectors;  ///< The sectors whose header or data CRC is bad.
};

/// Tells if a file starts with the signature of an HFE file.
[[nodiscard]] bool is_hfe_file(const std::filesystem::path& file);

/// Reads the header of an HFE file in memory.
[[nodiscard]] Result<HfeInfo> read_hfe_info(std::span<const u8> file);

/// Decodes the MFM sectors of one track side (the bit cells, least significant bit first in each byte).
[[nodiscard]] std::vector<HfeSector> decode_mfm_track(std::span<const u8> cells);

/// Decodes the FM sectors of one track side. The cells have the rate of the bit cells or two times that rate (then
/// every second cell is empty), as the HFE files of 8-inch disks have.
[[nodiscard]] std::vector<HfeSector> decode_fm_track(std::span<const u8> cells);

/// Decodes all tracks of an HFE file in memory into a flat image. It fails with unsupported for a track encoding
/// that is not ISO/IBM MFM, ISO/IBM FM, Amiga MFM or unknown, and with parse for a damaged file.
[[nodiscard]] Result<HfeDisk> decode_hfe(std::span<const u8> file);

/// Reads an HFE file and gives its flat image as a source of 512-byte blocks (or of its sector size).
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_hfe_source(const std::filesystem::path& file);

}  // namespace dc::fs
