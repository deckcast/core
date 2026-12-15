// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// SCP flux images: the flux of each track side of a floppy disk, in one file.
///
/// The layout comes from the public "SuperCard Pro Image File Specification" (Jim Drew, version 2.5, 2024). All
/// longwords are little-endian; the flux values are 16-bit big-endian.
///
/// - The header has 16 bytes: "SCP", the version, the disk type, the revolutions of each track, the first and the
///   last track, the flags, the bit cell encoding (0 for 16 bits), the heads (0 both, 1 side 0 only, 2 side 1
///   only), the resolution (the tick is 25 ns × (resolution + 1)) and a checksum: the 32-bit sum of the bytes from
///   offset 10h to the end of the file.
/// - A table of 168 file offsets follows, one for each track (0 is a missing track). Track n is cylinder n / 2 and
///   head n mod 2.
/// - A track starts with "TRK" and the track number. Then, for each revolution, three longwords: the time of the
///   revolution (index to index, in 25 ns units), the flux values, and the offset of the flux from the start of the
///   track header.
/// - A flux value of 0 adds 65536 ticks to the next value.
/// - An optional footer, which ends with "FPCS", gives the names of the drive and of the program.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/greaseweazle.hpp>

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

class BlockSource;

/// The base tick of the SCP format: 25 ns, as ticks of one second.
inline constexpr u32 kScpBaseClock = 40000000;

/// The flags of the SCP header.
enum ScpFlags : u8 {
    kScpIndex = 0x01,        ///< The read started at the index pulse.
    kScp96Tpi = 0x02,        ///< The drive has 96 tracks an inch.
    kScp360Rpm = 0x04,       ///< The drive turns at 360 rpm.
    kScpNormal = 0x08,       ///< The flux was normalized.
    kScpWritable = 0x10,     ///< The image can be written (the checksum is 0).
    kScpFooter = 0x20,       ///< The file has a footer.
    kScpExtended = 0x40,     ///< The track table starts at 80h (hard disks and tapes).
    kScpOtherDevice = 0x80,  ///< Another device than the SuperCard Pro made the image.
};

/// A decoded SCP image.
struct ScpImage {
    u8 version{0};                    ///< The version of the program (high nibble major, low nibble minor).
    u8 disk_type{0};                  ///< The disk type: the high nibble is the maker, for example 3xh PC.
    u8 flags{0};                      ///< The ScpFlags.
    u8 heads{0};                      ///< 0 for both sides, 1 for side 0 only, 2 for side 1 only.
    u8 resolution{0};                 ///< The tick is 25 ns × (resolution + 1).
    u32 revolutions{0};               ///< The revolutions of each track.
    bool checksum_ok{true};           ///< False when the checksum does not agree with the bytes.
    std::map<u32, FluxTrack> tracks;  ///< The flux of each track number (cylinder × 2 + head).
    std::string application;          ///< The program that made the image, from the footer.
    std::string drive;                ///< The maker and the model of the drive, from the footer.
};

/// Tells if bytes start with the signature "SCP".
[[nodiscard]] bool is_scp(std::span<const u8> bytes) noexcept;

/// Tells if a file has the extension .scp (case ignored).
[[nodiscard]] bool is_scp_file(const std::filesystem::path& file);

/// Gives the name of a disk type, for example "PC 1.44 MB", or "type XXh" for an unknown one.
[[nodiscard]] std::string scp_disk_type_name(u8 disk_type);

/// Decodes an SCP image in memory. The flux of each track has an index pulse at the start of each revolution. It
/// fails with parse for a bad signature, a bit cell encoding other than 16 bits, or a track or flux that is not in
/// the file. A bad checksum does not fail: checksum_ok is false.
[[nodiscard]] Result<ScpImage> decode_scp(std::span<const u8> bytes);

/// Encodes flux as an SCP image. tracks holds the sides in the order cylinder 0 head 0, cylinder 0 head 1, and so
/// on (one side for each cylinder when heads is 1). Each track must have the same number of revolutions, which is
/// the number of index pulses, and the flux is converted to 25 ns ticks. The flags get kScpIndex and
/// kScpOtherDevice, and the checksum is set. It fails with invalid_argument for bad heads, more than 84 cylinders or
/// tracks with other revolution counts.
[[nodiscard]] Result<std::vector<u8>> encode_scp(std::span<const FluxTrack> tracks, u32 heads, u8 disk_type);

/// Gives the SCP disk type of a PC disk: 30h (360 KB), 31h (720 KB), 32h (1.2 MB), 33h (1.44 MB), else 80h (other).
[[nodiscard]] u8 scp_pc_disk_type(const FloppyTrackGeometry& geometry) noexcept;

/// Finds the density and the sectors of the MFM tracks of an SCP image and gives the sectors as a flat image.
/// The cylinder in each sector ID puts the sectors in place. It fails with unsupported when the first track has no
/// MFM sectors.
[[nodiscard]] Result<FloppyReport> read_scp_image(const ScpImage& image, const std::atomic<bool>* cancel = nullptr);

/// Encodes the sectors of a disk image as MFM tracks (two revolutions for each side) and gives an SCP file. It fails
/// with invalid_argument when the image does not have the size of the geometry.
[[nodiscard]] Result<std::vector<u8>> save_scp_image(const FloppyTrackGeometry& geometry, std::span<const u8> image);

/// Reads an SCP file into memory as a block source of its sectors.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_scp_source(const std::filesystem::path& file);

}  // namespace dc::fs
