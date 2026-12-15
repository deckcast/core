// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small writer of E-mu E4 banks for the tests and benchmarks: a FORM with a TOC, presets of 1266 bytes and stereo
/// or mono 16-bit samples, laid out as formats::read_emu_bank() reads them.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace dc::formats::test {

/// One sample of a test bank.
struct TestSample {
    std::string name;        ///< The name.
    std::vector<s16> left;   ///< The left (or mono) channel.
    std::vector<s16> right;  ///< The right channel, or empty for a mono sample.
    u32 rate{44100};         ///< The sample rate.
    bool loop{false};        ///< The loop is on.
    u32 loop_start{0};       ///< The first frame of the loop.
    u32 loop_end{0};         ///< The last frame of the loop.
};

/// Puts a 32-bit big-endian value.
inline void put_be32(std::vector<u8>& b, usize at, u32 v) {
    for (usize i = 0; i < 4; ++i) {
        b[at + i] = static_cast<u8>(v >> (24 - 8 * i));
    }
}

/// Puts a 32-bit little-endian value.
inline void put_le32(std::vector<u8>& b, usize at, u32 v) {
    for (usize i = 0; i < 4; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Puts a 16-byte name padded with spaces.
inline void put_name(std::vector<u8>& b, usize at, const std::string& name) {
    for (usize i = 0; i < 16; ++i) {
        b[at + i] = static_cast<u8>(i < name.size() ? name[i] : ' ');
    }
}

/// Writes a bank with the presets (by name) and the samples, numbered from 0 and from 1.
inline std::vector<u8> build_emu_bank(const std::vector<std::string>& presets, const std::vector<TestSample>& samples) {
    struct Chunk {
        std::string type;
        u32 number;
        std::string name;
        std::vector<u8> data;
    };
    std::vector<Chunk> chunks;
    for (usize i = 0; i < presets.size(); ++i) {
        Chunk c{"E4P1", static_cast<u32>(i), presets[i], std::vector<u8>(1266, 0)};
        c.data[0] = static_cast<u8>(i >> 8);
        c.data[1] = static_cast<u8>(i);
        put_name(c.data, 2, presets[i]);
        chunks.push_back(std::move(c));
    }
    for (usize i = 0; i < samples.size(); ++i) {
        const auto& s = samples[i];
        const u32 n = static_cast<u32>(s.left.size());
        const bool stereo = !s.right.empty();
        Chunk c{"E3S1", static_cast<u32>(i + 1), s.name, std::vector<u8>(92 + n * 2 * (stereo ? 2 : 1), 0)};
        c.data[0] = static_cast<u8>((i + 1) >> 8);
        c.data[1] = static_cast<u8>(i + 1);
        put_name(c.data, 2, s.name);
        const u32 left = 92;
        const u32 right = stereo ? 92 + n * 2 : 0;
        put_le32(c.data, 22, left);
        put_le32(c.data, 26, right);
        put_le32(c.data, 30, left + (n - 1) * 2);
        put_le32(c.data, 34, stereo ? right + (n - 1) * 2 : 0);
        put_le32(c.data, 38, left + s.loop_start * 2);
        put_le32(c.data, 42, stereo ? right + s.loop_start * 2 : 0);
        put_le32(c.data, 46, left + s.loop_end * 2);
        put_le32(c.data, 50, stereo ? right + s.loop_end * 2 : 0);
        put_le32(c.data, 54, s.rate);
        c.data[58] = s.loop ? 1 : 0;
        c.data[60] = 0x79;
        for (u32 k = 0; k < n; ++k) {
            c.data[left + 2 * k] = static_cast<u8>(static_cast<u16>(s.left[k]));
            c.data[left + 2 * k + 1] = static_cast<u8>(static_cast<u16>(s.left[k]) >> 8);
            if (stereo) {
                c.data[right + 2 * k] = static_cast<u8>(static_cast<u16>(s.right[k]));
                c.data[right + 2 * k + 1] = static_cast<u8>(static_cast<u16>(s.right[k]) >> 8);
            }
        }
        chunks.push_back(std::move(c));
    }
    const usize toc = chunks.size() * 32;
    std::vector<u8> out(20 + toc, 0);
    std::copy_n("FORM", 4, out.begin());
    std::copy_n("E4B0", 4, out.begin() + 8);
    std::copy_n("TOC1", 4, out.begin() + 12);
    put_be32(out, 16, static_cast<u32>(toc));
    for (usize i = 0; i < chunks.size(); ++i) {
        const auto& c = chunks[i];
        const usize at = out.size();
        out.resize(at + 8 + c.data.size() + (c.data.size() % 2));
        std::copy_n(c.type.begin(), 4, out.begin() + static_cast<std::ptrdiff_t>(at));
        put_be32(out, at + 4, static_cast<u32>(c.data.size()));
        std::copy(c.data.begin(), c.data.end(), out.begin() + static_cast<std::ptrdiff_t>(at + 8));
        const usize e = 20 + i * 32;
        std::copy_n(c.type.begin(), 4, out.begin() + static_cast<std::ptrdiff_t>(e));
        put_be32(out, e + 4, static_cast<u32>(c.data.size()));
        put_be32(out, e + 8, static_cast<u32>(at));
        out[e + 12] = static_cast<u8>(c.number >> 8);
        out[e + 13] = static_cast<u8>(c.number);
        put_name(out, e + 14, c.name);
    }
    put_be32(out, 4, static_cast<u32>(out.size() - 8));
    return out;
}

}  // namespace dc::formats::test
