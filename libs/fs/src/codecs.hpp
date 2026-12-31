// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The block codecs of the compressed image formats. LZ4 (block format) and LZO1X are written from their public
/// format descriptions (the LZ4 block format document and the LZO stream description of the Linux kernel). Deflate,
/// zlib and bzip2 use zlib and libbzip2 when the build has them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <vector>

namespace dc::fs::detail {

/// Expands an LZ4 block into out. It fails with parse for damaged data or data that does not fit. Gives the bytes
/// written.
[[nodiscard]] Result<usize> lz4_decompress(std::span<const u8> in, std::span<u8> out);

/// Compresses bytes into one LZ4 block (greedy matches with a hash table). Gives the block; it can be larger than the
/// input for data that does not compress.
[[nodiscard]] std::vector<u8> lz4_compress(std::span<const u8> in);

/// Expands an LZO1X stream (version 0, or version 1 with run-length codes) into out. It fails with parse for damaged
/// data or data that does not fit. Gives the bytes written.
[[nodiscard]] Result<usize> lzo1x_decompress(std::span<const u8> in, std::span<u8> out);

/// The wrapper of a deflate stream.
enum class DeflateWrap : u8 {
    raw,   ///< A deflate stream without a header (RFC 1951).
    zlib,  ///< A zlib stream (RFC 1950).
    any,   ///< Read: a zlib header when there is one, else a raw stream.
};

/// Tells if the build has zlib.
[[nodiscard]] bool have_zlib() noexcept;
/// Tells if the build has libbzip2.
[[nodiscard]] bool have_bzip2() noexcept;

/// Expands a deflate stream into out. Gives the bytes written. It fails with parse for damaged data and with
/// unsupported without zlib.
[[nodiscard]] Result<usize> inflate_block(std::span<const u8> in, std::span<u8> out, DeflateWrap wrap);

/// Compresses bytes as one deflate stream at a level from 1 to 9. It fails with unsupported without zlib.
[[nodiscard]] Result<std::vector<u8>> deflate_block(std::span<const u8> in, DeflateWrap wrap, int level);

/// Expands one bzip2 stream into out. Gives the bytes written. It fails with parse for damaged data and with
/// unsupported without libbzip2.
[[nodiscard]] Result<usize> bunzip2_block(std::span<const u8> in, std::span<u8> out);

/// Expands one bzip2 stream of any expanded size. It fails with parse for damaged data or more than limit bytes, and
/// with unsupported without libbzip2.
[[nodiscard]] Result<std::vector<u8>> bunzip2_any(std::span<const u8> in, usize limit);

/// Compresses bytes as one bzip2 stream with blocks of level * 100 kB (1 to 9).
[[nodiscard]] Result<std::vector<u8>> bzip2_block(std::span<const u8> in, int level);

/// Expands an LZMA file (.lzma) or an xz stream into out. Gives the bytes written.
[[nodiscard]] Result<usize> xz_decompress(std::span<const u8> in, std::span<u8> out);

/// The parameters of a raw LZMA stream, which has no header.
struct RawLzma {
    u32 lc{3};                ///< The literal context bits.
    u32 lp{0};                ///< The literal position bits.
    u32 pb{2};                ///< The position bits.
    u32 dictionary{1 << 16};  ///< The dictionary in bytes. A larger value than that of the writer is permitted.
    bool lzma2{false};        ///< An LZMA2 stream. It uses only the dictionary.
};

/// Expands a raw LZMA or LZMA2 stream into out. The stream can have an end marker or not. Gives the bytes written.
[[nodiscard]] Result<usize> raw_lzma_decompress(std::span<const u8> in, std::span<u8> out, const RawLzma& options);

/// Expands a Zstandard frame into out. Gives the bytes written.
[[nodiscard]] Result<usize> zstd_decompress(std::span<const u8> in, std::span<u8> out);

}  // namespace dc::fs::detail
