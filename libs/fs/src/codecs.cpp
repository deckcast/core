// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "codecs.hpp"

#include <algorithm>
#include <array>
#include <cstring>

#if DC_FS_HAVE_ZLIB
#include <zlib.h>
#endif
#if DC_FS_HAVE_BZIP2
#include <bzlib.h>
#endif
#if DC_FS_HAVE_LZMA
#include <lzma.h>
#endif
#if DC_FS_HAVE_ZSTD
#include <zstd.h>
#endif

namespace dc::fs::detail {

namespace {

/// The error of damaged LZ4 data.
Error lz4_damaged() {
    return fail(ErrorCode::parse, "The LZ4 data is damaged");
}

/// The error of damaged LZO data.
Error lzo_damaged() {
    return fail(ErrorCode::parse, "The LZO data is damaged");
}

/// Copies a match byte by byte, so that a match can overlap the bytes that it makes.
void copy_match(u8* out, usize at, usize distance, usize length) noexcept {
    const u8* from = out + at - distance;
    u8* to = out + at;
    if (distance >= length) {
        std::memcpy(to, from, length);
        return;
    }
    for (usize i = 0; i < length; ++i) {
        to[i] = from[i];
    }
}

/// Reads 4 bytes as a u32 (host order), for the hash of the LZ4 encoder.
u32 read32(const u8* p) noexcept {
    u32 v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

/// Adds an LZ4 length extension: bytes of 255 and a last byte below 255.
void put_lz4_length(std::vector<u8>& out, usize n) {
    while (n >= 255) {
        out.push_back(255);
        n -= 255;
    }
    out.push_back(static_cast<u8>(n));
}

}  // namespace

/// Each sequence: a token (literal length, match length - 4), the literals, a 16-bit offset, the match.
Result<usize> lz4_decompress(std::span<const u8> in, std::span<u8> out) {
    usize i = 0;
    usize o = 0;
    while (i < in.size()) {
        const u8 token = in[i++];
        usize literals = token >> 4U;
        if (literals == 15) {
            u8 b = 0;
            do {
                if (i >= in.size()) {
                    return lz4_damaged();
                }
                b = in[i++];
                literals += b;
            } while (b == 255);
        }
        if (literals > in.size() - i || literals > out.size() - o) {
            return lz4_damaged();
        }
        std::memcpy(out.data() + o, in.data() + i, literals);
        i += literals;
        o += literals;
        if (i == in.size()) {
            break;  // The last sequence has only literals.
        }
        if (in.size() - i < 2) {
            return lz4_damaged();
        }
        const usize distance = in[i] | (usize{in[i + 1]} << 8U);
        i += 2;
        usize length = (token & 15U) + 4U;
        if ((token & 15U) == 15) {
            u8 b = 0;
            do {
                if (i >= in.size()) {
                    return lz4_damaged();
                }
                b = in[i++];
                length += b;
            } while (b == 255);
        }
        if (distance == 0 || distance > o || length > out.size() - o) {
            return lz4_damaged();
        }
        copy_match(out.data(), o, distance, length);
        o += length;
    }
    return o;
}

/// Greedy: a table of the last position of each 4-byte hash. The last 5 bytes are literals, and no match starts in
/// the last 12 bytes, as the block format requires.
std::vector<u8> lz4_compress(std::span<const u8> in) {
    std::vector<u8> out;
    out.reserve(in.size() + in.size() / 255 + 16);
    const usize n = in.size();
    constexpr usize kMinEnd = 12;
    constexpr usize kLastLiterals = 5;
    constexpr u32 kHashBits = 12;
    std::array<u32, usize{1} << kHashBits> table{};
    std::fill(table.begin(), table.end(), 0xFFFFFFFFU);
    usize anchor = 0;
    usize i = 0;
    const auto emit = [&](usize literal_end, usize distance, usize length) {
        const usize literals = literal_end - anchor;
        const usize match_code = length == 0 ? 0 : length - 4;
        u8 token = static_cast<u8>(std::min<usize>(literals, 15) << 4U);
        if (length != 0) {
            token = static_cast<u8>(token | std::min<usize>(match_code, 15));
        }
        out.push_back(token);
        if (literals >= 15) {
            put_lz4_length(out, literals - 15);
        }
        out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(anchor),
                   in.begin() + static_cast<std::ptrdiff_t>(literal_end));
        if (length != 0) {
            out.push_back(static_cast<u8>(distance));
            out.push_back(static_cast<u8>(distance >> 8U));
            if (match_code >= 15) {
                put_lz4_length(out, match_code - 15);
            }
        }
    };
    if (n > kMinEnd) {
        const usize match_limit = n - kLastLiterals;
        while (i + kMinEnd < n) {
            const u32 h = (read32(in.data() + i) * 2654435761U) >> (32U - kHashBits);
            const u32 candidate = table[h];
            table[h] = static_cast<u32>(i);
            if (candidate != 0xFFFFFFFFU && i - candidate <= 65535 &&
                read32(in.data() + candidate) == read32(in.data() + i)) {
                usize length = 4;
                while (i + length < match_limit && in[candidate + length] == in[i + length]) {
                    ++length;
                }
                emit(i, i - candidate, length);
                i += length;
                anchor = i;
                continue;
            }
            ++i;
        }
    }
    emit(n, 0, 0);
    return out;
}

/// The instruction forms of the kernel description: the state is the count of literals after the last instruction
/// (4 means 4 or more), and the first byte of the stream has its own rules.
Result<usize> lzo1x_decompress(std::span<const u8> in, std::span<u8> out) {
    usize i = 0;
    usize o = 0;
    u32 state = 0;
    bool rle = false;
    const auto byte = [&](u8& b) -> bool {
        if (i >= in.size()) {
            return false;
        }
        b = in[i++];
        return true;
    };
    // A long length: the bits of the instruction, or (zero bits) 2^bits - 1 + 255 for each zero byte + the next byte.
    const auto long_length = [&](usize bits, usize mask, usize& length) -> bool {
        if (bits != 0) {
            length = bits;
            return true;
        }
        usize zeros = 0;
        u8 b = 0;
        while (true) {
            if (!byte(b)) {
                return false;
            }
            if (b != 0) {
                break;
            }
            ++zeros;
            if (zeros > in.size()) {
                return false;
            }
        }
        length = mask + 255 * zeros + b;
        return true;
    };
    const auto literals = [&](usize n) -> bool {
        if (n > in.size() - i || n > out.size() - o) {
            return false;
        }
        std::memcpy(out.data() + o, in.data() + i, n);
        i += n;
        o += n;
        return true;
    };
    if (in.size() >= 5 && in[0] == 17) {
        rle = in[1] == 1;
        i = 2;
    }
    if (i < in.size() && in[i] > 17) {
        const usize n = in[i] - 17U;
        ++i;
        if (!literals(n)) {
            return lzo_damaged();
        }
        state = n >= 4 ? 4 : static_cast<u32>(n);
    }
    while (true) {
        u8 inst = 0;
        if (!byte(inst)) {
            return lzo_damaged();  // A stream ends with its end instruction.
        }
        usize distance = 0;
        usize length = 0;
        u32 next = 0;
        if (inst < 16) {
            if (state == 0) {
                usize n = 0;
                if (!long_length(inst & 15U, 15, n) || !literals(n + 3)) {
                    return lzo_damaged();
                }
                state = 4;
                continue;
            }
            u8 h = 0;
            if (!byte(h)) {
                return lzo_damaged();
            }
            next = inst & 3U;
            if (state < 4) {
                length = 2;
                distance = (usize{h} << 2U) + ((inst >> 2U) & 3U) + 1;
            } else {
                length = 3;
                distance = (usize{h} << 2U) + ((inst >> 2U) & 3U) + 2049;
            }
        } else if (inst < 32) {
            usize n = 0;
            u8 lo = 0;
            u8 hi = 0;
            if (!long_length(inst & 7U, 7, n) || !byte(lo) || !byte(hi)) {
                return lzo_damaged();
            }
            const usize v = lo | (usize{hi} << 8U);
            next = static_cast<u32>(v & 3U);
            distance = 16384 + (usize{inst & 8U} << 11U) + (v >> 2U);
            if (distance == 16384) {
                return o;  // The end of the stream.
            }
            if (rle && distance == 0xBFFF) {
                u8 x = 0;
                if (!byte(x)) {
                    return lzo_damaged();
                }
                const usize run = ((usize{x} << 3U) | (inst & 7U)) + 4;
                if (run > out.size() - o) {
                    return lzo_damaged();
                }
                std::memset(out.data() + o, 0, run);
                o += run;
                if (!literals(next)) {
                    return lzo_damaged();
                }
                state = next;
                continue;
            }
            length = n + 2;
        } else if (inst < 64) {
            usize n = 0;
            u8 lo = 0;
            u8 hi = 0;
            if (!long_length(inst & 31U, 31, n) || !byte(lo) || !byte(hi)) {
                return lzo_damaged();
            }
            const usize v = lo | (usize{hi} << 8U);
            next = static_cast<u32>(v & 3U);
            distance = (v >> 2U) + 1;
            length = n + 2;
        } else {
            u8 h = 0;
            if (!byte(h)) {
                return lzo_damaged();
            }
            length = inst < 128 ? 3U + ((inst >> 5U) & 1U) : 5U + ((inst >> 5U) & 3U);
            distance = (usize{h} << 3U) + ((inst >> 2U) & 7U) + 1;
            next = inst & 3U;
        }
        if (distance > o || length > out.size() - o) {
            return lzo_damaged();
        }
        copy_match(out.data(), o, distance, length);
        o += length;
        if (!literals(next)) {
            return lzo_damaged();
        }
        state = next;
    }
}

/// Gives true when zlib was found.
bool have_zlib() noexcept {
    return DC_FS_HAVE_ZLIB != 0;
}

/// Gives true when libbzip2 was found.
bool have_bzip2() noexcept {
    return DC_FS_HAVE_BZIP2 != 0;
}

/// One inflate call with the window bits of the wrapper.
Result<usize> inflate_block(std::span<const u8> in, std::span<u8> out, DeflateWrap wrap) {
#if DC_FS_HAVE_ZLIB
    if (wrap == DeflateWrap::any) {
        const bool zlib_header =
            in.size() >= 2 && (in[0] & 0x0FU) == 8 && (in[0] >> 4U) <= 7 && ((u32{in[0]} << 8U) | in[1]) % 31 == 0;
        wrap = zlib_header ? DeflateWrap::zlib : DeflateWrap::raw;
    }
    z_stream z{};
    if (inflateInit2(&z, wrap == DeflateWrap::raw ? -15 : 15) != Z_OK) {
        return fail(ErrorCode::internal, "Cannot start zlib");
    }
    z.next_in = const_cast<Bytef*>(in.data());
    z.avail_in = static_cast<uInt>(in.size());
    z.next_out = out.data();
    z.avail_out = static_cast<uInt>(out.size());
    const int r = inflate(&z, Z_FINISH);
    const usize written = out.size() - z.avail_out;
    inflateEnd(&z);
    if (r != Z_STREAM_END && !(r == Z_BUF_ERROR && z.avail_out == 0)) {
        return fail(ErrorCode::parse, "The deflate data is damaged");
    }
    return written;
#else
    (void)in;
    (void)out;
    (void)wrap;
    return fail(ErrorCode::unsupported, "This build has no zlib");
#endif
}

/// One deflate call with the window bits of the wrapper.
Result<std::vector<u8>> deflate_block(std::span<const u8> in, DeflateWrap wrap, int level) {
#if DC_FS_HAVE_ZLIB
    z_stream z{};
    if (deflateInit2(&z, std::clamp(level, 1, 9), Z_DEFLATED, wrap == DeflateWrap::raw ? -15 : 15, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK) {
        return fail(ErrorCode::internal, "Cannot start zlib");
    }
    std::vector<u8> out(deflateBound(&z, static_cast<uLong>(in.size())));
    z.next_in = const_cast<Bytef*>(in.data());
    z.avail_in = static_cast<uInt>(in.size());
    z.next_out = out.data();
    z.avail_out = static_cast<uInt>(out.size());
    const int r = deflate(&z, Z_FINISH);
    out.resize(out.size() - z.avail_out);
    deflateEnd(&z);
    if (r != Z_STREAM_END) {
        return fail(ErrorCode::internal, "zlib cannot compress the block");
    }
    return out;
#else
    (void)in;
    (void)wrap;
    (void)level;
    return fail(ErrorCode::unsupported, "This build has no zlib");
#endif
}

/// One call of the buffer interface of libbzip2.
Result<usize> bunzip2_block(std::span<const u8> in, std::span<u8> out) {
#if DC_FS_HAVE_BZIP2
    auto size = static_cast<unsigned int>(out.size());
    // libbzip2 does not change the source; its interface only has no const.
    char* source = const_cast<char*>(reinterpret_cast<const char*>(in.data()));
    if (BZ2_bzBuffToBuffDecompress(reinterpret_cast<char*>(out.data()), &size, source,
                                   static_cast<unsigned int>(in.size()), 0, 0) != BZ_OK) {
        return fail(ErrorCode::parse, "The bzip2 data is damaged");
    }
    return usize{size};
#else
    (void)in;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no bzip2");
#endif
}

/// The stream interface of libbzip2, with an output that grows.
Result<std::vector<u8>> bunzip2_any(std::span<const u8> in, usize limit) {
#if DC_FS_HAVE_BZIP2
    bz_stream z{};
    if (BZ2_bzDecompressInit(&z, 0, 0) != BZ_OK) {
        return fail(ErrorCode::internal, "Cannot start bzip2");
    }
    std::vector<u8> out(std::min<usize>(limit, std::max<usize>(in.size() * 4, usize{1} << 16U)));
    z.next_in = const_cast<char*>(reinterpret_cast<const char*>(in.data()));
    z.avail_in = static_cast<unsigned int>(in.size());
    usize done = 0;
    int r = BZ_OK;
    while (true) {
        if (done == out.size()) {
            if (out.size() >= limit) {
                r = BZ_DATA_ERROR;
                break;
            }
            out.resize(std::min(limit, out.size() * 2));
        }
        z.next_out = reinterpret_cast<char*>(out.data() + done);
        z.avail_out = static_cast<unsigned int>(out.size() - done);
        r = BZ2_bzDecompress(&z);
        done = out.size() - z.avail_out;
        if (r != BZ_OK || (z.avail_in == 0 && z.avail_out != 0)) {
            break;
        }
    }
    BZ2_bzDecompressEnd(&z);
    if (r != BZ_STREAM_END) {
        return fail(ErrorCode::parse, "The bzip2 data is damaged");
    }
    out.resize(done);
    return out;
#else
    (void)in;
    (void)limit;
    return fail(ErrorCode::unsupported, "This build has no bzip2");
#endif
}

/// One call of the buffer interface of libbzip2.
Result<std::vector<u8>> bzip2_block(std::span<const u8> in, int level) {
#if DC_FS_HAVE_BZIP2
    std::vector<u8> out(in.size() + in.size() / 100 + 600);
    auto size = static_cast<unsigned int>(out.size());
    char* source = const_cast<char*>(reinterpret_cast<const char*>(in.data()));
    if (BZ2_bzBuffToBuffCompress(reinterpret_cast<char*>(out.data()), &size, source,
                                 static_cast<unsigned int>(in.size()), std::clamp(level, 1, 9), 0, 0) != BZ_OK) {
        return fail(ErrorCode::internal, "bzip2 cannot compress the block");
    }
    out.resize(size);
    return out;
#else
    (void)in;
    (void)level;
    return fail(ErrorCode::unsupported, "This build has no bzip2");
#endif
}

#if DC_FS_HAVE_LZMA
namespace {

/// Runs a decoder that is ready over all input. Gives the bytes written. The stream closes in all cases.
Result<usize> run_lzma(lzma_stream& stream, std::span<const u8> in, std::span<u8> out) {
    stream.next_in = in.data();
    stream.avail_in = in.size();
    stream.next_out = out.data();
    stream.avail_out = out.size();
    const lzma_ret ret = lzma_code(&stream, LZMA_FINISH);
    const usize written = out.size() - stream.avail_out;
    const bool all_read = stream.avail_in == 0;
    lzma_end(&stream);
    // A raw stream without an end marker ends when the output is full. The decoder then waits for more space.
    if (ret != LZMA_STREAM_END && written != out.size() && !(ret == LZMA_OK && all_read)) {
        return fail(ErrorCode::parse, "The LZMA data is damaged");
    }
    return written;
}

}  // namespace
#endif

/// The decoder of liblzma that finds the format.
Result<usize> xz_decompress(std::span<const u8> in, std::span<u8> out) {
#if DC_FS_HAVE_LZMA
    lzma_stream stream = LZMA_STREAM_INIT;
    if (lzma_auto_decoder(&stream, u64{256} << 20U, 0) != LZMA_OK) {
        return fail(ErrorCode::internal, "Cannot start the LZMA decoder");
    }
    return run_lzma(stream, in, out);
#else
    (void)in;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no LZMA decoder");
#endif
}

/// The raw decoder of liblzma with one filter.
Result<usize> raw_lzma_decompress(std::span<const u8> in, std::span<u8> out, const RawLzma& options) {
#if DC_FS_HAVE_LZMA
    lzma_options_lzma o{};
    o.dict_size = std::max<u32>(options.dictionary, LZMA_DICT_SIZE_MIN);
    o.lc = options.lc;
    o.lp = options.lp;
    o.pb = options.pb;
    const std::array<lzma_filter, 2> filters{
        {{options.lzma2 ? LZMA_FILTER_LZMA2 : LZMA_FILTER_LZMA1, &o}, {LZMA_VLI_UNKNOWN, nullptr}}};
    lzma_stream stream = LZMA_STREAM_INIT;
    if (lzma_raw_decoder(&stream, filters.data()) != LZMA_OK) {
        lzma_end(&stream);
        return fail(ErrorCode::parse, "The LZMA parameters are not valid");
    }
    return run_lzma(stream, in, out);
#else
    (void)in;
    (void)out;
    (void)options;
    return fail(ErrorCode::unsupported, "This build has no LZMA decoder");
#endif
}

/// One call of the simple interface of libzstd.
Result<usize> zstd_decompress(std::span<const u8> in, std::span<u8> out) {
#if DC_FS_HAVE_ZSTD
    const usize n = ZSTD_decompress(out.data(), out.size(), in.data(), in.size());
    if (ZSTD_isError(n) != 0U) {
        return fail(ErrorCode::parse, "The zstd data is damaged");
    }
    return n;
#else
    (void)in;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no zstd decoder");
#endif
}

}  // namespace dc::fs::detail
