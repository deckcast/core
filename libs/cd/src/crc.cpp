// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/crc.hpp>

#include <array>

namespace dc::cd {

namespace {

/// Makes the table of the reflected CRC-32 for one byte at a time.
constexpr std::array<std::uint32_t, 256> make_crc32_table() noexcept {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
        }
        table[i] = c;
    }
    return table;
}

/// Makes the table of the CRC-16 (polynomial 1021h) for one byte at a time.
constexpr std::array<std::uint16_t, 256> make_crc16_table() noexcept {
    std::array<std::uint16_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i << 8U;
        for (int k = 0; k < 8; ++k) {
            c = (c & 0x8000U) != 0 ? (c << 1U) ^ 0x1021U : c << 1U;
        }
        table[i] = static_cast<std::uint16_t>(c);
    }
    return table;
}

constexpr auto crc32_table = make_crc32_table();
constexpr auto crc16_table = make_crc16_table();

}  // namespace

/// Adds bytes to the checksum.
void Crc32::update(std::span<const std::uint8_t> data) noexcept {
    std::uint32_t c = state_;
    for (const std::uint8_t b : data) {
        c = crc32_table[(c ^ b) & 0xFFU] ^ (c >> 8U);
    }
    state_ = c;
}

/// Adds the samples that are not zero.
void Crc32SkipZero::update(std::span<const std::uint8_t> data) noexcept {
    for (std::size_t i = 0; i + 1 < data.size(); i += 2) {
        if (data[i] != 0 || data[i + 1] != 0) {
            crc_.update(data.subspan(i, 2));
        }
    }
}

/// Calculates the CRC-16 of the Q sub-channel and CD-TEXT packs.
std::uint16_t crc16_ccitt(std::span<const std::uint8_t> data) noexcept {
    std::uint32_t c = 0;
    for (const std::uint8_t b : data) {
        c = (c << 8U) ^ crc16_table[((c >> 8U) ^ b) & 0xFFU];
    }
    return static_cast<std::uint16_t>(c);
}

}  // namespace dc::cd
