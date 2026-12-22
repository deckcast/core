// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The MPEG-2 program stream packs of DVD discs: the 14-byte pack header and the PES packets of private stream 1 in
/// 2048-byte packs. The layout comes from ISO/IEC 13818-1 (the program stream) and the public DVD-Video information
/// pages (dvd.sourceforge.net, mpeghdrs.html). The sub-pictures of DVD-Video menus and the audio objects of
/// DVD-Audio use these packs.

#include <deckcast/base/types.hpp>

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace dc::dvd {

/// The size of one pack: one DVD sector.
inline constexpr usize kPackBytes = 2048;
/// The size of an MPEG-2 pack header without stuffing.
inline constexpr usize kPackHeaderBytes = 14;
/// The stream ID of private stream 1.
inline constexpr u8 kPrivateStream1 = 0xbd;
/// The stream ID of a padding stream.
inline constexpr u8 kPaddingStream = 0xbe;

/// One 2048-byte pack.
using Pack = std::array<u8, kPackBytes>;

/// Writes an MPEG-2 pack header at p (14 bytes): the SCR (90 kHz, no extension), the mux rate (in units of 50 bytes a
/// second) and no stuffing.
void put_pack_header(u8* p, s64 scr, u32 mux_rate) noexcept;

/// The choices of private_stream_packs().
struct PrivatePackOptions {
    std::vector<u8> substream_header;  ///< The bytes after the PES header in each pack: the sub-stream ID first, then
                                       ///< any private header of the sub-stream. At least 1 byte.
    std::optional<s64> pts;            ///< The PTS of the first pack (90 kHz). Empty: no PTS.
    s64 scr{0};                        ///< The SCR of each pack.
    u32 mux_rate{0};                   ///< The mux rate of each pack, in units of 50 bytes a second.
    std::vector<u8> system_header;     ///< A system header (00 00 01 BB …) after the pack header of the first pack.
                                       ///< Empty: none.
    std::optional<u16> pstd_buffer;    ///< The 13-bit P-STD buffer size (in units of 1024 bytes) in a PES extension of
                                       ///< the first pack. Empty: no extension.
};

/// Puts a payload into 2048-byte packs of private stream 1. Each pack has a pack header, a PES header (with the PTS in
/// the first pack only), the sub-stream header and as much payload as fits. The last pack is filled with a padding
/// packet, or with stuffing bytes in the PES header when less than 6 bytes are left. An empty payload gives one pack.
[[nodiscard]] std::vector<Pack> private_stream_packs(std::span<const u8> payload, const PrivatePackOptions& options);

/// Gives the payload bytes that one pack holds after a sub-stream header of a size, with or without a PTS.
[[nodiscard]] constexpr usize private_pack_room(usize substream_header, bool pts) noexcept {
    return kPackBytes - kPackHeaderBytes - 9 - (pts ? 5 : 0) - substream_header;
}

/// Gives the payload bytes of the first pack of private_stream_packs() with the options.
[[nodiscard]] usize first_private_pack_room(const PrivatePackOptions& options) noexcept;

}  // namespace dc::dvd
