// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/flux.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace dc::fs {
namespace {

/// The byte that starts an opcode of the flux stream.
constexpr u8 kOpcode = 255;
/// The opcode of an index pulse.
constexpr u8 kOpIndex = 1;
/// The opcode of a space (time without flux).
constexpr u8 kOpSpace = 2;
/// The opcode of a no-flux area (write streams only).
constexpr u8 kOpAstable = 3;
/// The cells of the MFM A1h byte with the missing clock bit.
constexpr u16 kSyncA1 = 0x4489;
/// The cells of the MFM C2h byte with the missing clock bit (before the index mark).
constexpr u16 kSyncC2 = 0x5224;

/// Reads a 28-bit count: four bytes, each with 7 bits of the count above bit 0. It gives false at the end of the
/// stream.
bool read28(std::span<const u8> s, usize& at, u32& value) {
    if (at + 4 > s.size()) {
        return false;
    }
    value = (u32{s[at]} & 0xFEU) >> 1U;
    value += (u32{s[at + 1]} & 0xFEU) << 6U;
    value += (u32{s[at + 2]} & 0xFEU) << 13U;
    value += (u32{s[at + 3]} & 0xFEU) << 20U;
    at += 4;
    return true;
}

/// Writes a 28-bit count as four bytes with bit 0 set.
void write28(std::vector<u8>& out, u32 x) {
    out.push_back(static_cast<u8>(1U | ((x << 1U) & 0xFFU)));
    out.push_back(static_cast<u8>(1U | ((x >> 6U) & 0xFFU)));
    out.push_back(static_cast<u8>(1U | ((x >> 13U) & 0xFFU)));
    out.push_back(static_cast<u8>(1U | ((x >> 20U) & 0xFFU)));
}

/// Adds bytes to a CRC-16/CCITT (polynomial 1021h, no inversion), one bit at a time.
u16 crc16(u16 crc, std::span<const u8> bytes) {
    for (const u8 b : bytes) {
        crc = static_cast<u16>(crc ^ (u32{b} << 8U));
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 0x8000U) != 0 ? static_cast<u16>((u32{crc} << 1U) ^ 0x1021U) : static_cast<u16>(crc << 1U);
        }
    }
    return crc;
}

/// Writes MFM cells into packed bytes, least significant bit first, and remembers the last data bit for the clock
/// of the next byte.
class CellWriter {
public:
    /// Adds the 16 cells of a word, first cell in the most significant bit.
    void word(u16 cells) {
        for (int i = 15; i >= 0; --i) {
            bit(((u32{cells} >> static_cast<unsigned>(i)) & 1U) != 0);
        }
        last_data_ = (cells & 1U) != 0;
    }

    /// Adds a byte in MFM: a clock cell before each data bit, set when the data bit and the data bit before it are
    /// both 0.
    void byte(u8 value) {
        u16 cells = 0;
        bool previous = last_data_;
        for (int i = 7; i >= 0; --i) {
            const bool data = ((u32{value} >> static_cast<unsigned>(i)) & 1U) != 0;
            const bool clock = !previous && !data;
            cells = static_cast<u16>((u32{cells} << 2U) | (clock ? 2U : 0U) | (data ? 1U : 0U));
            previous = data;
        }
        word(cells);
    }

    /// Adds the same byte a number of times.
    void bytes(u8 value, u32 count) {
        for (u32 i = 0; i < count; ++i) {
            byte(value);
        }
    }

    /// Gives the cells written so far.
    [[nodiscard]] usize count() const noexcept { return track_.count; }

    /// Gives the track.
    [[nodiscard]] CellTrack take() { return std::move(track_); }

private:
    /// Adds one cell.
    void bit(bool one) {
        if (track_.count % 8 == 0) {
            track_.bits.push_back(0);
        }
        if (one) {
            track_.bits.back() = static_cast<u8>(track_.bits.back() | (1U << (track_.count % 8)));
        }
        ++track_.count;
    }

    CellTrack track_;
    bool last_data_{false};
};

}  // namespace

/// Follows the stream: plain intervals, two-byte intervals, index pulses and spaces.
Result<FluxTrack> decode_gw_flux(std::span<const u8> stream, u32 sample_freq) {
    if (stream.empty() || stream.back() != 0) {
        return fail(ErrorCode::parse, "The flux stream does not end with 0");
    }
    const auto s = stream.first(stream.size() - 1);
    FluxTrack track;
    track.sample_freq = sample_freq;
    track.flux.reserve(s.size());
    u64 ticks = 0;
    s64 since_index = 0;
    usize at = 0;
    while (at < s.size()) {
        const u8 b = s[at++];
        if (b == kOpcode) {
            if (at >= s.size()) {
                return fail(ErrorCode::parse, "The flux stream ends after an opcode byte");
            }
            const u8 op = s[at++];
            u32 value = 0;
            if (!read28(s, at, value)) {
                return fail(ErrorCode::parse, "The flux stream ends in a 28-bit count");
            }
            if (op == kOpIndex) {
                const s64 at_index = since_index + static_cast<s64>(ticks) + value;
                track.index.push_back(static_cast<u32>(std::max<s64>(at_index, 0)));
                since_index = -static_cast<s64>(ticks + value);
            } else if (op == kOpSpace) {
                ticks += value;
            } else {
                return fail(ErrorCode::parse, "The flux stream has a bad opcode");
            }
            continue;
        }
        u32 value = b;
        if (b >= 250) {
            if (at >= s.size()) {
                return fail(ErrorCode::parse, "The flux stream ends in a two-byte interval");
            }
            value = 250 + (u32{b} - 250) * 255 + s[at++] - 1;
        }
        ticks += value;
        track.flux.push_back(static_cast<u32>(std::min<u64>(ticks, 0xFFFFFFFFU)));
        since_index += static_cast<s64>(ticks);
        ticks = 0;
    }
    return track;
}

/// Writes each interval in the shortest form, as the host tools do.
std::vector<u8> encode_gw_flux(std::span<const u32> flux, u32 sample_freq) {
    const auto nfa_thresh = static_cast<u32>(std::lround(150e-6 * sample_freq));
    const auto nfa_period = static_cast<u32>(std::lround(1.25e-6 * sample_freq));
    const auto dummy = static_cast<u32>(std::lround(100e-6 * sample_freq));
    std::vector<u8> out;
    out.reserve(flux.size() + 16);
    /// Writes one interval.
    const auto put = [&](u32 val) {
        if (val == 0) {
            return;
        }
        if (val < 250) {
            out.push_back(static_cast<u8>(val));
        } else if (val > nfa_thresh) {
            out.push_back(kOpcode);
            out.push_back(kOpSpace);
            write28(out, val);
            out.push_back(kOpcode);
            out.push_back(kOpAstable);
            write28(out, nfa_period);
        } else {
            const u32 high = (val - 250) / 255;
            if (high < 5) {
                out.push_back(static_cast<u8>(250 + high));
                out.push_back(static_cast<u8>(1 + (val - 250) % 255));
            } else {
                out.push_back(kOpcode);
                out.push_back(kOpSpace);
                write28(out, val - 249);
                out.push_back(249);
            }
        }
    };
    for (const u32 v : flux) {
        put(v);
    }
    put(dummy);
    out.push_back(0);
    return out;
}

/// Runs the loop over the intervals between the first index pulse and the end of the revolutions.
CellTrack flux_to_cells(const FluxTrack& track, double cell_us, u32 revolutions) {
    CellTrack out;
    if (track.flux.empty() || track.sample_freq == 0 || cell_us <= 0) {
        return out;
    }
    const double nominal = cell_us * 1e-6 * track.sample_freq;
    u64 start = 0;
    u64 end = ~u64{0};
    if (!track.index.empty()) {
        start = track.index[0];
        if (revolutions > 0 && track.index.size() > revolutions) {
            end = start;
            for (u32 r = 1; r <= revolutions; ++r) {
                end += track.index[r];
            }
        }
    }
    out.bits.reserve(static_cast<usize>(static_cast<double>(std::min<u64>(end - start, 1U << 26)) / nominal / 8) + 16);
    double clock = nominal;
    double carry = 0;
    u64 now = 0;
    /// Adds one cell to the track.
    const auto bit = [&out](bool one) {
        if (out.count % 8 == 0) {
            out.bits.push_back(0);
        }
        if (one) {
            out.bits.back() = static_cast<u8>(out.bits.back() | (1U << (out.count % 8)));
        }
        ++out.count;
    };
    for (const u32 interval : track.flux) {
        now += interval;
        if (now <= start) {
            continue;
        }
        if (now > end) {
            break;
        }
        const double t = interval + carry;
        auto n = static_cast<s64>(std::llround(t / clock));
        n = std::max<s64>(n, 1);
        for (s64 i = 1; i < n; ++i) {
            bit(false);
        }
        bit(true);
        const double err = t - static_cast<double>(n) * clock;
        // The loop follows the speed slowly and the phase by half of the error.
        clock = std::clamp(clock + err / static_cast<double>(n) * 0.05, nominal * 0.9, nominal * 1.1);
        carry = err * 0.5;
    }
    return out;
}

/// Measures the time from one one cell to the next and rounds it to ticks without drift.
std::vector<u32> cells_to_flux(const CellTrack& cells, double cell_us, u32 sample_freq) {
    std::vector<u32> flux;
    const double ticks = cell_us * 1e-6 * sample_freq;
    flux.reserve(cells.count / 2);
    s64 last = 0;
    for (usize i = 0; i < cells.count && i / 8 < cells.bits.size(); ++i) {
        if (((u32{cells.bits[i / 8]} >> (i % 8)) & 1U) == 0) {
            continue;
        }
        const auto now = static_cast<s64>(std::llround(static_cast<double>(i + 1) * ticks));
        flux.push_back(static_cast<u32>(now - last));
        last = now;
    }
    return flux;
}

/// Writes gap 4a, the index mark, gap 1, the sectors and fills the track with gap 4b.
Result<CellTrack> encode_mfm_track(const MfmTrackLayout& layout, const std::vector<std::vector<u8>>& sectors) {
    u32 size_code = 0;
    while ((128U << size_code) < layout.sector_bytes && size_code < 7) {
        ++size_code;
    }
    if ((128U << size_code) != layout.sector_bytes) {
        return fail(ErrorCode::invalid_argument, "The sector size is not 128 << N");
    }
    CellWriter w;
    w.bytes(0x4E, 80);
    w.bytes(0x00, 12);
    for (int i = 0; i < 3; ++i) {
        w.word(kSyncC2);
    }
    w.byte(0xFC);
    w.bytes(0x4E, 50);
    static constexpr std::array<u8, 3> kSync{0xA1, 0xA1, 0xA1};
    for (usize s = 0; s < sectors.size(); ++s) {
        if (sectors[s].size() != layout.sector_bytes) {
            return fail(ErrorCode::invalid_argument, "A sector has the wrong size");
        }
        w.bytes(0x00, 12);
        for (int i = 0; i < 3; ++i) {
            w.word(kSyncA1);
        }
        const std::array<u8, 5> id{0xFE, static_cast<u8>(layout.cylinder), static_cast<u8>(layout.head),
                                   static_cast<u8>(layout.first_sector + s), static_cast<u8>(size_code)};
        const u16 id_crc = crc16(crc16(0xFFFF, kSync), id);
        for (const u8 b : id) {
            w.byte(b);
        }
        w.byte(static_cast<u8>(id_crc >> 8U));
        w.byte(static_cast<u8>(id_crc));
        w.bytes(0x4E, 22);
        w.bytes(0x00, 12);
        for (int i = 0; i < 3; ++i) {
            w.word(kSyncA1);
        }
        static constexpr std::array<u8, 1> kMark{0xFB};
        const u16 crc = crc16(crc16(crc16(0xFFFF, kSync), kMark), sectors[s]);
        w.byte(0xFB);
        for (const u8 b : sectors[s]) {
            w.byte(b);
        }
        w.byte(static_cast<u8>(crc >> 8U));
        w.byte(static_cast<u8>(crc));
        w.bytes(0x4E, layout.gap3);
    }
    if (w.count() > layout.cells) {
        return fail(ErrorCode::invalid_argument, "The sectors do not fit on the track");
    }
    while (w.count() + 16 <= layout.cells) {
        w.byte(0x4E);
    }
    return w.take();
}

}  // namespace dc::fs
