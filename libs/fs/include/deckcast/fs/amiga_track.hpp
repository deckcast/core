// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The MFM track format of Amiga floppy disks, so that flux images (KryoFlux, SCP, Greaseweazle) and HFE files of
/// Amiga disks give ADF images.
///
/// The layout comes from public prose descriptions of the Amiga disk format (the Amiga Hardware Reference Manual and
/// the "ADF format FAQ"):
///
/// - A track holds 11 sectors (22 on a high-density disk) of 512 bytes, written as one block after the index, then a
///   gap. Each sector has two bytes of 00h (MFM AAAAh), two sync words 4489h, then the info long (FFh, the track
///   number = cylinder × 2 + head, the sector number from 0, and the sectors before the gap), 16 bytes of label, the
///   header checksum, the data checksum and the 512 data bytes.
/// - Each block of longs is written as its odd bits (value >> 1, then the data bits of each long) and then its even
///   bits, with MFM clock bits between the data bits.
/// - A checksum is the XOR of the encoded longs of its area without their clock bits (mask 55555555h): the info and
///   label for the header, the 1024 encoded bytes for the data.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/flux.hpp>

#include <span>
#include <vector>

namespace dc::fs {

/// The bytes of an Amiga sector on a track (with its header, sync and gap bytes): 1088.
inline constexpr usize kAmigaSectorTrackBytes = 1088;

/// One sector that the decoder found on an Amiga track.
struct AmigaSector {
    u32 track{0};           ///< The track number of the header: cylinder × 2 + head.
    u32 sector{0};          ///< The sector number, from 0.
    u32 until_gap{0};       ///< The sectors before the gap, from the header.
    bool header_ok{false};  ///< The header checksum is good and the format byte is FFh.
    bool data_ok{false};    ///< The data checksum is good.
    std::vector<u8> data;   ///< The 512 bytes of the sector.
    usize cell{0};          ///< The cell of the track where the sync words end.
};

/// Decodes the Amiga sectors of one track side from its MFM cells (packed with the least significant bit first). It
/// finds each pair of sync words 4489h.
[[nodiscard]] std::vector<AmigaSector> decode_amiga_mfm_track(std::span<const u8> cells, usize count);

/// Encodes the sectors of one track side (11 or 22 sectors of 512 bytes, in order) as MFM cells: the sectors from the
/// start, then the gap to the end of the track. A double-density track has 100000 cells of 2 µs, a high-density track
/// 200000 cells of 1 µs. It fails with invalid_argument for a wrong count or size of sectors.
[[nodiscard]] Result<CellTrack> encode_amiga_mfm_track(u32 track, const std::vector<std::vector<u8>>& sectors);

}  // namespace dc::fs
