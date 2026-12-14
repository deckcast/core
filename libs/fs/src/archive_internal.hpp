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
#include <string>
#include <vector>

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

/// Gives the date of a Macintosh time (seconds since 1904-01-01, local time). 0 gives no date.
[[nodiscard]] DateTime mac_date(u32 seconds);

/// Gives the name of a Macintosh file as one part of a path: Mac Roman to UTF-8, "/" to ":".
[[nodiscard]] std::string mac_name(std::span<const u8> bytes);

/// Gives the four Finder characters of a type or a creator.
[[nodiscard]] std::string four_cc(const u8* p);

/// Tells if the first bytes of a file are the start of a StuffIt archive (1.5 to 4, or 5 and later).
[[nodiscard]] bool sniff_stuffit(std::span<const u8> head) noexcept;

/// Opens a StuffIt archive that starts at a byte offset of a file (128 for an archive in a MacBinary file) and has at
/// most size bytes.
[[nodiscard]] Result<std::unique_ptr<Archive>> open_stuffit(const std::filesystem::path& file, u64 offset, u64 size,
                                                            const ArchiveOptions& options);

/// Tells if a file is a MacBinary file whose data fork is a StuffIt archive, and gives the place of the data fork.
[[nodiscard]] bool macbinary_stuffit(std::span<const u8> head, u64 size, u64& start, u64& length) noexcept;

/// Opens a StuffIt archive that is in memory (for example the data fork of a BinHex file).
[[nodiscard]] Result<std::unique_ptr<Archive>> open_stuffit(std::vector<u8> bytes, const ArchiveOptions& options);

/// Tells if the first bytes of a file are the superblock of a SquashFS 4 image.
[[nodiscard]] bool sniff_squashfs(std::span<const u8> head) noexcept;

/// Opens a SquashFS 4.0 image: its folders, files, symbolic links and special files.
[[nodiscard]] Result<std::unique_ptr<Archive>> open_squashfs(const std::filesystem::path& file,
                                                             const ArchiveOptions& options);

/// Tells if the first bytes of a file are the ITSF header of a CHM file (version 2 or 3).
[[nodiscard]] bool sniff_chm(std::span<const u8> head) noexcept;

/// Opens a CHM file (Microsoft Compiled HTML Help): the files of its directory, uncompressed or LZX compressed.
[[nodiscard]] Result<std::unique_ptr<Archive>> open_chm(const std::filesystem::path& file,
                                                        const ArchiveOptions& options);

/// Tells if the first bytes of a file are the main header of an ARJ archive (the header id and a correct CRC).
[[nodiscard]] bool sniff_arj(std::span<const u8> head) noexcept;

/// Tells if the first bytes of a file are an ARJ self-extracting program: "MZ" and "aRJsfX" in the first 1000 bytes.
[[nodiscard]] bool arj_sfx(std::span<const u8> head) noexcept;

/// Opens an ARJ archive, also a self-extracting one: stored files and files of methods 1 to 4.
[[nodiscard]] Result<std::unique_ptr<Archive>> open_arj(const std::filesystem::path& file,
                                                        const ArchiveOptions& options);

/// Gives the CRC-16 of the XMODEM kind (polynomial 0x1021, start 0, no reflection) of bytes, from a start value.
[[nodiscard]] u16 crc16_xmodem(std::span<const u8> bytes, u16 crc = 0) noexcept;

}  // namespace dc::fs::detail
