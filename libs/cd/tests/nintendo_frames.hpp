// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes the raw frames of a GameCube or Wii disc for tests, one bit at a time and without the code of the library.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <span>
#include <vector>

namespace dc::cd::test {

/// Calculates the EDC of a frame one bit at a time.
inline u32 slow_edc(std::span<const u8> bytes) {
    u32 crc = 0;
    for (const u8 byte : bytes) {
        for (int bit = 7; bit >= 0; --bit) {
            const u32 in = (crc >> 31U) ^ ((static_cast<u32>(byte) >> static_cast<u32>(bit)) & 1U);
            crc = (crc << 1U) ^ (in != 0 ? 0x80000011U : 0U);
        }
    }
    return crc;
}

/// Makes the 16 frames of a block.
/// @param data    16 sectors of 2048 bytes.
/// @param number  The sector number of the first frame. 24 bits are used.
/// @param layer1  The frames are on the second layer.
/// @param seed    The scramble value.
inline std::vector<u8> nintendo_block(std::span<const u8> data, s32 number, bool layer1, u32 seed) {
    std::vector<u8> out;
    for (usize i = 0; i < 16; ++i) {
        const u32 id = static_cast<u32>(number + static_cast<s32>(i));
        std::vector<u8> frame(2064);
        frame[0] = layer1 ? 1 : 0;
        frame[1] = static_cast<u8>(id >> 16U);
        frame[2] = static_cast<u8>(id >> 8U);
        frame[3] = static_cast<u8>(id);
        std::copy_n(data.begin() + static_cast<ssize>(i * 2048), 2048, frame.begin() + 6);
        const u32 edc = slow_edc(std::span<const u8>(frame).first(2060));
        for (usize b = 0; b < 4; ++b) {
            frame[2060 + b] = static_cast<u8>(edc >> (24U - 8U * b));
        }
        u32 state = seed;
        for (usize bit = 0; bit < usize{2048} * 8; ++bit) {
            const u32 high = (state >> 14U) & 1U;
            frame[12 + bit / 8] ^= static_cast<u8>(high << (7U - bit % 8));
            state = ((state << 1U) | (high ^ ((state >> 10U) & 1U))) & 0x7FFFU;
        }
        out.insert(out.end(), frame.begin(), frame.end());
    }
    return out;
}

}  // namespace dc::cd::test
