// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small writer of E-mu E4 banks for the tests and benchmarks: a FORM with a TOC, presets of 1266 bytes and stereo
/// or mono 16-bit samples, laid out as formats::read_emu_bank() reads them. It also writes Emulator X banks (presets
/// and sample links) and sample files.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <string>
#include <utility>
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

/// Puts a name of 32 UTF-16LE characters (ASCII only), padded with NUL.
inline void put_name16(std::vector<u8>& b, usize at, const std::string& name) {
    for (usize i = 0; i < 32; ++i) {
        b[at + 2 * i] = static_cast<u8>(i < name.size() ? name[i] : 0);
        b[at + 2 * i + 1] = 0;
    }
}

/// One chunk of a test Emulator X file.
struct TestChunkX {
    std::string type;      ///< The chunk type.
    u32 number{0};         ///< The item number.
    std::string name;      ///< The name.
    std::vector<u8> data;  ///< The chunk data.
};

/// Makes the "E5S1" chunk of a sample with the layout of the Emulator X sample files. A mono sample gets the start of
/// its left channel in its right channel fields, as some library files have.
inline TestChunkX emux_sample_chunk(u32 number, const TestSample& s) {
    const u32 n = static_cast<u32>(s.left.size());
    const bool stereo = !s.right.empty();
    constexpr u32 kFirst = 0xB8;
    const u32 left = kFirst;
    const u32 right = stereo ? left + n * 2 + 2 : left;
    TestChunkX c{"E5S1", number, s.name, std::vector<u8>((stereo ? right : left) + n * 2 + 2, 0)};
    c.data[0] = static_cast<u8>(number >> 8);
    c.data[1] = static_cast<u8>(number);
    c.data[4] = 1;
    put_name16(c.data, 6, s.name);
    put_le32(c.data, 74, left);
    put_le32(c.data, 78, right);
    put_le32(c.data, 82, left + (n - 1) * 2);
    put_le32(c.data, 86, stereo ? right + (n - 1) * 2 : left + (n - 1) * 2);
    put_le32(c.data, 90, left + s.loop_start * 2);
    put_le32(c.data, 94, right + s.loop_start * 2);
    put_le32(c.data, 98, left + s.loop_end * 2);
    put_le32(c.data, 102, right + s.loop_end * 2);
    put_le32(c.data, 106, s.rate);
    put_le32(c.data, 110, s.loop ? 0x1FE9DU : 0U);
    c.data[114] = 1;
    c.data[115] = s.loop ? 1 : 0;
    c.data[116] = stereo ? 3 : 1;
    c.data[117] = 2;
    for (u32 k = 0; k < n; ++k) {
        c.data[left + 2 * k] = static_cast<u8>(static_cast<u16>(s.left[k]));
        c.data[left + 2 * k + 1] = static_cast<u8>(static_cast<u16>(s.left[k]) >> 8);
        if (stereo) {
            c.data[right + 2 * k] = static_cast<u8>(static_cast<u16>(s.right[k]));
            c.data[right + 2 * k + 1] = static_cast<u8>(static_cast<u16>(s.right[k]) >> 8);
        }
    }
    return c;
}

/// Writes an Emulator X file ("E5B0" with "TOC2") with the chunks, and an "EMSl" chunk at the end when emsl is true.
inline std::vector<u8> build_emux_file(const std::vector<TestChunkX>& chunks, bool emsl) {
    const usize toc = chunks.size() * 78;
    std::vector<u8> out(20 + toc, 0);
    std::copy_n("FORM", 4, out.begin());
    std::copy_n("E5B0", 4, out.begin() + 8);
    std::copy_n("TOC2", 4, out.begin() + 12);
    put_be32(out, 16, static_cast<u32>(toc));
    for (usize i = 0; i < chunks.size(); ++i) {
        const auto& c = chunks[i];
        const usize at = out.size();
        out.resize(at + 8 + c.data.size());
        std::copy_n(c.type.begin(), 4, out.begin() + static_cast<std::ptrdiff_t>(at));
        put_be32(out, at + 4, static_cast<u32>(c.data.size()));
        std::copy(c.data.begin(), c.data.end(), out.begin() + static_cast<std::ptrdiff_t>(at + 8));
        const usize e = 20 + i * 78;
        std::copy_n(c.type.begin(), 4, out.begin() + static_cast<std::ptrdiff_t>(e));
        put_be32(out, e + 4, static_cast<u32>(c.data.size() - 2));
        put_be32(out, e + 8, static_cast<u32>(at));
        out[e + 12] = static_cast<u8>(c.number >> 8);
        out[e + 13] = static_cast<u8>(c.number);
        put_name16(out, e + 14, c.name);
    }
    if (emsl) {
        const usize at = out.size();
        out.resize(at + 8 + 33, 0);
        std::copy_n("EMSl", 4, out.begin() + static_cast<std::ptrdiff_t>(at));
        put_be32(out, at + 4, 33);
    }
    put_be32(out, 4, static_cast<u32>(out.size() - 8));
    return out;
}

/// Writes an Emulator X bank (.exb) with the presets (by name, numbered from 0) and links to the sample numbers.
inline std::vector<u8> build_emux_bank(const std::vector<std::string>& presets,
                                       const std::vector<std::pair<u32, std::string>>& links) {
    std::vector<TestChunkX> chunks;
    for (usize i = 0; i < presets.size(); ++i) {
        TestChunkX c{"E5P1", static_cast<u32>(i), presets[i], std::vector<u8>(147, 0)};
        c.data[1] = static_cast<u8>(i);
        chunks.push_back(std::move(c));
    }
    for (const auto& [number, name] : links) {
        TestChunkX c{"E5SL", number, name, std::vector<u8>(6, 0)};
        c.data[0] = static_cast<u8>(number >> 8);
        c.data[1] = static_cast<u8>(number);
        c.data[4] = static_cast<u8>(number >> 8);
        c.data[5] = static_cast<u8>(number);
        chunks.push_back(std::move(c));
    }
    return build_emux_file(chunks, true);
}

/// Writes an Emulator X sample file (.ebl) with one sample.
inline std::vector<u8> build_emux_sample(u32 number, const TestSample& s) {
    return build_emux_file({emux_sample_chunk(number, s)}, false);
}

}  // namespace dc::formats::test
