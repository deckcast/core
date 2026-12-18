// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Builds Ensoniq instrument files and EFE files for the tests and the benchmarks, with the layout of
/// deckcast/formats/ensoniq_instrument.hpp.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace dc::formats {

/// One wavesample for make_ensoniq_instrument().
struct TestWavesample {
    std::string name;          ///< Up to 12 characters.
    std::vector<s16> samples;  ///< The sample data. Empty for a wavesample that uses the data of another one.
    s64 start{0};              ///< The sample start in samples.
    s64 end{0};                ///< The sample end (the last sample).
    s64 loop_start{0};         ///< The loop start; a negative value is stored as it is.
    s64 loop_end{0};           ///< The loop end.
    u16 rate_word{0x1400};     ///< Word 136.
    u8 loop_mode{3};           ///< The loop mode (0: no loop).
};

/// Writes the high byte of word i.
inline void put_high(std::vector<u8>& b, usize i, u32 v) {
    b[i * 2] = static_cast<u8>(v);
}

/// Writes the size of the object at word i, in words (a multiple of 8).
inline void put_object_size(std::vector<u8>& b, usize i, usize words) {
    const usize units = words / 8;
    b[i * 2] = static_cast<u8>(units);
    b[i * 2 + 2] = static_cast<u8>(((units >> 8U) & 0xFFFU) >> 4U);
    b[i * 2 + 3] = static_cast<u8>(((units >> 8U) & 0x0FU) << 4U);
}

/// Writes a name of up to 12 characters from word i + 5.
inline void put_object_name(std::vector<u8>& b, usize i, const std::string& name) {
    for (usize k = 0; k < 12; ++k) {
        put_high(b, i + 5 + k, k < name.size() ? static_cast<u8>(name[k]) : ' ');
    }
}

/// Writes a position (samples × 512) in the high bytes of words i to i + 3.
inline void put_position(std::vector<u8>& b, usize i, s64 samples) {
    const auto v = static_cast<u32>(static_cast<s32>(samples * 512));
    for (usize k = 0; k < 4; ++k) {
        put_high(b, i + k, (v >> (24 - 8 * k)) & 0xFFU);
    }
}

/// Makes an instrument: the instrument object, one layer of 112 words, then each wavesample (a header of 144 words and
/// its samples, padded to a multiple of 8 words). The file is padded to whole 512-byte blocks.
inline std::vector<u8> make_ensoniq_instrument(const std::string& name, const std::vector<TestWavesample>& waves) {
    usize words = 328 + 112;
    for (const auto& w : waves) {
        words += (144 + w.samples.size() + 7) / 8 * 8;
    }
    std::vector<u8> b((words * 2 + 511) / 512 * 512, 0);
    put_object_size(b, 0, words);
    put_object_name(b, 0, name);
    put_object_size(b, 328, 112);
    put_object_name(b, 328, "UNNAMEDLAYER");
    usize at = 440;
    for (const auto& w : waves) {
        const usize size = (144 + w.samples.size() + 7) / 8 * 8;
        put_object_size(b, at, size);
        put_object_name(b, at, w.name);
        put_position(b, at + 120, w.start);
        put_position(b, at + 124, w.end);
        put_position(b, at + 128, w.loop_start);
        put_position(b, at + 132, w.loop_end);
        put_high(b, at + 85, 60);
        put_high(b, at + 119, w.loop_mode);
        b[(at + 136) * 2] = static_cast<u8>(w.rate_word >> 8U);
        b[(at + 136) * 2 + 1] = static_cast<u8>(w.rate_word);
        put_high(b, at + 137, 36);
        put_high(b, at + 138, 96);
        for (usize k = 0; k < w.samples.size(); ++k) {
            const auto v = static_cast<u16>(w.samples[k]);
            b[(at + 144 + k) * 2] = static_cast<u8>(v >> 8U);
            b[(at + 144 + k) * 2 + 1] = static_cast<u8>(v);
        }
        at += size;
    }
    return b;
}

/// Puts an EFE header of the given type and name before the blocks of a file.
inline std::vector<u8> make_efe(u8 type, const std::string& name, const std::vector<u8>& data) {
    std::vector<u8> out(512, 0);
    const std::string mark = "\r\nEps File:       ";
    std::copy(mark.begin(), mark.end(), out.begin());
    for (usize k = 0; k < 12; ++k) {
        out[18 + k] = k < name.size() ? static_cast<u8>(name[k]) : ' ';
    }
    out[47] = '\r';
    out[48] = '\n';
    out[49] = 0x1A;
    out[50] = type;
    const usize blocks = data.size() / 512;
    out[52] = static_cast<u8>(blocks >> 8U);
    out[53] = static_cast<u8>(blocks);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

}  // namespace dc::formats
