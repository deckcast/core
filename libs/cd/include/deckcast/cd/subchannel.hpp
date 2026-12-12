// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Q sub-channel of a CD sector: the position (track, index and times), the media catalogue
/// number (MCN) and the ISRC. Rippers use it to find pregaps, index marks and ISRCs.

#include <deckcast/base/types.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace dc::cd {

/// The kinds of Q sub-channel data, from the ADR field.
enum class QKind {
    position,  ///< ADR 1: track, index, relative time and absolute time.
    catalog,   ///< ADR 2: the media catalogue number (EAN or UPC).
    isrc,      ///< ADR 3: the ISRC of the track.
    other,     ///< Another ADR value.
};

/// The decoded Q sub-channel of one sector.
struct QSubchannel {
    QKind kind{QKind::other};  ///< The kind of data.
    int control{0};            ///< The CONTROL field (the flags of the track).
    bool crc_ok{false};        ///< True when the CRC-16 of the data is correct.
    int track{0};              ///< position: the track number. 0 is the lead-in; 170 (AAh) is the lead-out.
    int index{0};              ///< position: the index. 0 is the pregap.
    s32 relative{0};           ///< position: the frames from the start of the track (counts down in the pregap).
    s32 absolute{0};           ///< position: the absolute address as LBA (MSF minus 150 frames).
    std::string catalog;       ///< catalog: the 13 digits of the catalogue number.
    std::string isrc;          ///< isrc: the 12 characters of the ISRC, for example "GBAYE9200070".
};

/// Decodes the 12 bytes of the Q sub-channel (the first 12 bytes of the formatted Q data of READ CD).
/// The fields of a kind are set only when the CRC is correct and the data is valid BCD.
[[nodiscard]] QSubchannel decode_q(std::span<const u8, 12> q);

/// Takes the Q sub-channel out of 96 bytes of raw, interleaved P to W sub-channel data: bit 6 of each byte.
[[nodiscard]] std::array<u8, 12> q_from_raw(std::span<const u8, 96> raw) noexcept;

}  // namespace dc::cd
