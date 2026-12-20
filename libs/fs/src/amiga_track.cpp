// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/amiga_track.hpp>

#include <algorithm>
#include <array>

namespace dc::fs {
namespace {

/// The bytes of an Amiga sector.
constexpr usize kSector = 512;
/// The mask of the data bits of an encoded long.
constexpr u32 kDataBits = 0x55555555U;
/// The two sync words as one value.
constexpr u32 kSync = 0x44894489U;
/// The longs of the info and the label.
constexpr usize kHeaderLongs = 5;

/// Writes MFM cells, with the least significant bit of each byte first.
class CellWriter {
public:
    /// Gives the cells.
    [[nodiscard]] CellTrack take() && { return std::move(track_); }
    /// Gives the cells so far.
    [[nodiscard]] usize count() const noexcept { return track_.count; }

    /// Writes one cell.
    void cell(bool one) {
        if (track_.count % 8 == 0) {
            track_.bits.push_back(0);
        }
        if (one) {
            track_.bits.back() = static_cast<u8>(track_.bits.back() | (1U << (track_.count % 8)));
        }
        ++track_.count;
    }

    /// Writes one data bit with its clock bit before it.
    void data_bit(bool one) {
        cell(!previous_ && !one);
        cell(one);
        previous_ = one;
    }

    /// Writes the data bits of a long whose data bits are at the even positions (bits 30, 28 and so on to 0).
    void masked_long(u32 value) {
        for (int bit = 30; bit >= 0; bit -= 2) {
            data_bit(((value >> static_cast<u32>(bit)) & 1U) != 0);
        }
    }

    /// Writes a byte as eight data bits.
    void data_byte(u8 value) {
        for (int bit = 7; bit >= 0; --bit) {
            data_bit(((value >> static_cast<u32>(bit)) & 1U) != 0);
        }
    }

    /// Writes a raw word of 16 cells, for example the sync word 4489h.
    void raw_word(u16 value) {
        for (int bit = 15; bit >= 0; --bit) {
            cell(((value >> static_cast<u32>(bit)) & 1U) != 0);
        }
        previous_ = (value & 1U) != 0;
    }

private:
    CellTrack track_;
    bool previous_{false};
};

/// Gives the odd bits of a long at the data positions.
constexpr u32 odd_bits(u32 value) noexcept {
    return (value >> 1U) & kDataBits;
}

/// Gives the even bits of a long at the data positions.
constexpr u32 even_bits(u32 value) noexcept {
    return value & kDataBits;
}

/// Reads a big-endian long.
u32 be32(const u8* p) noexcept {
    return (u32{p[0]} << 24U) | (u32{p[1]} << 16U) | (u32{p[2]} << 8U) | u32{p[3]};
}

/// Reads 32 cells from a cell position as a long, the first cell as the most significant bit.
u32 cells_long(std::span<const u8> cells, usize at) noexcept {
    u32 v = 0;
    for (usize i = at; i < at + 32; ++i) {
        v = (v << 1U) | ((cells[i / 8] >> (i % 8)) & 1U);
    }
    return v;
}

}  // namespace

/// Slides a 32-cell window over the track to find the sync words, then reads the longs of each sector.
std::vector<AmigaSector> decode_amiga_mfm_track(std::span<const u8> cells, usize count) {
    std::vector<AmigaSector> out;
    count = std::min(count, cells.size() * 8);
    // The encoded longs after the sync: 2 info, 8 label, 2 header checksum, 2 data checksum, 256 data.
    constexpr usize kLongsAfterSync = 2 + 8 + 2 + 2 + 256;
    u32 window = 0;
    for (usize i = 0; i < count; ++i) {
        window = (window << 1U) | ((cells[i / 8] >> (i % 8)) & 1U);
        if (window != kSync || i + 1 + kLongsAfterSync * 32 > count) {
            continue;
        }
        const usize start = i + 1;
        /// Gives the encoded long n after the sync, without its clock bits.
        const auto at = [&](usize n) { return cells_long(cells, start + n * 32) & kDataBits; };
        AmigaSector s;
        s.cell = i;
        const u32 info = (at(0) << 1U) | at(1);
        u32 header_sum = 0;
        for (usize n = 0; n < 2 + 8; ++n) {
            header_sum ^= at(n);
        }
        const u32 stored_header = (at(10) << 1U) | at(11);
        const u32 stored_data = (at(12) << 1U) | at(13);
        s.track = (info >> 16U) & 0xFFU;
        s.sector = (info >> 8U) & 0xFFU;
        s.until_gap = info & 0xFFU;
        s.header_ok = (info >> 24U) == 0xFFU && header_sum == stored_header;
        s.data.resize(kSector);
        u32 data_sum = 0;
        for (usize n = 0; n < kSector / 4; ++n) {
            const u32 odd = at(14 + n);
            const u32 even = at(14 + kSector / 4 + n);
            data_sum ^= odd ^ even;
            const u32 v = (odd << 1U) | even;
            s.data[n * 4] = static_cast<u8>(v >> 24U);
            s.data[n * 4 + 1] = static_cast<u8>(v >> 16U);
            s.data[n * 4 + 2] = static_cast<u8>(v >> 8U);
            s.data[n * 4 + 3] = static_cast<u8>(v);
        }
        s.data_ok = s.header_ok && data_sum == stored_data;
        out.push_back(std::move(s));
        i = start + kLongsAfterSync * 32 - 1;
        window = 0;
    }
    return out;
}

/// Writes each sector with its odd and even blocks and its checksums, then fills the gap.
Result<CellTrack> encode_amiga_mfm_track(u32 track, const std::vector<std::vector<u8>>& sectors) {
    if (sectors.size() != 11 && sectors.size() != 22) {
        return fail(ErrorCode::invalid_argument, "An Amiga track has 11 or 22 sectors");
    }
    const usize total = sectors.size() == 11 ? 100000 : 200000;
    CellWriter w;
    const auto n = static_cast<u32>(sectors.size());
    for (u32 s = 0; s < n; ++s) {
        if (sectors[s].size() != kSector) {
            return fail(ErrorCode::invalid_argument, "An Amiga sector has 512 bytes");
        }
        w.data_byte(0);
        w.data_byte(0);
        w.raw_word(0x4489);
        w.raw_word(0x4489);
        const u32 info = (0xFFU << 24U) | ((track & 0xFFU) << 16U) | (s << 8U) | (n - s);
        std::array<u32, kHeaderLongs> header{info, 0, 0, 0, 0};
        u32 header_sum = 0;
        w.masked_long(odd_bits(header[0]));
        w.masked_long(even_bits(header[0]));
        header_sum ^= odd_bits(header[0]) ^ even_bits(header[0]);
        for (usize i = 1; i < kHeaderLongs; ++i) {
            w.masked_long(odd_bits(header[i]));
            header_sum ^= odd_bits(header[i]);
        }
        for (usize i = 1; i < kHeaderLongs; ++i) {
            w.masked_long(even_bits(header[i]));
            header_sum ^= even_bits(header[i]);
        }
        u32 data_sum = 0;
        for (usize i = 0; i < kSector; i += 4) {
            const u32 v = be32(sectors[s].data() + i);
            data_sum ^= odd_bits(v) ^ even_bits(v);
        }
        w.masked_long(odd_bits(header_sum));
        w.masked_long(even_bits(header_sum));
        w.masked_long(odd_bits(data_sum));
        w.masked_long(even_bits(data_sum));
        for (usize i = 0; i < kSector; i += 4) {
            w.masked_long(odd_bits(be32(sectors[s].data() + i)));
        }
        for (usize i = 0; i < kSector; i += 4) {
            w.masked_long(even_bits(be32(sectors[s].data() + i)));
        }
    }
    while (w.count() + 16 <= total) {
        w.data_byte(0);
    }
    while (w.count() < total) {
        w.cell(false);
    }
    return std::move(w).take();
}

}  // namespace dc::fs
