// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Compressed images: a disc image or a disk image in a container that compresses it. The readers give the bytes of
/// the image in the container as a BlockSource, with random access:
///
/// - CSO (CISO) version 1 and 2: blocks of deflate data, and LZ4 in version 2. ZSO (ZISO): blocks of LZ4 data.
/// - DAX: frames of 8192 bytes with zlib data, and version 2 for images of 4 GiB and more.
/// - JSO (JISO): blocks of LZO1X or zlib data.
/// - ISZ (UltraISO): chunks of zlib or bzip2 data, in one file or in segments (.isz, .i01, .i02, ...). An image with
///   a password (AES) gives unsupported.
/// - GZ (gzip): a reader keeps access points every 4 MiB, so that a read at random goes back to the nearest point.
/// - BZ2 (bzip2): each bzip2 block is found by its signature and is read alone.
/// - GCZ, WBFS, WIA, RVZ and the CISO of Nintendo discs (GameCube and Wii), and WUX (Wii U). They only leave out or
///   compress sectors. The partitions of a Wii or Wii U disc stay encrypted. A WIA or RVZ file keeps the
///   partitions of a Wii disc without their encryption: the reader makes the encryption again (it needs OpenSSL).
/// - CHD (MAME, version 5): hunks of deflate, LZMA, Zstandard, Huffman or FLAC data. A file that needs a parent file
///   gives unsupported.
/// - ZIP: the largest file of the archive (stored or deflate), with ZIP64.
///
/// Each format is written from public descriptions: the maxcso format notes for CSO, ZSO and DAX, the ISZ format
/// specification of EZB Systems, RFC 1951 and RFC 1952, the bzip2 format notes, and the ZIP application note
/// (APPNOTE.TXT). JSO has no published specification: the reader follows the community notes of its header and is
/// not tested with files of other programs.
///
/// GCZ, WBFS, WUX and the Nintendo CISO have no complete published specification. The readers of GCZ, WBFS, WIA and
/// CISO are tested with files of wit, and the reader of CHD with files of chdman. Both are black boxes. WIA and RVZ
/// follow the format description of Dolphin.
///
/// The writers make CSO (version 1 or 2), ZSO, DAX, GZ, BZ2 and ZIP files.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>

namespace dc::fs {

class BlockSource;
class DiscImage;

/// The compressed image formats.
enum class PackedFormat : u8 {
    unknown,        ///< Not a compressed image.
    cso,            ///< CSO or CISO (deflate; LZ4 also in version 2).
    zso,            ///< ZSO or ZISO (LZ4).
    jso,            ///< JSO or JISO (LZO1X or zlib).
    dax,            ///< DAX (zlib frames of 8192 bytes).
    isz,            ///< ISZ of UltraISO (zlib or bzip2 chunks).
    gzip,           ///< A gzip file (.gz).
    bzip2,          ///< A bzip2 file (.bz2).
    zip,            ///< A ZIP archive: its largest file.
    gcz,            ///< GCZ of Dolphin (GameCube and Wii): zlib blocks.
    wbfs,           ///< A WBFS file with one GameCube or Wii disc, also in parts (.wbfs, .wbf1, ...).
    nintendo_ciso,  ///< The CISO of GameCube and Wii discs: a map of the blocks that the file has.
    wux,            ///< WUX (Wii U): each different sector one time.
    wia,            ///< WIA of wit (GameCube and Wii).
    rvz,            ///< RVZ of Dolphin (GameCube and Wii).
    chd,            ///< CHD version 5 of MAME: a DVD or a hard disk. open_disc_image() opens a CD or a GD-ROM.
};

/// Gives the name of a format, for example "CSO".
[[nodiscard]] const char* to_string(PackedFormat format) noexcept;

/// Gives the format of a file from its first bytes. A file without a known signature gives unknown.
[[nodiscard]] PackedFormat detect_packed_format(const std::filesystem::path& file);

/// The facts of an open compressed image.
struct PackedInfo {
    PackedFormat format{PackedFormat::unknown};  ///< The format.
    u64 size{0};                                 ///< The bytes of the image in the container.
    u32 block_bytes{0};                          ///< The block or chunk size of the container (0 for GZ).
    std::filesystem::path inner_name;            ///< The name of the image in a ZIP or GZ file, when it has one.
};

/// Opens a compressed image. The source has 2048-byte blocks when the size of the image is a multiple of 2048,
/// 2352-byte blocks for a raw CD image, else 512-byte blocks; the last block gets zeros after the end of the image. It
/// fails with not_found for a missing file, with parse for a damaged or unknown file, and with unsupported for an
/// encrypted image or a compression that the build does not have.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_packed_source(const std::filesystem::path& file);

/// Gives the facts of a source of open_packed_source(), or nullptr for another source.
[[nodiscard]] const PackedInfo* packed_info(const BlockSource& source) noexcept;

/// Opens a compressed image as a disc image: a raw CD image (2352-byte sectors with the sync pattern) is one track of
/// its mode, and other images are one Mode 1 track of 2048-byte sectors.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_packed_image(const std::filesystem::path& file);

/// The options of write_packed_image().
struct PackOptions {
    PackedFormat format{PackedFormat::cso};  ///< cso, zso, dax, gzip, bzip2 or zip.
    u32 block_bytes{2048};  ///< The block size of CSO and ZSO: 2048 to 1 MiB, a power of 2. DAX always has 8192.
    int level{9};           ///< The level of deflate and bzip2, 1 to 9.
    u8 cso_version{1};      ///< CSO: 1 (deflate) or 2 (the smaller of deflate and LZ4 for each block).
    std::filesystem::path inner_name;  ///< The name of the image in a ZIP or GZ file. Empty: the output name
                                       ///< without its last extension.
};

/// Writes the bytes of a source as a compressed image. The file is written under a temporary name and renamed at the
/// end. The progress gives 0 to 1. It fails with invalid_argument for a format that cannot be written or a block size
/// that is not permitted, with unsupported for a compression that the build does not have, with io, and with conflict
/// when cancel becomes true.
[[nodiscard]] Result<void> write_packed_image(const std::filesystem::path& file, BlockSource& source,
                                              const PackOptions& options, const std::function<void(f64)>& progress = {},
                                              const std::atomic<bool>* cancel = nullptr);

/// Writes the 2048-byte user data of the first data track of a disc image as a compressed image. It fails with
/// invalid_argument for an image without a data track, and with the errors of the other write_packed_image().
[[nodiscard]] Result<void> write_packed_image(const std::filesystem::path& file, DiscImage& image,
                                              const PackOptions& options, const std::function<void(f64)>& progress = {},
                                              const std::atomic<bool>* cancel = nullptr);

/// Opens a source of bytes as a disc image, as open_packed_image() does: a raw CD image is one track of its mode,
/// and other bytes are one Mode 1 track of 2048-byte sectors (with zeros after the end). The virtual disk and
/// compressed image readers use it. file names the source in the image.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> disc_image_of_source(std::shared_ptr<BlockSource> source,
                                                                      const std::filesystem::path& file);

}  // namespace dc::fs
