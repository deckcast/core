// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/cdi_audio.hpp>

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace dc::formats {

namespace {

/// The filter gains K0 and K1 in units of 1/64 (exact: the Green Book gives 6-bit binary fractions).
constexpr std::array<s32, 4> kK0{0, 60, 115, 98};
/// The filter gain K1 in units of 1/64.
constexpr std::array<s32, 4> kK1{0, 0, -52, -55};
/// The samples in one sound unit.
constexpr u32 kUnitSamples = 28;
/// The sound groups in one block.
constexpr u32 kGroups = 18;

/// Gives the prediction of a filter from the two last outputs. The shift rounds down.
inline s32 predict(u32 filter, s32 y1, s32 y2) noexcept {
    return (kK0[filter] * y1 + kK1[filter] * y2) >> 6;
}

/// Limits a value to 16 bits.
inline s32 clip16(s32 v) noexcept {
    return std::clamp(v, -32768, 32767);
}

/// Gives the number of sound units in one sound group: 4 (level A) or 8.
inline u32 units_per_group(CdiAudioLevel level) noexcept {
    return level == CdiAudioLevel::a ? 4 : 8;
}

/// Gives the byte of sound group parameter i that holds the parameter of unit j (first copy).
inline u32 param_index(CdiAudioLevel level, u32 j) noexcept {
    if (level == CdiAudioLevel::a) {
        return j;
    }
    return j < 4 ? j : j + 4;
}

/// Gives the sample offset (per channel) and the channel of unit j of group g.
inline void unit_place(const CdiAudioFormat& f, u32 g, u32 j, u32& offset, u32& channel) noexcept {
    const u32 units = units_per_group(f.level);
    if (f.stereo) {
        channel = j % 2;
        offset = (g * (units / 2) + j / 2) * kUnitSamples;
    } else {
        channel = 0;
        offset = (g * units + j) * kUnitSamples;
    }
}

/// Reads sample code k of unit j from a sound group, as a signed value.
inline s32 read_code(const u8* sg, CdiAudioLevel level, u32 j, u32 k) noexcept {
    if (level == CdiAudioLevel::a) {
        return static_cast<s8>(sg[16 + j + 4 * k]);
    }
    const u8 b = sg[16 + j / 2 + 4 * k];
    const s32 nib = (j % 2) == 0 ? (b & 15) : (b >> 4);
    return nib >= 8 ? nib - 16 : nib;
}

/// Writes sample code k of unit j into a sound group.
inline void write_code(u8* sg, CdiAudioLevel level, u32 j, u32 k, s32 code) noexcept {
    if (level == CdiAudioLevel::a) {
        sg[16 + j + 4 * k] = static_cast<u8>(code);
        return;
    }
    u8& b = sg[16 + j / 2 + 4 * k];
    const u8 nib = static_cast<u8>(code & 15);
    b = (j % 2) == 0 ? static_cast<u8>((b & 0xF0) | nib) : static_cast<u8>((b & 0x0F) | (nib << 4));
}

}  // namespace

/// Puts emphasis in bit 6, bits per sample in bits 5-4, the rate in bits 3-2 and stereo in bit 0.
u8 CdiAudioFormat::coding() const noexcept {
    u8 c = 0;
    if (emphasis) {
        c |= 0x40;
    }
    if (level == CdiAudioLevel::a) {
        c |= 0x10;
    }
    if (level == CdiAudioLevel::c) {
        c |= 0x04;
    }
    if (stereo) {
        c |= 0x01;
    }
    return c;
}

/// Level C is half the rate of levels A and B.
u32 CdiAudioFormat::sample_rate() const noexcept {
    return level == CdiAudioLevel::c ? 18'900 : 37'800;
}

/// 18 groups × units × 28 samples, shared by the channels.
u32 CdiAudioFormat::samples_per_sector() const noexcept {
    const u32 all = kGroups * units_per_group(level) * kUnitSamples;
    return stereo ? all / 2 : all;
}

/// 75 sectors per second divided by the sectors that one channel needs each second.
u32 CdiAudioFormat::sector_interleave() const noexcept {
    // A stereo 2, A mono 4, B stereo 4, B mono 8, C stereo 8, C mono 16.
    u32 n = level == CdiAudioLevel::a ? 2 : (level == CdiAudioLevel::b ? 4 : 8);
    return stereo ? n : n * 2;
}

/// Accepts only the defined values of each field and bit 7 = 0.
Result<CdiAudioFormat> cdi_audio_format(u8 coding) {
    const u32 bits = (coding >> 4) & 3U;
    const u32 rate = (coding >> 2) & 3U;
    const u32 chans = coding & 3U;
    if ((coding & 0x80) != 0 || bits > 1 || rate > 1 || chans > 1 || (bits == 1 && rate == 1)) {
        return fail(ErrorCode::parse, "The CD-i audio coding byte has a reserved value.");
    }
    CdiAudioFormat f;
    f.level = bits == 1 ? CdiAudioLevel::a : (rate == 0 ? CdiAudioLevel::b : CdiAudioLevel::c);
    f.stereo = chans == 1;
    f.emphasis = (coding & 0x40) != 0;
    return f;
}

/// Encodes each sound unit with the filter and range that give the smallest decoded error.
void CdiAdpcmEncoder::encode(std::span<const s16> samples, std::span<u8, kCdiAudioBlock> out) noexcept {
    const CdiAudioLevel level = format_.level;
    const u32 units = units_per_group(level);
    const u32 chans = format_.stereo ? 2 : 1;
    const bool a = level == CdiAudioLevel::a;
    const u32 max_range = a ? 8 : 12;
    const u32 bias = a ? 8 : 12;
    const s32 lo = a ? -128 : -8;
    const s32 hi = a ? 127 : 7;
    std::fill(out.begin(), out.end(), u8{0});
    std::array<s32, kUnitSamples> x{};
    std::array<s32, kUnitSamples> best_codes{};
    std::array<s32, kUnitSamples> codes{};
    for (u32 g = 0; g < kGroups; ++g) {
        u8* sg = out.data() + static_cast<usize>(g) * 128;
        for (u32 j = 0; j < units; ++j) {
            u32 offset = 0;
            u32 ch = 0;
            unit_place(format_, g, j, offset, ch);
            for (u32 k = 0; k < kUnitSamples; ++k) {
                const usize at = static_cast<usize>(offset + k) * chans + ch;
                x[k] = at < samples.size() ? samples[at] : 0;
            }
            s32& h1 = history_[ch * 2];
            s32& h2 = history_[ch * 2 + 1];
            s64 best_err = std::numeric_limits<s64>::max();
            u32 best_f = 0;
            u32 best_r = 0;
            s32 best_y1 = 0;
            s32 best_y2 = 0;
            for (u32 f = 0; f < 4; ++f) {
                for (u32 r = 0; r <= max_range; ++r) {
                    const u32 shift = bias - r;
                    const s32 half = shift > 0 ? (1 << (shift - 1)) : 0;
                    s32 y1 = h1;
                    s32 y2 = h2;
                    s64 err = 0;
                    for (u32 k = 0; k < kUnitSamples && err < best_err; ++k) {
                        const s32 p = predict(f, y1, y2);
                        const s32 diff = x[k] - p;
                        s32 d = diff >= 0 ? (diff + half) >> shift : -((-diff + half) >> shift);
                        d = std::clamp(d, lo, hi);
                        s32 y = clip16((d << shift) + p);
                        // Step the code toward the input when the clip moved the output away from it.
                        if (y != (d << shift) + p && d > lo && d < hi) {
                            const s32 d2 = y > x[k] ? d - 1 : d + 1;
                            const s32 y2c = clip16((d2 << shift) + p);
                            if (std::abs(y2c - x[k]) < std::abs(y - x[k])) {
                                d = d2;
                                y = y2c;
                            }
                        }
                        codes[k] = d;
                        const s64 e = static_cast<s64>(x[k]) - y;
                        err += e * e;
                        y2 = y1;
                        y1 = y;
                    }
                    if (err < best_err) {
                        best_err = err;
                        best_f = f;
                        best_r = r;
                        best_codes = codes;
                        best_y1 = y1;
                        best_y2 = y2;
                    }
                }
            }
            h1 = best_y1;
            h2 = best_y2;
            const u8 sp = static_cast<u8>(best_f * 16 + best_r);
            const u32 pi = param_index(level, j);
            if (a) {
                for (u32 c = 0; c < 4; ++c) {
                    sg[pi + 4 * c] = sp;
                }
            } else {
                sg[pi] = sp;
                sg[pi + 4] = sp;
            }
            for (u32 k = 0; k < kUnitSamples; ++k) {
                write_code(sg, level, j, k, best_codes[k]);
            }
        }
    }
}

/// Decodes each sound unit: the code shifted by the range, plus the prediction, limited to 16 bits.
void CdiAdpcmDecoder::decode(std::span<const u8, kCdiAudioBlock> block, std::span<s16> out) noexcept {
    const CdiAudioLevel level = format_.level;
    const u32 units = units_per_group(level);
    const u32 chans = format_.stereo ? 2 : 1;
    const u32 bias = level == CdiAudioLevel::a ? 8 : 12;
    for (u32 g = 0; g < kGroups; ++g) {
        const u8* sg = block.data() + static_cast<usize>(g) * 128;
        for (u32 j = 0; j < units; ++j) {
            u32 offset = 0;
            u32 ch = 0;
            unit_place(format_, g, j, offset, ch);
            const u8 sp = sg[param_index(level, j)];
            const u32 f = (sp >> 4) & 3U;  // Filters 4 to 15 are not defined; use the low 2 bits.
            const u32 r = std::min<u32>(sp & 15U, bias);
            const u32 shift = bias - r;
            s32& y1 = history_[ch * 2];
            s32& y2 = history_[ch * 2 + 1];
            for (u32 k = 0; k < kUnitSamples; ++k) {
                const s32 d = read_code(sg, level, j, k);
                const s32 y = clip16((d * (1 << shift)) + predict(f, y1, y2));
                y2 = y1;
                y1 = y;
                const usize at = static_cast<usize>(offset + k) * chans + ch;
                if (at < out.size()) {
                    out[at] = static_cast<s16>(y);
                }
            }
        }
    }
}

}  // namespace dc::formats
