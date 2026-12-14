// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Apple disk images (UDIF, .dmg): a data fork of chunks, a property list (XML) with one "blkx" table ("mish") for
/// each partition, and a 512-byte trailer ("koly") at the end of the file. A table lists the chunks of its
/// partition in 512-byte sectors: zeros, raw data, or compressed data. The reader takes zero, free, raw, ADC, zlib,
/// bzip2, LZFSE and LZMA chunks. A chunk type that the build has no library for gives unsupported. The reader also
/// opens UDIF images in more than one segment (.dmgpart), older UDIF images with the table in a resource fork,
/// sparse images (.sparseimage), sparse bundles (.sparsebundle folders), Disk Copy 4.2 images (.image) and encrypted
/// images (AES-128 or AES-256, version 1 and 2 containers, with a password). The writer makes raw (UDRO), zlib (UDZO),
/// bzip2 (UDBZ), LZFSE (ULFO) or LZMA (ULMO) images with one table, encrypted with a password when the options have
/// one, and Disk Copy 4.2 images.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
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
    std::string password;                              ///< With a password, the image is encrypted (AES).
    u32 key_bits{256};                                 ///< The AES key of an encrypted image: 128 or 256 bits.
};

/// The options of open_dmg_source() and open_dmg().
struct DmgOpenOptions {
    std::string password;  ///< The password of an encrypted image.
};

/// Tells if a DMG file, a sparse image or a sparse bundle is encrypted, so that it needs a password.
[[nodiscard]] bool dmg_needs_password(const std::filesystem::path& dmg);

/// Tells if this build can open and write encrypted images (it has OpenSSL).
[[nodiscard]] bool dmg_encryption_available() noexcept;

/// Opens the 512-byte sectors of a DMG file, a sparse image, a sparse bundle folder or a Disk Copy 4.2 image. The other
/// segments of a segmented image (NAME.002.dmgpart and after) must be next to the first one. It fails with not_found
/// for a missing file or segment, with parse for a file without a usable table, with invalid_argument for an encrypted
/// image without its password or with a wrong password, and with unsupported for a build without the library that the
/// image needs.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_dmg_source(const std::filesystem::path& dmg,
                                                                   const DmgOpenOptions& options = {});

/// Opens a DMG file as a disc image: one Mode 1 track of 2048-byte sectors (four sectors of the DMG each), as a
/// CD-format image (.cdr in a DMG) or a Toast image has. The last 2048-byte sector gets zeros after the DMG ends.
/// It takes the same images and fails as open_dmg_source() does.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_dmg(const std::filesystem::path& dmg,
                                                          const DmgOpenOptions& options = {});

/// Writes the blocks of a source (512 bytes or a multiple of 512) as a DMG file with one table. A chunk of zeros is
/// stored as a zero chunk, and a chunk that the compression cannot make smaller is stored as it is. The file is
/// written under a temporary name and renamed at the end. The progress gives 0 to 1. It fails with invalid_argument
/// for a block size that is not a multiple of 512, with unsupported for a compression that the build does not have
/// (see dmg_compression_available()) or for a password in a build without OpenSSL, with io, and with conflict when
/// cancel becomes true. A password gives an encrypted image (a version 2 container) with an AES key of key_bits.
[[nodiscard]] Result<void> write_dmg(const std::filesystem::path& dmg, BlockSource& source,
                                     const DmgOptions& options = {}, const std::function<void(f64)>& progress = {},
                                     const std::atomic<bool>* cancel = nullptr);

/// Writes the user data of the first data track of a disc image as a DMG file. It fails with invalid_argument for
/// an image without a data track, and with the errors of write_dmg().
[[nodiscard]] Result<void> write_dmg(const std::filesystem::path& dmg, DiscImage& image, const DmgOptions& options = {},
                                     const std::function<void(f64)>& progress = {},
                                     const std::atomic<bool>* cancel = nullptr);

/// Gives the checksum of the data or the tags of a Disk Copy 4.2 image: for each big-endian 16-bit word, add it to
/// a 32-bit sum, then rotate the sum right by one bit.
[[nodiscard]] u32 diskcopy42_checksum(std::span<const u8> bytes) noexcept;

/// Writes the blocks of a source (512 bytes or a multiple of 512) as a Disk Copy 4.2 image (.image): the 84-byte
/// header with the name (at most 63 bytes) and the data checksum, then the data, without tags. The encoding and the
/// format byte follow the size: 400K and 800K GCR, 720K and 1440K MFM; other sizes get 0FFh and 22h. It fails with
/// invalid_argument for a block size that is not a multiple of 512 or more than 4 GiB of data, and with io.
[[nodiscard]] Result<void> write_diskcopy42(const std::filesystem::path& file, BlockSource& source,
                                            std::string_view name);

/// Expands Apple Data Compression (ADC) data into out. It fails with parse for data that does not fit in out or
/// that points before the start of out. Gives the bytes written.
[[nodiscard]] Result<usize> adc_decompress(std::span<const u8> in, std::span<u8> out);

/// Gives the CRC-32 (ISO-HDLC, as zlib) of the bytes, continued from crc.
[[nodiscard]] u32 crc32_of(std::span<const u8> bytes, u32 crc = 0) noexcept;

}  // namespace dc::fs
