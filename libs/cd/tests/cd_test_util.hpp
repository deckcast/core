// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers that make drive responses for the dc_cd tests.

#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/toc.hpp>

#include <cstdint>
#include <vector>

namespace dc::cd::test {

/// Appends a big-endian 16-bit value.
inline void put16(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8U));
    out.push_back(static_cast<std::uint8_t>(value));
}

/// Appends a big-endian 32-bit value.
inline void put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    put16(out, value >> 16U);
    put16(out, value & 0xFFFFU);
}

/// Sets the data length of a READ TOC response (the first two bytes) from its size.
inline void set_length(std::vector<std::uint8_t>& response) {
    const auto length = static_cast<std::uint32_t>(response.size() - 2);
    response[0] = static_cast<std::uint8_t>(length >> 8U);
    response[1] = static_cast<std::uint8_t>(length);
}

/// Makes a READ TOC format 0 response from track LBAs, a lead-out and the data tracks.
inline std::vector<std::uint8_t> toc_response(const std::vector<std::int32_t>& lbas, std::int32_t leadout,
                                              const std::vector<bool>& data = {}) {
    std::vector<std::uint8_t> out{0, 0, 1, static_cast<std::uint8_t>(lbas.size())};
    for (std::size_t i = 0; i <= lbas.size(); ++i) {
        const bool is_leadout = i == lbas.size();
        const bool is_data = !is_leadout && i < data.size() && data[i];
        out.push_back(0);
        out.push_back(is_data ? 0x14 : 0x10);  // ADR 1; CONTROL 4 for data.
        out.push_back(is_leadout ? 0xAA : static_cast<std::uint8_t>(i + 1));
        out.push_back(0);
        put32(out, static_cast<std::uint32_t>(is_leadout ? leadout : lbas[i]));
    }
    set_length(out);
    return out;
}

/// The six-track disc of the "Disc ID Calculation" page of MusicBrainz, as LBAs.
inline Toc six_track_toc() {
    Toc toc;
    const std::int32_t lbas[] = {0, 15213, 32164, 46442, 63264, 80339};
    int number = 1;
    for (const auto lba : lbas) {
        TocTrack track;
        track.number = number++;
        track.lba = lba;
        toc.tracks.push_back(track);
    }
    toc.leadout = 95312;
    return toc;
}

/// Appends the CRC-16 of a block of bytes, inverted and high byte first, as the disc stores it.
inline void put_crc(std::vector<std::uint8_t>& data) {
    const auto crc = static_cast<std::uint16_t>(~crc16_ccitt(data));
    put16(data, crc);
}

}  // namespace dc::cd::test
