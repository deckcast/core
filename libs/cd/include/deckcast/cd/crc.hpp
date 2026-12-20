// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksums of CD data: CRC-32 of the audio (as in rip logs), CRC-16 of the Q sub-channel and CD-TEXT, and
/// MD5 of the files of a DDP fileset.

#include <deckcast/base/hash.hpp>
#include <deckcast/base/types.hpp>

#include <span>

namespace dc::cd {

/// The CRC-32 of dc_base: ISO-HDLC, the same as zlib and PKZIP.
using dc::Crc32;

/// The CRC-16 of dc_base with polynomial 1021h. The Q sub-channel and CD-TEXT packs use it with start value 0, and the
/// disc stores the inverted value, high byte first.
using dc::crc16_ccitt;

/// The MD5 digest of dc_base, for the files of a DDP fileset.
using dc::Md5;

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

}  // namespace dc::cd
