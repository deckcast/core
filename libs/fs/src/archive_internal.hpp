// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of the archive reader: the Macintosh formats (mac_archive.cpp), compound files (cfb_archive.cpp) and the
/// libarchive formats (archive.cpp).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/archive.hpp>

#include <filesystem>
#include <memory>
#include <span>

namespace dc::fs::detail {

/// Gives the date of POSIX seconds (since 1970-01-01 00:00), with an offset of 0. 0 gives no date.
[[nodiscard]] DateTime date_from_unix(s64 seconds);

/// Tells from the first bytes of a file (head) and its size whether it is a MacBinary, BinHex, AppleSingle or
/// AppleDouble file, and gives the format, or ArchiveFormat::unknown.
[[nodiscard]] ArchiveFormat sniff_mac_archive(std::span<const u8> head, u64 size);

/// Opens a MacBinary, BinHex, AppleSingle or AppleDouble file of the format that sniff_mac_archive() gave.
[[nodiscard]] Result<std::unique_ptr<Archive>> open_mac_archive(const std::filesystem::path& file, ArchiveFormat format,
                                                                const ArchiveOptions& options);

/// Tells if the first bytes of a file are the signature of a Compound File Binary file ([MS-CFB]).
[[nodiscard]] bool sniff_cfb(std::span<const u8> head) noexcept;

/// Opens a Compound File Binary file (an MSI package or an Office 97 to 2003 document): each storage is a folder and
/// each stream is a file.
[[nodiscard]] Result<std::unique_ptr<Archive>> open_cfb(const std::filesystem::path& file,
                                                        const ArchiveOptions& options);

/// Gives the CRC-16 of the XMODEM kind (polynomial 0x1021, start 0, no reflection) of bytes, from a start value.
[[nodiscard]] u16 crc16_xmodem(std::span<const u8> bytes, u16 crc = 0) noexcept;

}  // namespace dc::fs::detail
