// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksums of CD data: CRC-32 of the audio (as in rip logs), CRC-16 of the Q sub-channel and CD-TEXT, and
/// MD5 of the files of a DDP fileset.

#include <deckcast/base/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace dc::cd {

/// Calculates a CRC-32 (ISO-HDLC: polynomial 04C11DB7h, reflected, the same as zlib and PKZIP) in parts.
class Crc32 {
public:
    /// Starts a checksum.
    Crc32() noexcept = default;

    /// Continues a checksum from the value of the bytes before (value() of an earlier Crc32), so that a checksum can
    /// be calculated in parts without one object for all parts.
    explicit Crc32(u32 previous) noexcept : state_(~previous) {}

    /// Adds bytes to the checksum.
    void update(std::span<const u8> data) noexcept;

    /// Gives the checksum of the bytes so far.
    [[nodiscard]] u32 value() const noexcept { return ~state_; }

private:
    u32 state_{0xFFFFFFFFU};
};

/// Calculates the CRC-32 of 16-bit stereo audio, without the samples that are zero (the "CRC without
/// null samples" of some rip logs). Each 16-bit sample that is not zero adds its two bytes.
class Crc32SkipZero {
public:
    /// Adds little-endian 16-bit samples to the checksum. An odd last byte is ignored.
    void update(std::span<const u8> data) noexcept;

    /// Gives the checksum of the samples so far.
    [[nodiscard]] u32 value() const noexcept { return crc_.value(); }

private:
    Crc32 crc_;
};

/// Calculates the CRC-16 of the Q sub-channel and CD-TEXT packs: polynomial 1021h, initial value 0,
/// not reflected (the XMODEM CRC). The disc stores the inverted value, high byte first. Give the CRC of the bytes
/// before as crc to continue it, or another start value (FFFFh for the MFM sectors of floppy disks).
[[nodiscard]] u16 crc16_ccitt(std::span<const u8> data, u16 crc = 0) noexcept;

/// Calculates an MD5 digest (RFC 1321) in parts. MD5 is not secure against attacks: use it only to find
/// changed or damaged files.
class Md5 {
public:
    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept;

    /// Ends the digest and gives its 16 bytes. Call it one time, after the last update().
    [[nodiscard]] std::array<u8, 16> finish() noexcept;

    /// Ends the digest and gives it as 32 lower-case hexadecimal digits.
    [[nodiscard]] std::string finish_hex();

private:
    /// Processes one block of 64 bytes.
    void block(const u8* data) noexcept;

    std::array<u32, 4> state_{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U};
    std::array<u8, 64> buffer_{};
    u64 length_{0};
};

}  // namespace dc::cd
