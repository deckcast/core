// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The checksums of the readers and writers of file systems, archives and images. Each one uses a table of 256
/// entries. This file and deckcast/cd/crc.hpp are the only places in the library for CRC code: a reader or a writer
/// must not make its own copy.

#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>

#include <span>

namespace dc::fs::detail {

/// Gives the CRC-32 (ISO-HDLC: the CRC of zlib, PKZIP, GPT and UDIF) of bytes. Give the CRC of the bytes before as
/// crc to continue it.
[[nodiscard]] inline u32 crc32(std::span<const u8> bytes, u32 crc = 0) noexcept {
    cd::Crc32 c(crc);
    c.update(bytes);
    return c.value();
}

/// Gives the CRC-16 with polynomial 1021h, high bit first and no final XOR (XMODEM, CCITT), from a start value: 0
/// for MacBinary, BinHex and UDF; FFFFh for the MFM sectors of floppy disks.
[[nodiscard]] inline u16 crc16_ccitt(std::span<const u8> bytes, u16 crc = 0) noexcept {
    return cd::crc16_ccitt(bytes, crc);
}

/// Gives the CRC-16 with polynomial 8005h, low bit first and no final XOR (the ARC CRC), from a start value: 0 for
/// StuffIt; FFFFh for the group descriptors of ext4.
[[nodiscard]] u16 crc16_arc(std::span<const u8> bytes, u16 crc = 0) noexcept;

}  // namespace dc::fs::detail
