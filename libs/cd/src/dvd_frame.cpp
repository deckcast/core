// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_order.hpp>
#include <deckcast/cd/dvd_frame.hpp>

#include <algorithm>
#include <array>
#include <bit>

namespace dc::cd {

using endian::be24;
using endian::be32;

namespace {

constexpr usize sector_size = 2048;
constexpr usize edc_at = dvd_frame_bytes - 4;  ///< The offset of the EDC in a frame.
constexpr usize scramble_at = 12;              ///< The offset of the first scrambled byte.
constexpr usize data_at = 6;                   ///< The offset of the data. A DVD has its data at 12.
constexpr usize seed_bits = 15;                ///< The bits of a scramble value.
constexpr usize clear_bytes = scramble_at - data_at;

/// Makes the table of the CRC, for one byte at a time from the high bit.
constexpr std::array<u32, 256> make_edc_table() noexcept {
    std::array<u32, 256> table{};
    for (u32 i = 0; i < 256; ++i) {
        u32 value = i << 24U;
        for (int bit = 0; bit < 8; ++bit) {
            value = (value << 1U) ^ ((value & 0x80000000U) != 0 ? 0x80000011U : 0U);
        }
        table[i] = value;
    }
    return table;
}

constexpr auto edc_table = make_edc_table();

using Scramble = std::array<u8, sector_size>;

/// Makes the scramble bytes of a value: a shift register of 15 bits with feedback from the bits 14 and 10. Each output
/// bit is bit 14, and the high bit of a byte comes first.
/// @param seed  The first value of the register.
Scramble make_scramble(u32 seed) noexcept {
    Scramble out;
    u32 state = seed;
    for (u8& byte : out) {
        u32 value = 0;
        for (int bit = 0; bit < 8; ++bit) {
            const u32 high = (state >> 14U) & 1U;
            value = (value << 1U) | high;
            state = ((state << 1U) | (high ^ ((state >> 10U) & 1U))) & 0x7FFFU;
        }
        byte = static_cast<u8>(value);
    }
    return out;
}

/// Finds a scramble value from its effect on the EDC. The register and the CRC are linear: the effect of a value is the
/// XOR of the effects of its bits. So 15 equations give the value, and a search of 32767 values is not necessary.
class SeedSolver {
public:
    /// Calculates the effect of each bit and puts the 15 effects in echelon form: each has its own highest bit.
    SeedSolver() noexcept {
        for (usize i = 0; i < seed_bits; ++i) {
            std::array<u8, edc_at> frame{};
            const auto scramble = make_scramble(1U << i);
            std::copy(scramble.begin(), scramble.end(), frame.begin() + scramble_at);
            Row row{dvd_edc(frame), 1U << i};
            for (usize j = 0; j < i; ++j) {
                reduce(row, rows_[j]);
            }
            rows_[i] = row;
        }
    }

    /// Gives the scramble value.
    /// @param effect  The EDC of the scrambled frame XOR the EDC in the frame.
    /// @param seed    Receives the value.
    /// @return False when no value has this effect.
    [[nodiscard]] bool solve(u32 effect, u32& seed) const noexcept {
        Row row{effect, 0};
        for (const auto& pivot : rows_) {
            reduce(row, pivot);
        }
        seed = row.seed;
        return row.effect == 0;
    }

private:
    /// An effect on the EDC, and the value that makes it.
    struct Row {
        u32 effect{0};
        u32 seed{0};
    };

    /// Removes the highest bit of the pivot from a row.
    static void reduce(Row& row, const Row& pivot) noexcept {
        if (pivot.effect != 0 && (row.effect & std::bit_floor(pivot.effect)) != 0) {
            row.effect ^= pivot.effect;
            row.seed ^= pivot.seed;
        }
    }

    std::array<Row, seed_bits> rows_{};
};

/// Gives the XOR of the EDC of the frame bytes and the EDC that the frame has.
u32 edc_effect(std::span<const u8> frame) noexcept {
    return dvd_edc(frame.first(edc_at)) ^ be32(frame, edc_at);
}

}  // namespace

/// Reads the layer bit and the sector number.
DvdFrameId parse_dvd_frame_id(std::span<const u8> frame) noexcept {
    return {(frame[0] & 1U) != 0, be24(frame, 1)};
}

/// Calculates the CRC one byte at a time.
u32 dvd_edc(std::span<const u8> data) noexcept {
    u32 value = 0;
    for (const u8 byte : data) {
        value = (value << 8U) ^ edc_table[(value >> 24U) ^ byte];
    }
    return value;
}

/// Finds the scramble value from the first frame. The other frames agree when they have the same effect on the EDC.
bool decode_nintendo_block(std::span<const u8> frames, std::span<u8> data) noexcept {
    static const SeedSolver solver;
    if (frames.size() < dvd_block_frames * dvd_frame_bytes || data.size() < dvd_block_frames * sector_size) {
        return false;
    }
    const u32 effect = edc_effect(frames.first(dvd_frame_bytes));
    u32 seed = 0;
    if (!solver.solve(effect, seed)) {
        return false;
    }
    for (usize i = 1; i < dvd_block_frames; ++i) {
        if (edc_effect(frames.subspan(i * dvd_frame_bytes, dvd_frame_bytes)) != effect) {
            return false;
        }
    }
    const auto scramble = make_scramble(seed);
    for (usize i = 0; i < dvd_block_frames; ++i) {
        const u8* in = frames.data() + i * dvd_frame_bytes + data_at;
        u8* out = data.data() + i * sector_size;
        // The first six bytes of the data are before the scrambled part.
        std::copy_n(in, clear_bytes, out);
        for (usize j = clear_bytes; j < sector_size; ++j) {
            out[j] = in[j] ^ scramble[j - clear_bytes];
        }
    }
    return true;
}

}  // namespace dc::cd
