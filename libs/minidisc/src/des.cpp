// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/des.hpp>

#include <algorithm>
#include <array>

namespace dc::minidisc {
namespace {

// The tables of FIPS 46-3. Bit 1 is the most significant bit of the input.

constexpr u8 initial_permutation[64] = {58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4,
                                        62, 54, 46, 38, 30, 22, 14, 6, 64, 56, 48, 40, 32, 24, 16, 8,
                                        57, 49, 41, 33, 25, 17, 9,  1, 59, 51, 43, 35, 27, 19, 11, 3,
                                        61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7};

constexpr u8 final_permutation[64] = {40, 8, 48, 16, 56, 24, 64, 32, 39, 7, 47, 15, 55, 23, 63, 31,
                                      38, 6, 46, 14, 54, 22, 62, 30, 37, 5, 45, 13, 53, 21, 61, 29,
                                      36, 4, 44, 12, 52, 20, 60, 28, 35, 3, 43, 11, 51, 19, 59, 27,
                                      34, 2, 42, 10, 50, 18, 58, 26, 33, 1, 41, 9,  49, 17, 57, 25};

constexpr u8 permutation[32] = {16, 7, 20, 21, 29, 12, 28, 17, 1,  15, 23, 26, 5,  18, 31, 10,
                                2,  8, 24, 14, 32, 27, 3,  9,  19, 13, 30, 6,  22, 11, 4,  25};

constexpr u8 permuted_choice1[56] = {57, 49, 41, 33, 25, 17, 9,  1,  58, 50, 42, 34, 26, 18, 10, 2,  59, 51, 43,
                                     35, 27, 19, 11, 3,  60, 52, 44, 36, 63, 55, 47, 39, 31, 23, 15, 7,  62, 54,
                                     46, 38, 30, 22, 14, 6,  61, 53, 45, 37, 29, 21, 13, 5,  28, 20, 12, 4};

constexpr u8 permuted_choice2[48] = {14, 17, 11, 24, 1,  5,  3,  28, 15, 6,  21, 10, 23, 19, 12, 4,
                                     26, 8,  16, 7,  27, 20, 13, 2,  41, 52, 31, 37, 47, 55, 30, 40,
                                     51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32};

constexpr u8 rotations[16] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};

constexpr u8 sboxes[8][64] = {
    {14, 4,  13, 1, 2,  15, 11, 8, 3, 10, 6, 12, 5,  9,  0,  7,  0,  15, 7,  4,  14, 2,
     13, 1,  10, 6, 12, 11, 9,  5, 3, 8,  4, 1,  14, 8,  13, 6,  2,  11, 15, 12, 9,  7,
     3,  10, 5,  0, 15, 12, 8,  2, 4, 9,  1, 7,  5,  11, 3,  14, 10, 0,  6,  13},
    {15, 1,  8, 14, 6,  11, 3,  4, 9, 7, 2,  13, 12, 0, 5, 10, 3,  13, 4,  7, 15, 2,  8, 14, 12, 0, 1, 10, 6, 9, 11, 5,
     0,  14, 7, 11, 10, 4,  13, 1, 5, 8, 12, 6,  9,  3, 2, 15, 13, 8,  10, 1, 3,  15, 4, 2,  11, 6, 7, 12, 0, 5, 14, 9},
    {10, 0,  9,  14, 6, 3,  15, 5,  1,  13, 12, 7, 11, 4,  2,  8,  13, 7, 0,  9, 3, 4,
     6,  10, 2,  8,  5, 14, 12, 11, 15, 1,  13, 6, 4,  9,  8,  15, 3,  0, 11, 1, 2, 12,
     5,  10, 14, 7,  1, 10, 13, 0,  6,  9,  8,  7, 4,  15, 14, 3,  11, 5, 2,  12},
    {7, 13, 14, 3, 0, 6,  9, 10, 1,  2, 8,  5, 11, 12, 4,  15, 13, 8,  11, 5, 6, 15,
     0, 3,  4,  7, 2, 12, 1, 10, 14, 9, 10, 6, 9,  0,  12, 11, 7,  13, 15, 1, 3, 14,
     5, 2,  8,  4, 3, 15, 0, 6,  10, 1, 13, 8, 9,  4,  5,  11, 12, 7,  2,  14},
    {2,  12, 4, 1,  7,  10, 11, 6, 8, 5,  3, 15, 13, 0,  14, 9,  14, 11, 2,  12, 4,  7,
     13, 1,  5, 0,  15, 10, 3,  9, 8, 6,  4, 2,  1,  11, 10, 13, 7,  8,  15, 9,  12, 5,
     6,  3,  0, 14, 11, 8,  12, 7, 1, 14, 2, 13, 6,  15, 0,  9,  10, 4,  5,  3},
    {12, 1,  10, 15, 9,  2,  6, 8,  0, 13, 3,  4,  14, 7,  5, 11, 10, 15, 4, 2, 7, 12,
     9,  5,  6,  1,  13, 14, 0, 11, 3, 8,  9,  14, 15, 5,  2, 8,  12, 3,  7, 0, 4, 10,
     1,  13, 11, 6,  4,  3,  2, 12, 9, 5,  15, 10, 11, 14, 1, 7,  6,  0,  8, 13},
    {4, 11, 2,  14, 15, 0, 8, 13, 3,  12, 9, 7, 5, 10, 6, 1, 13, 0,  11, 7, 4, 9, 1,  10, 14, 3, 5, 12, 2,  15, 8, 6,
     1, 4,  11, 13, 12, 3, 7, 14, 10, 15, 6, 8, 0, 5,  9, 2, 6,  11, 13, 8, 1, 4, 10, 7,  9,  5, 0, 15, 14, 2,  3, 12},
    {13, 2,  8, 4, 6, 15, 11, 1, 10, 9, 3,  14, 5,  0, 12, 7, 1, 15, 13, 8, 10, 3,  7, 4,  12, 5,  6, 11, 0, 14, 9, 2,
     7,  11, 4, 1, 9, 12, 14, 2, 0,  6, 10, 13, 15, 3, 5,  8, 2, 1,  14, 7, 4,  10, 8, 13, 15, 12, 9, 0,  3, 5,  6, 11},
};

/// Permutes the bits of value: bit i of the result (from the most significant bit of an out_bits
/// wide result) is bit table[i] of the input (1 is the most significant bit of an in_bits wide input).
u64 permute(u64 value, const u8* table, s32 out_bits, s32 in_bits) noexcept {
    u64 result = 0;
    for (s32 i = 0; i < out_bits; ++i) {
        result = (result << 1) | ((value >> (in_bits - table[i])) & 1U);
    }
    return result;
}

/// The tables that the block function uses, made one time from the FIPS tables.
struct Tables {
    std::array<std::array<u64, 256>, 8> ip{};  ///< Initial permutation, one table for each input byte.
    std::array<std::array<u64, 256>, 8> fp{};  ///< Final permutation, one table for each input byte.
    std::array<std::array<u32, 64>, 8> sp{};   ///< S-box output after the permutation P.

    /// Makes all tables.
    Tables() noexcept {
        for (s32 byte = 0; byte < 8; ++byte) {
            for (u64 v = 0; v < 256; ++v) {
                const u64 input = v << (56 - 8 * byte);
                ip[static_cast<usize>(byte)][static_cast<usize>(v)] = permute(input, initial_permutation, 64, 64);
                fp[static_cast<usize>(byte)][static_cast<usize>(v)] = permute(input, final_permutation, 64, 64);
            }
        }
        for (s32 box = 0; box < 8; ++box) {
            for (u32 six = 0; six < 64; ++six) {
                const u32 row = ((six >> 4) & 2U) | (six & 1U);
                const u32 column = (six >> 1) & 0x0F;
                const u64 out = sboxes[box][row * 16 + column];
                const u64 placed = out << (28 - 4 * box);
                sp[static_cast<usize>(box)][six] = static_cast<u32>(permute(placed, permutation, 32, 32));
            }
        }
    }
};

/// Gives the tables, made at the first use.
const Tables& tables() noexcept {
    static const Tables instance;
    return instance;
}

/// Applies a byte-table permutation to a 64-bit value.
u64 apply(const std::array<std::array<u64, 256>, 8>& table, u64 value) noexcept {
    u64 result = 0;
    for (usize byte = 0; byte < 8; ++byte) {
        result |= table[byte][(value >> (56 - 8 * byte)) & 0xFF];
    }
    return result;
}

/// Reads 8 bytes as a big-endian u64.
u64 load(std::span<const u8, 8> block) noexcept {
    u64 value = 0;
    for (const u8 b : block) {
        value = (value << 8) | b;
    }
    return value;
}

/// Writes a u64 as 8 big-endian bytes.
DesBlock store(u64 value) noexcept {
    DesBlock block{};
    for (usize i = 0; i < 8; ++i) {
        block[i] = static_cast<u8>(value >> (56 - 8 * i));
    }
    return block;
}

/// The cipher function f of one round: expansion, key mix, S-boxes and P.
u32 feistel(u32 right, u64 round_key, const Tables& t) noexcept {
    // The expansion E: a 34-bit value with the last bit of R before R and the first bit after it.
    // Each S-box takes 6 consecutive bits of this value.
    const u64 wide = (static_cast<u64>(right & 1U) << 33) | (static_cast<u64>(right) << 1) | (right >> 31);
    u32 out = 0;
    for (s32 box = 0; box < 8; ++box) {
        const u64 six = ((wide >> (28 - 4 * box)) ^ (round_key >> (42 - 6 * box))) & 0x3F;
        out |= t.sp[static_cast<usize>(box)][static_cast<usize>(six)];
    }
    return out;
}

}  // namespace

/// Makes the round keys of an 8-byte key. The parity bits are ignored.
Des::Des(std::span<const u8, 8> key) noexcept {
    const u64 permuted = permute(load(key), permuted_choice1, 56, 64);
    u32 c = static_cast<u32>(permuted >> 28) & 0x0FFFFFFF;
    u32 d = static_cast<u32>(permuted) & 0x0FFFFFFF;
    for (usize round = 0; round < 16; ++round) {
        for (u8 r = 0; r < rotations[round]; ++r) {
            c = ((c << 1) | (c >> 27)) & 0x0FFFFFFF;
            d = ((d << 1) | (d >> 27)) & 0x0FFFFFFF;
        }
        const u64 cd = (static_cast<u64>(c) << 28) | d;
        round_keys_[round] = permute(cd, permuted_choice2, 48, 56);
    }
}

/// Runs the 16 rounds on a block, with the round keys in order (encrypt) or reversed (decrypt).
DesBlock Des::crypt(std::span<const u8, 8> block, bool decrypt) const noexcept {
    const Tables& t = tables();
    const u64 permuted = apply(t.ip, load(block));
    u32 left = static_cast<u32>(permuted >> 32);
    u32 right = static_cast<u32>(permuted);
    for (usize round = 0; round < 16; ++round) {
        const u64 key = round_keys_[decrypt ? 15 - round : round];
        const u32 next = left ^ feistel(right, key, t);
        left = right;
        right = next;
    }
    const u64 joined = (static_cast<u64>(right) << 32) | left;
    return store(apply(t.fp, joined));
}

/// Encrypts one block.
DesBlock Des::encrypt(std::span<const u8, 8> block) const noexcept {
    return crypt(block, false);
}

/// Decrypts one block.
DesBlock Des::decrypt(std::span<const u8, 8> block) const noexcept {
    return crypt(block, true);
}

/// Encrypts data in CBC mode in place, and leaves the last cipher block in iv.
void Des::encrypt_cbc(std::span<u8> data, DesBlock& iv) const noexcept {
    for (usize at = 0; at + 8 <= data.size(); at += 8) {
        DesBlock block{};
        for (usize i = 0; i < 8; ++i) {
            block[i] = static_cast<u8>(data[at + i] ^ iv[i]);
        }
        iv = encrypt(block);
        std::copy(iv.begin(), iv.end(), data.begin() + static_cast<std::ptrdiff_t>(at));
    }
}

/// Decrypts data in CBC mode in place, and leaves the last cipher block of the input in iv.
void Des::decrypt_cbc(std::span<u8> data, DesBlock& iv) const noexcept {
    for (usize at = 0; at + 8 <= data.size(); at += 8) {
        DesBlock cipher{};
        std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(at), 8, cipher.begin());
        const DesBlock plain = decrypt(cipher);
        for (usize i = 0; i < 8; ++i) {
            data[at + i] = static_cast<u8>(plain[i] ^ iv[i]);
        }
        iv = cipher;
    }
}

/// Calculates the DES retail MAC (ISO/IEC 9797-1, MAC algorithm 3, padding method 1).
DesBlock retail_mac(std::span<const u8, 16> key, std::span<const u8> data, const DesBlock& iv) noexcept {
    const Des first(key.subspan<0, 8>());
    const Des second(key.subspan<8, 8>());
    DesBlock chain = iv;
    for (usize at = 0; at < data.size() || at == 0; at += 8) {
        DesBlock block{};
        for (usize i = 0; i < 8 && at + i < data.size(); ++i) {
            block[i] = data[at + i];
        }
        for (usize i = 0; i < 8; ++i) {
            block[i] = static_cast<u8>(block[i] ^ chain[i]);
        }
        chain = first.encrypt(block);
        if (data.empty()) {
            break;
        }
    }
    return first.encrypt(second.decrypt(chain));
}

}  // namespace dc::minidisc
