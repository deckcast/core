// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Apple disk images (UDIF, .dmg): a data fork of chunks, a property list (XML) with one "blkx" table ("mish") for
/// each partition, and a 512-byte trailer ("koly") at the end of the file. A table lists the chunks of its
/// partition in 512-byte sectors: zeros, raw data, or compressed data. The reader takes zero, free, raw, ADC, zlib,
/// bzip2, LZFSE and LZMA chunks. A chunk type that the build has no library for gives unsupported. The writer
/// makes raw (UDRO), zlib (UDZO), bzip2 (UDBZ), LZFSE (ULFO) or LZMA (ULMO) images with one table.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace dc::fs {

class BlockSource;

/// The chunk type of a DMG table.
enum DmgChunkType : u32 {
    kDmgZero = 0x00000000,        ///< Zeros, with no data in the file.
    kDmgRaw = 0x00000001,         ///< Data as it is.
    kDmgFree = 0x00000002,        ///< Free space: zeros.
    kDmgAdc = 0x80000004,         ///< Apple Data Compression.
    kDmgZlib = 0x80000005,        ///< zlib (deflate).
    kDmgBzip2 = 0x80000006,       ///< bzip2.
    kDmgLzfse = 0x80000007,       ///< LZFSE.
    kDmgLzma = 0x80000008,        ///< LZMA (xz).
    kDmgComment = 0x7FFFFFFE,     ///< A comment: no sectors.
    kDmgTerminator = 0xFFFFFFFF,  ///< The end of a table.
};

/// How write_dmg() stores the chunks.
enum class DmgCompression : u8 {
    raw,    ///< UDRO: data as it is.
    zlib,   ///< UDZO: zlib.
    bzip2,  ///< UDBZ: bzip2.
    lzfse,  ///< ULFO: LZFSE.
    lzma,   ///< ULMO: LZMA in an xz stream.
};

/// Tells if this build can read and write chunks of a compression.
[[nodiscard]] bool dmg_compression_available(DmgCompression compression) noexcept;

/// The options of write_dmg().
struct DmgOptions {
    DmgCompression compression{DmgCompression::zlib};  ///< The compression of the chunks.
    u32 chunk_sectors{2048};                           ///< The 512-byte sectors of a chunk (1 MiB).
};

/// Opens the 512-byte sectors of a DMG file. It fails with not_found for a missing file, with parse for a file
/// without a "koly" trailer or a usable table, and with unsupported for an encrypted or sparse image.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_dmg_source(const std::filesystem::path& dmg);

/// Opens a DMG file as a disc image: one Mode 1 track of 2048-byte sectors (four sectors of the DMG each), as a
/// CD-format image (.cdr in a DMG) or a Toast image has. The last 2048-byte sector gets zeros after the DMG ends.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_dmg(const std::filesystem::path& dmg);

/// Writes the blocks of a source (512 bytes or a multiple of 512) as a DMG file with one table. A chunk of zeros is
/// stored as a zero chunk, and a chunk that the compression cannot make smaller is stored as it is. The file is
/// written under a temporary name and renamed at the end. The progress gives 0 to 1. It fails with invalid_argument
/// for a block size that is not a multiple of 512, with unsupported for a compression that the build does not have
/// (see dmg_compression_available()), with io, and with conflict when cancel becomes true.
[[nodiscard]] Result<void> write_dmg(const std::filesystem::path& dmg, BlockSource& source,
                                     const DmgOptions& options = {}, const std::function<void(f64)>& progress = {},
                                     const std::atomic<bool>* cancel = nullptr);

/// Writes the user data of the first data track of a disc image as a DMG file. It fails with invalid_argument for
/// an image without a data track, and with the errors of write_dmg().
[[nodiscard]] Result<void> write_dmg(const std::filesystem::path& dmg, DiscImage& image, const DmgOptions& options = {},
                                     const std::function<void(f64)>& progress = {},
                                     const std::atomic<bool>* cancel = nullptr);

/// Expands Apple Data Compression (ADC) data into out. It fails with parse for data that does not fit in out or
/// that points before the start of out. Gives the bytes written.
[[nodiscard]] Result<usize> adc_decompress(std::span<const u8> in, std::span<u8> out);

/// Gives the CRC-32 (ISO-HDLC, as zlib) of the bytes, continued from crc.
[[nodiscard]] u32 crc32_of(std::span<const u8> bytes, u32 crc = 0) noexcept;

}  // namespace dc::fs
