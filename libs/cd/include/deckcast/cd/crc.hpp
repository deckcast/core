// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksums of CD data: CRC-32 of the audio (as in rip logs) and CRC-16 of the Q sub-channel and CD-TEXT.

#include <cstddef>
#include <cstdint>
#include <span>

namespace dc::cd {

/// Calculates a CRC-32 (ISO-HDLC: polynomial 04C11DB7h, reflected, the same as zlib and PKZIP) in parts.
class Crc32 {
public:
    /// Adds bytes to the checksum.
    void update(std::span<const std::uint8_t> data) noexcept;

    /// Gives the checksum of the bytes so far.
    [[nodiscard]] std::uint32_t value() const noexcept { return ~state_; }

private:
    std::uint32_t state_{0xFFFFFFFFU};
};

/// Calculates the CRC-32 of 16-bit stereo audio, without the samples that are zero (the "CRC without
/// null samples" of some rip logs). Each 16-bit sample that is not zero adds its two bytes.
class Crc32SkipZero {
public:
    /// Adds little-endian 16-bit samples to the checksum. An odd last byte is ignored.
    void update(std::span<const std::uint8_t> data) noexcept;

    /// Gives the checksum of the samples so far.
    [[nodiscard]] std::uint32_t value() const noexcept { return crc_.value(); }

private:
    Crc32 crc_;
};

/// Calculates the CRC-16 of the Q sub-channel and CD-TEXT packs: polynomial 1021h, initial value 0,
/// not reflected. The disc stores the inverted value, high byte first.
[[nodiscard]] std::uint16_t crc16_ccitt(std::span<const std::uint8_t> data) noexcept;

}  // namespace dc::cd
