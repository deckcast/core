// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/dmg.hpp>

#include "dmg_store.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

#if DC_FS_HAVE_ZLIB
#include <zlib.h>
#endif
#if DC_FS_HAVE_BZIP2
#include <bzlib.h>
#endif
#if DC_FS_HAVE_LZMA
#include <lzma.h>
#endif
#if DC_FS_HAVE_LZFSE
#if defined(DC_LZFSE_APPLE)
#include <compression.h>
#else
#include <lzfse.h>
#endif
#endif

namespace dc::fs {

namespace {

constexpr u32 kSector = 512;
constexpr usize kKolyBytes = 512;

/// Reads a big-endian value of n bytes.
u64 get_be(const u8* p, usize n) noexcept {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v = (v << 8U) | p[i];
    }
    return v;
}

/// Writes a big-endian value of n bytes.
void put_be(u8* p, u64 v, usize n) noexcept {
    for (usize i = 0; i < n; ++i) {
        p[n - 1 - i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Expands a bzip2 chunk into out, which has the size of the expanded chunk.
Result<void> expand_bzip2(std::span<u8> in, std::span<u8> out) {
#if DC_FS_HAVE_BZIP2
    auto size = static_cast<unsigned int>(out.size());
    if (BZ2_bzBuffToBuffDecompress(reinterpret_cast<char*>(out.data()), &size, reinterpret_cast<char*>(in.data()),
                                   static_cast<unsigned int>(in.size()), 0, 0) != BZ_OK) {
        return fail(ErrorCode::parse, "A bzip2 chunk of the DMG image is damaged");
    }
    return {};
#else
    (void)in;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no bzip2 for the DMG image");
#endif
}

/// Expands an LZMA chunk (an xz stream, or an LZMA stream of the older .lzma form) into out.
Result<void> expand_lzma(std::span<const u8> in, std::span<u8> out) {
#if DC_FS_HAVE_LZMA
    lzma_stream stream = LZMA_STREAM_INIT;
    if (lzma_auto_decoder(&stream, UINT64_MAX, 0) != LZMA_OK) {
        return fail(ErrorCode::io, "Cannot start the LZMA decoder");
    }
    stream.next_in = in.data();
    stream.avail_in = in.size();
    stream.next_out = out.data();
    stream.avail_out = out.size();
    lzma_ret ret = lzma_code(&stream, LZMA_FINISH);
    const usize written = out.size() - stream.avail_out;
    lzma_end(&stream);
    if ((ret != LZMA_STREAM_END && ret != LZMA_OK) || written != out.size()) {
        return fail(ErrorCode::parse, "An LZMA chunk of the DMG image is damaged");
    }
    return {};
#else
    (void)in;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no LZMA for the DMG image");
#endif
}

/// Expands an LZFSE chunk into out.
Result<void> expand_lzfse(std::span<const u8> in, std::span<u8> out) {
#if DC_FS_HAVE_LZFSE
    // One byte more than the chunk: a result of the full buffer would hide data that does not fit.
    std::vector<u8> buffer(out.size() + 1);
#if defined(DC_LZFSE_APPLE)
    const usize n =
        compression_decode_buffer(buffer.data(), buffer.size(), in.data(), in.size(), nullptr, COMPRESSION_LZFSE);
#else
    const usize n = lzfse_decode_buffer(buffer.data(), buffer.size(), in.data(), in.size(), nullptr);
#endif
    if (n != out.size()) {
        return fail(ErrorCode::parse, "An LZFSE chunk of the DMG image is damaged");
    }
    std::memcpy(out.data(), buffer.data(), n);
    return {};
#else
    (void)in;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no LZFSE for the DMG image");
#endif
}

/// Compresses a chunk with the compression into packed. Gives the chunk type, or kDmgRaw when the compression
/// fails or does not make the chunk smaller.
u32 pack_chunk(DmgCompression compression, std::span<const u8> in, std::vector<u8>& packed) {
    usize size = 0;
    u32 type = kDmgRaw;
    switch (compression) {
        case DmgCompression::raw: return kDmgRaw;
        case DmgCompression::zlib: {
#if DC_FS_HAVE_ZLIB
            uLongf n = compressBound(static_cast<uLong>(in.size()));
            packed.resize(n);
            if (compress2(packed.data(), &n, in.data(), static_cast<uLong>(in.size()), Z_DEFAULT_COMPRESSION) == Z_OK) {
                size = n;
                type = kDmgZlib;
            }
#endif
            break;
        }
        case DmgCompression::bzip2: {
#if DC_FS_HAVE_BZIP2
            auto n = static_cast<unsigned int>(in.size() + in.size() / 100 + 600);
            packed.resize(n);
            // bzip2 does not change the source; its interface only has no const.
            char* source = const_cast<char*>(reinterpret_cast<const char*>(in.data()));
            if (BZ2_bzBuffToBuffCompress(reinterpret_cast<char*>(packed.data()), &n, source,
                                         static_cast<unsigned int>(in.size()), 9, 0, 0) == BZ_OK) {
                size = n;
                type = kDmgBzip2;
            }
#endif
            break;
        }
        case DmgCompression::lzfse: {
#if DC_FS_HAVE_LZFSE
            packed.resize(in.size());
#if defined(DC_LZFSE_APPLE)
            size = compression_encode_buffer(packed.data(), packed.size(), in.data(), in.size(), nullptr,
                                             COMPRESSION_LZFSE);
#else
            size = lzfse_encode_buffer(packed.data(), packed.size(), in.data(), in.size(), nullptr);
#endif
            type = kDmgLzfse;
#endif
            break;
        }
        case DmgCompression::lzma: {
#if DC_FS_HAVE_LZMA
            packed.resize(lzma_stream_buffer_bound(in.size()));
            usize n = 0;
            if (lzma_easy_buffer_encode(6, LZMA_CHECK_CRC32, nullptr, in.data(), in.size(), packed.data(), &n,
                                        packed.size()) == LZMA_OK) {
                size = n;
                type = kDmgLzma;
            }
#endif
            break;
        }
    }
    if (size == 0 || size >= in.size()) {
        return kDmgRaw;
    }
    packed.resize(size);
    return type;
}

/// Gives the value of a base64 character, or -1 for a character that base64 skips.
int base64_value(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

/// Decodes base64 text. White space and '=' are skipped.
std::vector<u8> base64_decode(std::string_view text) {
    std::vector<u8> out;
    u32 bits = 0;
    int count = 0;
    for (const char c : text) {
        const int v = base64_value(c);
        if (v < 0) {
            continue;
        }
        bits = (bits << 6U) | static_cast<u32>(v);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out.push_back(static_cast<u8>(bits >> static_cast<u32>(count)));
        }
    }
    return out;
}

/// Encodes bytes as base64 text in lines of 52 characters, with tabs before each line as Apple writes them.
std::string base64_encode(std::span<const u8> bytes) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string flat;
    for (usize i = 0; i < bytes.size(); i += 3) {
        const u32 b0 = bytes[i];
        const u32 b1 = i + 1 < bytes.size() ? bytes[i + 1] : 0;
        const u32 b2 = i + 2 < bytes.size() ? bytes[i + 2] : 0;
        const u32 v = (b0 << 16U) | (b1 << 8U) | b2;
        flat += kAlphabet[(v >> 18U) & 63U];
        flat += kAlphabet[(v >> 12U) & 63U];
        flat += i + 1 < bytes.size() ? kAlphabet[(v >> 6U) & 63U] : '=';
        flat += i + 2 < bytes.size() ? kAlphabet[v & 63U] : '=';
    }
    std::string out;
    for (usize i = 0; i < flat.size(); i += 52) {
        out += "\t\t\t\t";
        out += flat.substr(i, 52);
        out += "\n";
    }
    return out;
}

/// One chunk of a table, with its sectors from the start of the image and its bytes from the start of the data
/// stream (the data forks of the segments one after the other).
struct Chunk {
    u32 type{0};     ///< The DmgChunkType.
    u64 sector{0};   ///< The first sector.
    u64 sectors{0};  ///< The sectors.
    u64 offset{0};   ///< The byte offset of the stored data in the file.
    u64 length{0};   ///< The stored bytes.
};

/// The 512-byte sectors of a DMG file, read chunk by chunk. The last chunk that was expanded stays in memory.
class DmgSource final : public BlockSource {
public:
    /// Keeps the data stream and the chunks, in order of their sectors.
    DmgSource(std::shared_ptr<dmg::ByteStore> data, std::vector<Chunk> chunks, u64 sectors)
        : data_(std::move(data)), chunks_(std::move(chunks)), sectors_(sectors) {}

    /// Gives 512.
    [[nodiscard]] u32 block_size() const noexcept override { return kSector; }
    /// Gives the sectors of the image.
    [[nodiscard]] u64 block_count() const noexcept override { return sectors_; }

    /// Copies each sector from its chunk; a sector that no chunk holds is zeros.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        if (first + count > sectors_ || out.size() < u64{count} * kSector) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the DMG image");
        }
        u64 at = first;
        u64 left = count;
        u8* dest = out.data();
        while (left > 0) {
            const auto it = std::upper_bound(chunks_.begin(), chunks_.end(), at,
                                             [](u64 s, const Chunk& c) { return s < c.sector; });
            const Chunk* chunk = it == chunks_.begin() ? nullptr : &*(it - 1);
            if (chunk == nullptr || at >= chunk->sector + chunk->sectors) {
                const u64 next = it == chunks_.end() ? sectors_ : it->sector;
                const u64 n = std::min(left, next - at);
                std::memset(dest, 0, static_cast<usize>(n * kSector));
                at += n;
                left -= n;
                dest += n * kSector;
                continue;
            }
            const u64 n = std::min(left, chunk->sector + chunk->sectors - at);
            const u64 skip = (at - chunk->sector) * kSector;
            if (auto r = copy_from(*chunk, skip, std::span<u8>(dest, static_cast<usize>(n * kSector))); !r.ok()) {
                return r;
            }
            at += n;
            left -= n;
            dest += n * kSector;
        }
        return {};
    }

private:
    /// Copies bytes of the expanded data of a chunk from a byte offset in it.
    Result<void> copy_from(const Chunk& chunk, u64 skip, std::span<u8> out) {
        switch (chunk.type) {
            case kDmgZero:
            case kDmgFree: std::fill(out.begin(), out.end(), u8{0}); return {};
            case kDmgRaw: return data_->read(chunk.offset + skip, out);
            default: break;
        }
        if (cached_ != &chunk) {
            if (auto r = expand(chunk); !r.ok()) {
                cached_ = nullptr;
                return r;
            }
            cached_ = &chunk;
        }
        std::memcpy(out.data(), cache_.data() + skip, out.size());
        return {};
    }

    /// Expands a compressed chunk into the cache.
    Result<void> expand(const Chunk& chunk) {
        std::vector<u8> packed(static_cast<usize>(chunk.length));
        if (auto r = data_->read(chunk.offset, packed); !r.ok()) {
            return r;
        }
        cache_.assign(static_cast<usize>(chunk.sectors * kSector), 0);
        switch (chunk.type) {
            case kDmgAdc: {
                auto n = adc_decompress(packed, cache_);
                if (!n.ok()) {
                    return n.error();
                }
                return {};
            }
            case kDmgZlib: {
#if DC_FS_HAVE_ZLIB
                uLongf size = static_cast<uLongf>(cache_.size());
                if (uncompress(cache_.data(), &size, packed.data(), static_cast<uLong>(packed.size())) != Z_OK) {
                    return fail(ErrorCode::parse, "A zlib chunk of the DMG image is damaged");
                }
                return {};
#else
                return fail(ErrorCode::unsupported, "This build has no zlib for the DMG image");
#endif
            }
            case kDmgBzip2: return expand_bzip2(packed, cache_);
            case kDmgLzfse: return expand_lzfse(packed, cache_);
            case kDmgLzma: return expand_lzma(packed, cache_);
            default:
                return fail(ErrorCode::unsupported, "The DMG image has chunks of type " + std::to_string(chunk.type) +
                                                        ", which Dub cannot read");
        }
    }

    std::shared_ptr<dmg::ByteStore> data_;
    std::vector<Chunk> chunks_;
    u64 sectors_;
    const Chunk* cached_{nullptr};
    std::vector<u8> cache_;
};

/// Gives the text between the first "<data>" and "</data>" after a position, and moves the position after it.
std::optional<std::string_view> next_data(std::string_view xml, usize& at, usize end) {
    const usize open = xml.find("<data>", at);
    if (open == std::string_view::npos || open >= end) {
        return std::nullopt;
    }
    const usize close = xml.find("</data>", open);
    if (close == std::string_view::npos) {
        return std::nullopt;
    }
    at = close + 7;
    return xml.substr(open + 6, close - open - 6);
}

}  // namespace

/// A run of literal bytes (high bit set), a 3-byte match (bit 6 set) or a 2-byte match.
Result<usize> adc_decompress(std::span<const u8> in, std::span<u8> out) {
    usize i = 0;
    usize o = 0;
    while (i < in.size()) {
        const u8 b = in[i];
        if ((b & 0x80U) != 0) {
            const usize n = (b & 0x7FU) + 1U;
            if (i + 1 + n > in.size() || o + n > out.size()) {
                return fail(ErrorCode::parse, "The ADC data is damaged");
            }
            std::memcpy(out.data() + o, in.data() + i + 1, n);
            i += 1 + n;
            o += n;
            continue;
        }
        usize n = 0;
        usize distance = 0;
        if ((b & 0x40U) != 0) {
            if (i + 3 > in.size()) {
                return fail(ErrorCode::parse, "The ADC data is damaged");
            }
            n = (b & 0x3FU) + 4U;
            distance = ((usize{in[i + 1]} << 8U) | in[i + 2]) + 1U;
            i += 3;
        } else {
            if (i + 2 > in.size()) {
                return fail(ErrorCode::parse, "The ADC data is damaged");
            }
            n = ((b >> 2U) & 0x0FU) + 3U;
            distance = ((usize{b & 0x03U} << 8U) | in[i + 1]) + 1U;
            i += 2;
        }
        if (distance > o || o + n > out.size()) {
            return fail(ErrorCode::parse, "The ADC data is damaged");
        }
        for (usize k = 0; k < n; ++k, ++o) {
            out[o] = out[o - distance];
        }
    }
    return o;
}

/// The reflected polynomial EDB88320h, one byte at a time with a table.
u32 crc32_of(std::span<const u8> bytes, u32 crc) noexcept {
    static const auto kTable = [] {
        std::array<u32, 256> t{};
        for (u32 n = 0; n < 256; ++n) {
            u32 c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
            }
            t[n] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (const u8 b : bytes) {
        crc = kTable[(crc ^ b) & 0xFFU] ^ (crc >> 8U);
    }
    return ~crc;
}

namespace {

/// The 512-byte blocks of a store (a raw image, a sparse image or a sparse bundle). The last block gets zeros after
/// the end of the store.
class StoreSource final : public BlockSource {
public:
    /// Keeps the store.
    explicit StoreSource(std::shared_ptr<dmg::ByteStore> store) : store_(std::move(store)) {}

    /// Gives 512.
    [[nodiscard]] u32 block_size() const noexcept override { return kSector; }
    /// Gives the blocks of the store, the last one counted when it is short.
    [[nodiscard]] u64 block_count() const noexcept override { return (store_->size() + kSector - 1) / kSector; }

    /// Reads the blocks; the bytes after the end of the store are zeros.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        if (first + count > block_count() || out.size() < u64{count} * kSector) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the disk image");
        }
        const u64 at = first * kSector;
        const u64 want = u64{count} * kSector;
        const u64 have = std::min(want, store_->size() - at);
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(have), out.begin() + static_cast<std::ptrdiff_t>(want),
                  u8{0});
        return store_->read(at, out.first(static_cast<usize>(have)));
    }

private:
    std::shared_ptr<dmg::ByteStore> store_;
};

/// Adds the chunks of one "mish" table. The offsets are in the data stream of stream bytes.
Result<void> add_table(std::span<const u8> mish, u64 stream, const std::string& name, std::vector<Chunk>& chunks,
                       u64& sectors) {
    if (mish.size() < 204 || std::memcmp(mish.data(), "mish", 4) != 0) {
        return fail(ErrorCode::parse, name + " has a damaged blkx table");
    }
    const u64 first = get_be(&mish[8], 8);
    const u64 base = get_be(&mish[24], 8);
    const u64 count = get_be(&mish[200], 4);
    if (mish.size() < 204 + count * 40) {
        return fail(ErrorCode::parse, name + " has a short blkx table");
    }
    for (u64 i = 0; i < count; ++i) {
        const u8* c = &mish[static_cast<usize>(204 + i * 40)];
        Chunk chunk;
        chunk.type = static_cast<u32>(get_be(c, 4));
        if (chunk.type == kDmgComment || chunk.type == kDmgTerminator) {
            continue;
        }
        chunk.sector = first + get_be(c + 8, 8);
        chunk.sectors = get_be(c + 16, 8);
        chunk.offset = base + get_be(c + 24, 8);
        chunk.length = get_be(c + 32, 8);
        if (chunk.sectors == 0) {
            continue;
        }
        const bool stored = chunk.type != kDmgZero && chunk.type != kDmgFree;
        if ((stored && chunk.offset + chunk.length > stream) || chunk.sectors > (u64{1} << 24)) {
            return fail(ErrorCode::parse, name + " has a chunk outside the file");
        }
        sectors = std::max(sectors, chunk.sector + chunk.sectors);
        chunks.push_back(chunk);
    }
    return {};
}

/// Gives the resource fork of a file that the file system keeps beside it: the AppleDouble file "._NAME" (RFC 1740,
/// entry 2), or the named fork of macOS. Gives an empty vector when there is none.
std::vector<u8> outside_resource_fork(const std::filesystem::path& file) {
    std::vector<u8> fork;
    auto read_all = [](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::vector<u8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const auto bytes = read_all(file.parent_path() / ("._" + path_to_utf8(file.filename())));
    if (bytes.size() >= 26 && get_be(bytes.data(), 4) == 0x00051607) {
        const u64 count = get_be(&bytes[24], 2);
        for (u64 i = 0; i < count && 26 + i * 12 + 12 <= bytes.size(); ++i) {
            const u8* e = &bytes[static_cast<usize>(26 + i * 12)];
            const u64 offset = get_be(e + 4, 4);
            const u64 length = get_be(e + 8, 4);
            if (get_be(e, 4) == 2 && offset + length <= bytes.size()) {
                fork.assign(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                            bytes.begin() + static_cast<std::ptrdiff_t>(offset + length));
                return fork;
            }
        }
    }
#if defined(__APPLE__)
    fork = read_all(file / "..namedfork" / "rsrc");
#endif
    return fork;
}

/// Opens a file as a store, and decrypts it when it is an encrypted container.
Result<std::shared_ptr<dmg::ByteStore>> open_plain(const std::filesystem::path& file, std::string_view password) {
    auto store = dmg::open_file_store(file);
    if (!store.ok()) {
        return store.error();
    }
    if (dmg::encryption_of(*store.value()) == dmg::Encryption::none) {
        return store;
    }
    return dmg::open_encrypted(std::move(store).value(), password);
}

/// Reads the 512-byte trailer at the end of a store. Gives false when there is no "koly" trailer.
bool read_koly(dmg::ByteStore& store, std::array<u8, kKolyBytes>& koly) {
    return store.size() >= kKolyBytes && store.read(store.size() - kKolyBytes, koly).ok() &&
           std::memcmp(koly.data(), "koly", 4) == 0;
}

/// Reads a UDIF image: the trailer, the data forks of all segments, then the tables from the XML property list or,
/// in older images, from the resource fork.
Result<std::unique_ptr<BlockSource>> open_udif(const std::filesystem::path& dmg, std::shared_ptr<dmg::ByteStore> store,
                                               const std::array<u8, kKolyBytes>& koly, std::string_view password) {
    const std::string name = path_to_utf8(dmg);
    const u64 size = store->size();
    const u64 data_fork = get_be(&koly[24], 8);
    const u64 data_bytes = get_be(&koly[32], 8);
    const u64 rsrc_offset = get_be(&koly[40], 8);
    const u64 rsrc_bytes = get_be(&koly[48], 8);
    const u64 segment_count = get_be(&koly[60], 4);
    const u64 xml_offset = get_be(&koly[216], 8);
    const u64 xml_length = get_be(&koly[224], 8);
    // The data stream: the data fork of each segment, one after the other.
    std::shared_ptr<dmg::ByteStore> stream;
    if (segment_count > 1) {
        if (segment_count > 100000) {
            return fail(ErrorCode::parse, name + " has a damaged segment count");
        }
        std::vector<std::shared_ptr<dmg::ByteStore>> parts{dmg::slice_store(store, data_fork, data_bytes)};
        std::string stem = path_to_utf8(dmg.stem());
        for (u64 k = 2; k <= segment_count; ++k) {
            char number[24];
            std::snprintf(number, sizeof number, k < 1000 ? "%03llu" : "%llu", static_cast<unsigned long long>(k));
            const auto part = dmg.parent_path() / path_from_utf8(stem + "." + number + ".dmgpart");
            auto opened = open_plain(part, password);
            if (!opened.ok()) {
                return opened.error();
            }
            std::array<u8, kKolyBytes> k2{};
            if (!read_koly(*opened.value(), k2)) {
                return fail(ErrorCode::parse, path_to_utf8(part) + " has no UDIF trailer (koly)");
            }
            parts.push_back(dmg::slice_store(opened.value(), get_be(&k2[24], 8), get_be(&k2[32], 8)));
        }
        stream = dmg::concat_store(std::move(parts));
    } else {
        stream = dmg::slice_store(store, data_fork, size - std::min(data_fork, size));
    }
    // The tables.
    std::vector<std::vector<u8>> tables;
    if (xml_length != 0 && xml_offset + xml_length <= size && xml_length <= (u64{64} << 20)) {
        std::string xml(static_cast<usize>(xml_length), '\0');
        if (auto r = store->read(xml_offset, std::span<u8>(reinterpret_cast<u8*>(xml.data()), xml.size())); !r.ok()) {
            return r.error();
        }
        const usize blkx = xml.find("<key>blkx</key>");
        if (blkx == std::string::npos) {
            return fail(ErrorCode::parse, name + " has no blkx table");
        }
        const usize array_end = xml.find("</array>", blkx);
        usize at = blkx;
        while (const auto text = next_data(xml, at, array_end)) {
            tables.push_back(base64_decode(*text));
        }
    } else {
        std::vector<u8> fork;
        if (rsrc_bytes != 0 && rsrc_offset + rsrc_bytes <= size && rsrc_bytes <= (u64{64} << 20)) {
            fork.resize(static_cast<usize>(rsrc_bytes));
            if (auto r = store->read(rsrc_offset, fork); !r.ok()) {
                return r.error();
            }
        } else {
            fork = outside_resource_fork(dmg);
        }
        if (fork.empty()) {
            return fail(ErrorCode::parse, name + " has no XML property list and no resource fork");
        }
        auto blkx = dmg::resource_fork_blkx(fork);
        if (!blkx.ok()) {
            return blkx.error();
        }
        tables = std::move(blkx).value();
    }
    std::vector<Chunk> chunks;
    u64 sectors = get_be(&koly[492], 8);
    for (const auto& mish : tables) {
        if (auto r = add_table(mish, stream->size(), name, chunks, sectors); !r.ok()) {
            return r.error();
        }
    }
    if (chunks.empty()) {
        return fail(ErrorCode::parse, name + " has no chunks");
    }
    std::sort(chunks.begin(), chunks.end(), [](const Chunk& a, const Chunk& b) { return a.sector < b.sector; });
    return std::unique_ptr<BlockSource>(std::make_unique<DmgSource>(std::move(stream), std::move(chunks), sectors));
}

}  // namespace

/// A sparse bundle folder; else an encrypted container (needs the password); else a sparse image, a UDIF image, a
/// Disk Copy 4.2 image or, inside an encrypted container, raw sectors.
Result<std::unique_ptr<BlockSource>> open_dmg_source(const std::filesystem::path& dmg, const DmgOpenOptions& options) {
    if (dmg::is_sparse_bundle(dmg)) {
        auto bundle = dmg::open_sparse_bundle(dmg, options.password);
        if (!bundle.ok()) {
            return bundle.error();
        }
        return std::unique_ptr<BlockSource>(std::make_unique<StoreSource>(std::move(bundle).value()));
    }
    auto file = dmg::open_file_store(dmg);
    if (!file.ok()) {
        return file.error();
    }
    std::shared_ptr<dmg::ByteStore> store = std::move(file).value();
    const bool encrypted = dmg::encryption_of(*store) != dmg::Encryption::none;
    if (encrypted) {
        auto plain = dmg::open_encrypted(store, options.password);
        if (!plain.ok()) {
            return plain.error();
        }
        store = std::move(plain).value();
    }
    if (dmg::is_sparse_image(*store)) {
        auto sparse = dmg::open_sparse_image(store);
        if (!sparse.ok()) {
            return sparse.error();
        }
        return std::unique_ptr<BlockSource>(std::make_unique<StoreSource>(std::move(sparse).value()));
    }
    std::array<u8, kKolyBytes> koly{};
    if (read_koly(*store, koly)) {
        return open_udif(dmg, std::move(store), koly, options.password);
    }
    if (dmg::is_diskcopy42(*store)) {
        auto data = dmg::open_diskcopy42(store);
        if (!data.ok()) {
            return data.error();
        }
        return std::unique_ptr<BlockSource>(std::make_unique<StoreSource>(std::move(data).value()));
    }
    if (encrypted) {
        return std::unique_ptr<BlockSource>(std::make_unique<StoreSource>(std::move(store)));
    }
    if (store->size() < kKolyBytes) {
        return fail(ErrorCode::parse, path_to_utf8(dmg) + " is not a DMG image");
    }
    return fail(ErrorCode::parse, path_to_utf8(dmg) + " has no UDIF trailer (koly)");
}

/// An encrypted file, or a sparse bundle with an encrypted token file.
bool dmg_needs_password(const std::filesystem::path& dmg) {
    if (dmg::is_sparse_bundle(dmg)) {
        return dmg::sparse_bundle_encrypted(dmg);
    }
    auto file = dmg::open_file_store(dmg);
    return file.ok() && dmg::encryption_of(*file.value()) != dmg::Encryption::none;
}

/// True when the build links OpenSSL.
bool dmg_encryption_available() noexcept {
    return dmg::encryption_available();
}

/// One Mode 1 track over the DMG sectors, four for each 2048-byte sector.
Result<std::unique_ptr<DiscImage>> open_dmg(const std::filesystem::path& dmg, const DmgOpenOptions& options) {
    auto opened = open_dmg_source(dmg, options);
    if (!opened.ok()) {
        return opened.error();
    }
    std::shared_ptr<BlockSource> source = std::move(opened).value();
    const u64 sectors = (source->block_count() + 3) / 4;
    if (sectors == 0 || sectors > 0x7FFFFFFF) {
        return fail(ErrorCode::parse, path_to_utf8(dmg) + " is empty or too large for a disc");
    }
    DiscLayout layout;
    const auto end = static_cast<s32>(sectors);
    layout.sessions.push_back({1, end, 0});
    ImageTrack t;
    t.mode = TrackMode::mode1;
    t.control = kControlData;
    t.end = end;
    layout.tracks.push_back(t);
    ImageExtent e;
    e.count = static_cast<u32>(sectors);
    e.sector_bytes = kUserSectorBytes;
    e.stride = kUserSectorBytes;
    e.mode = TrackMode::mode1;
    ImageReader reader = [source](u64 offset, std::span<u8> out) -> Result<void> {
        const u64 total = source->block_count() * kSector;
        std::fill(out.begin(), out.end(), u8{0});
        if (offset >= total) {
            return {};
        }
        const u64 n = std::min<u64>(out.size(), total - offset);
        return source->read_bytes(offset, out.first(static_cast<usize>(n)));
    };
    return std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{dmg},
                                       std::vector<ImageReader>{std::move(reader)}, std::vector<ImageExtent>{e});
}

/// Gives true for raw, and for each compression whose library is in the build.
bool dmg_compression_available(DmgCompression compression) noexcept {
    switch (compression) {
        case DmgCompression::raw: return true;
        case DmgCompression::zlib: return DC_FS_HAVE_ZLIB != 0;
        case DmgCompression::bzip2: return DC_FS_HAVE_BZIP2 != 0;
        case DmgCompression::lzfse: return DC_FS_HAVE_LZFSE != 0;
        case DmgCompression::lzma: return DC_FS_HAVE_LZMA != 0;
    }
    return false;
}

/// Writes the chunks to the data fork, then the property list with the table, then the trailer.
Result<void> write_dmg(const std::filesystem::path& dmg, BlockSource& source, const DmgOptions& options,
                       const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    if (!options.password.empty()) {
        // An encrypted image: the plain image first, then the container around it.
        if (!dmg::encryption_available()) {
            return fail(ErrorCode::unsupported, "This build has no OpenSSL for encrypted disk images");
        }
        if (options.key_bits != 128 && options.key_bits != 256) {
            return fail(ErrorCode::invalid_argument, "The key of an encrypted disk image has 128 or 256 bits");
        }
        auto plain = dmg;
        plain += ".plain.part";
        DmgOptions inner = options;
        inner.password.clear();
        const auto part = [&progress](f64 p) {
            if (progress) {
                progress(p * 0.9);
            }
        };
        if (auto r = write_dmg(plain, source, inner, part, cancel); !r.ok()) {
            return r;
        }
        auto temp = dmg;
        temp += ".part";
        Result<void> sealed{};
        {
            auto store = dmg::open_file_store(plain);
            sealed = store.ok() ? dmg::encrypt_store(*store.value(), temp,
                                                     {options.password, options.key_bits, 1000, dmg::Encryption::v2})
                                : Result<void>(store.error());
        }
        std::error_code ignored;
        std::filesystem::remove(plain, ignored);
        if (!sealed.ok()) {
            std::filesystem::remove(temp, ignored);
            return sealed;
        }
        std::error_code error;
        std::filesystem::rename(temp, dmg, error);
        if (error) {
            std::filesystem::remove(temp, ignored);
            return fail(ErrorCode::io, "Cannot rename " + path_to_utf8(temp) + ": " + error.message());
        }
        if (progress) {
            progress(1.0);
        }
        return {};
    }
    const u32 bs = source.block_size();
    if (bs == 0 || bs % kSector != 0) {
        return fail(ErrorCode::invalid_argument, "The block size is not a multiple of 512");
    }
    if (!dmg_compression_available(options.compression)) {
        return fail(ErrorCode::unsupported, "This build cannot write this compression in a DMG image");
    }
    const u32 per_block = bs / kSector;
    const u32 chunk_sectors = std::max<u32>(per_block, options.chunk_sectors / per_block * per_block);
    const u32 chunk_blocks = chunk_sectors / per_block;
    const u64 total = source.block_count() * per_block;
    auto temp = dmg;
    temp += ".part";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(dmg));
    }
    const auto abandon = [&](Error error) -> Result<void> {
        out.close();
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        return error;
    };
    std::vector<u8> table(204);
    std::vector<u8> data(usize{chunk_sectors} * kSector);
    std::vector<u8> packed;
    u64 written = 0;
    u32 data_crc = 0;
    u32 image_crc = 0;
    u32 chunks = 0;
    const auto add_chunk = [&](u32 type, u64 sector, u64 count, u64 offset, u64 length) {
        std::array<u8, 40> c{};
        put_be(&c[0], type, 4);
        put_be(&c[8], sector, 8);
        put_be(&c[16], count, 8);
        put_be(&c[24], offset, 8);
        put_be(&c[32], length, 8);
        table.insert(table.end(), c.begin(), c.end());
        ++chunks;
    };
    for (u64 block = 0; block < source.block_count(); block += chunk_blocks) {
        if (cancel != nullptr && cancel->load()) {
            return abandon(fail(ErrorCode::conflict, "The write was cancelled"));
        }
        const auto n = static_cast<u32>(std::min<u64>(chunk_blocks, source.block_count() - block));
        const std::span<u8> chunk(data.data(), usize{n} * bs);
        if (auto r = source.read(block, n, chunk); !r.ok()) {
            return abandon(r.error());
        }
        image_crc = crc32_of(chunk, image_crc);
        const u64 sector = block * per_block;
        const u64 count = u64{n} * per_block;
        if (std::all_of(chunk.begin(), chunk.end(), [](u8 b) { return b == 0; })) {
            add_chunk(kDmgZero, sector, count, written, 0);
            continue;
        }
        std::span<const u8> stored = chunk;
        const u32 type = pack_chunk(options.compression, chunk, packed);
        if (type != kDmgRaw) {
            stored = packed;
        }
        out.write(reinterpret_cast<const char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
        if (!out) {
            return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(dmg)));
        }
        data_crc = crc32_of(stored, data_crc);
        add_chunk(type, sector, count, written, stored.size());
        written += stored.size();
        if (progress) {
            progress(static_cast<f64>(block + n) / static_cast<f64>(source.block_count()));
        }
    }
    add_chunk(kDmgTerminator, total, 0, written, 0);
    // The "mish" header: version 1, the sectors, the buffers that a reader needs, the CRC-32 of the data.
    std::memcpy(table.data(), "mish", 4);
    put_be(&table[4], 1, 4);
    put_be(&table[16], total, 8);
    put_be(&table[32], chunk_sectors + 8U, 4);
    put_be(&table[64], 2, 4);
    put_be(&table[68], 32, 4);
    put_be(&table[72], image_crc, 4);
    put_be(&table[200], chunks, 4);

    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n<dict>\n\t<key>resource-fork</key>\n\t<dict>\n\t\t<key>blkx</key>\n\t\t<array>\n"
        "\t\t\t<dict>\n\t\t\t\t<key>Attributes</key>\n\t\t\t\t<string>0x0050</string>\n"
        "\t\t\t\t<key>CFName</key>\n\t\t\t\t<string>whole disk (Unknown partition : 0)</string>\n"
        "\t\t\t\t<key>Data</key>\n\t\t\t\t<data>\n" +
        base64_encode(table) +
        "\t\t\t\t</data>\n\t\t\t\t<key>ID</key>\n\t\t\t\t<string>-1</string>\n"
        "\t\t\t\t<key>Name</key>\n\t\t\t\t<string>whole disk (Unknown partition : 0)</string>\n\t\t\t</dict>\n"
        "\t\t</array>\n\t</dict>\n</dict>\n</plist>\n";
    out.write(xml.data(), static_cast<std::streamsize>(xml.size()));

    std::array<u8, kKolyBytes> koly{};
    std::memcpy(koly.data(), "koly", 4);
    put_be(&koly[4], 4, 4);
    put_be(&koly[8], kKolyBytes, 4);
    put_be(&koly[12], 1, 4);
    put_be(&koly[32], written, 8);
    put_be(&koly[56], 1, 4);
    put_be(&koly[60], 1, 4);
    std::mt19937_64 random(static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count()));
    put_be(&koly[64], random(), 8);
    put_be(&koly[72], random(), 8);
    put_be(&koly[80], 2, 4);
    put_be(&koly[84], 32, 4);
    put_be(&koly[88], data_crc, 4);
    put_be(&koly[216], written, 8);
    put_be(&koly[224], xml.size(), 8);
    // The master checksum: the CRC-32 of the checksums of the tables.
    std::array<u8, 4> table_crc{};
    put_be(table_crc.data(), image_crc, 4);
    put_be(&koly[352], 2, 4);
    put_be(&koly[356], 32, 4);
    put_be(&koly[360], crc32_of(table_crc), 4);
    put_be(&koly[488], 1, 4);
    put_be(&koly[492], total, 8);
    out.write(reinterpret_cast<const char*>(koly.data()), kKolyBytes);
    out.close();
    if (!out) {
        return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(dmg)));
    }
    std::error_code error;
    std::filesystem::rename(temp, dmg, error);
    if (error) {
        return abandon(fail(ErrorCode::io, "Cannot rename " + path_to_utf8(temp) + ": " + error.message()));
    }
    if (progress) {
        progress(1.0);
    }
    return {};
}

/// Adds each 16-bit word, then rotates the sum right by one bit.
u32 diskcopy42_checksum(std::span<const u8> bytes) noexcept {
    u32 sum = 0;
    for (usize i = 0; i + 1 < bytes.size(); i += 2) {
        sum += (u32{bytes[i]} << 8U) | bytes[i + 1];
        sum = (sum >> 1U) | (sum << 31U);
    }
    return sum;
}

/// Reads the source two times: once for the checksum of the header, once for the data.
Result<void> write_diskcopy42(const std::filesystem::path& file, BlockSource& source, std::string_view name) {
    const u32 bs = source.block_size();
    const u64 bytes = source.block_count() * bs;
    if (bs == 0 || bs % kSector != 0 || bytes == 0 || bytes > 0xFFFFFFFFULL) {
        return fail(ErrorCode::invalid_argument, "A Disk Copy 4.2 image holds 512-byte sectors, at most 4 GiB");
    }
    constexpr u64 kRun = 256;
    std::vector<u8> buffer(static_cast<usize>(kRun * bs));
    u32 sum = 0;
    for (u64 b = 0; b < source.block_count(); b += kRun) {
        const auto n = static_cast<u32>(std::min<u64>(kRun, source.block_count() - b));
        if (auto r = source.read(b, n, buffer); !r.ok()) {
            return r;
        }
        for (usize i = 0; i < usize{n} * bs; i += 2) {
            sum += (u32{buffer[i]} << 8U) | buffer[i + 1];
            sum = (sum >> 1U) | (sum << 31U);
        }
    }
    std::array<u8, 84> h{};
    const usize length = std::min<usize>(name.size(), 63);
    h[0] = static_cast<u8>(length);
    std::memcpy(&h[1], name.data(), length);
    put_be(&h[64], bytes, 4);
    put_be(&h[72], sum, 4);
    h[80] = bytes == 409600 ? 0 : bytes == 819200 ? 1 : bytes == 737280 ? 2 : bytes == 1474560 ? 3 : 0xFF;
    h[81] = bytes == 409600 ? 0x02 : 0x22;
    put_be(&h[82], 0x0100, 2);
    auto temp = file;
    temp += ".part";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(h.data()), static_cast<std::streamsize>(h.size()));
    for (u64 b = 0; b < source.block_count() && out; b += kRun) {
        const auto n = static_cast<u32>(std::min<u64>(kRun, source.block_count() - b));
        if (auto r = source.read(b, n, buffer); !r.ok()) {
            out.close();
            std::error_code ignored;
            std::filesystem::remove(temp, ignored);
            return r;
        }
        out.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(usize{n} * bs));
    }
    out.close();
    std::error_code error;
    if (!out) {
        std::filesystem::remove(temp, error);
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    std::filesystem::rename(temp, file, error);
    if (error) {
        std::filesystem::remove(temp, error);
        return fail(ErrorCode::io, "Cannot rename " + path_to_utf8(temp));
    }
    return {};
}

/// The first Mode 1 or Mode 2 track, through its 2048-byte user data.
Result<void> write_dmg(const std::filesystem::path& dmg, DiscImage& image, const DmgOptions& options,
                       const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& tracks = image.layout().tracks;
    for (usize i = 0; i < tracks.size(); ++i) {
        if (tracks[i].mode != TrackMode::audio) {
            auto source = image.track_source(i);
            if (!source.ok()) {
                return source.error();
            }
            return write_dmg(dmg, *source.value(), options, progress, cancel);
        }
    }
    return fail(ErrorCode::invalid_argument, "The image has no data track for a DMG image");
}

}  // namespace dc::fs
