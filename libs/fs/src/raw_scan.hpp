// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The scan of the raw sectors of a file, for the readers of images without a usable descriptor: the headers and the
/// Q channels of the sectors, and the layout that they give.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/raw_image.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <vector>

namespace dc::fs::detail {

/// How a file stores the data sectors.
enum class SectorForm : u8 {
    plain,      ///< As the drive decodes them.
    scrambled,  ///< As they are on the disc: bytes 12 to 2351 scrambled (ECMA-130, Annex B).
};

/// The track number of the Q channel in a lead-out.
inline constexpr u8 kLeadOutTrack = 0xAA;

/// The Q channel of one sector: ADR 1, with a correct CRC.
struct QEntry {
    s32 lba{kNoHeader};  ///< The absolute time as an LBA, or kNoHeader when the Q channel is not usable.
    u8 track{0};         ///< The track number, 1 to 99, or kLeadOutTrack (with kNoHeader) in a lead-out.
    u8 index{0};         ///< The index, 0 to 99.
    u8 control{0};       ///< The control bits.
};

/// The sectors of a file, one each stride bytes from an offset, with the header and the Q channel of each.
struct Scan {
    u64 offset{0};                       ///< The byte offset of the first sector.
    u32 stride{kRawSectorBytes};         ///< The bytes from one sector to the next.
    u32 count{0};                        ///< The sectors.
    std::vector<s32> lbas;               ///< The LBA of the header of each sector, or kNoHeader.
    std::vector<u8> modes;               ///< The mode of each data sector, or 0.
    SectorForm form{SectorForm::plain};  ///< The form of the data sectors.
    std::optional<SubFormat> sub;        ///< The format of the sub-channel after each sector, when it has one.
    std::vector<QEntry> q;               ///< The Q channel of each sector, when the sectors have a sub-channel.
};

/// A layout and the extents of its sectors.
struct Built {
    DiscLayout layout;
    std::vector<ImageExtent> extents;
};

/// Gives the LBA of the header of the raw sector at p (16 bytes) and puts its mode in mode, or gives kNoHeader.
[[nodiscard]] s32 header_of(const u8* p, u8& mode, SectorForm form = SectorForm::plain) noexcept;

/// Finds the first raw sector of a form in bytes, as find_cd_sync() does.
[[nodiscard]] std::optional<usize> find_sector(std::span<const u8> bytes, SectorForm form) noexcept;

/// Gives the Q channel of 96 bytes of sub-channel, or an entry with kNoHeader.
[[nodiscard]] QEntry parse_q(const u8* sub, SubFormat format) noexcept;

/// Reads bytes from an offset of a stream. It gives the bytes that it read.
usize read_at(std::ifstream& in, u64 offset, std::span<u8> out);

/// Reads all sectors of a file from an offset and examines their headers and Q channels.
[[nodiscard]] Result<Scan> scan_sectors(std::ifstream& in, u64 size, u64 offset, u32 stride,
                                        std::optional<SubFormat> sub, SectorForm form = SectorForm::plain);

/// Gives the format of the sub-channel after the sectors from an offset, or nothing when no Q channel is usable.
[[nodiscard]] std::optional<SubFormat> detect_sub(std::ifstream& in, u64 size, u64 offset);

/// Makes the tracks and indexes from the Q channels of a scan. It gives nothing when less than half of the Q channels
/// are usable or the layout is not valid.
[[nodiscard]] std::optional<Built> layout_from_q(const Scan& scan);

/// Makes the tracks from the runs of data sectors and other sectors of a scan. For a container, the runs before the
/// first data run and a short run at the end are its descriptor. It gives nothing for a container without a data run.
[[nodiscard]] std::optional<Built> layout_from_runs(const Scan& scan, bool container);

/// Gives the size of a file, or fails with not_found.
[[nodiscard]] Result<u64> size_of(const std::filesystem::path& file);

}  // namespace dc::fs::detail
