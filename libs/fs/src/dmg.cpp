// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/dmg.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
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

/// One chunk of a table, with its sectors from the start of the image and its bytes from the start of the file.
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
    /// Keeps the file and the chunks, in order of their sectors.
    DmgSource(std::unique_ptr<std::ifstream> file, std::vector<Chunk> chunks, u64 sectors)
        : file_(std::move(file)), chunks_(std::move(chunks)), sectors_(sectors) {}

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
            case kDmgRaw: return read_file(chunk.offset + skip, out);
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
        if (auto r = read_file(chunk.offset, packed); !r.ok()) {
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

    /// Reads bytes of the file.
    Result<void> read_file(u64 offset, std::span<u8> out) {
        file_->clear();
        file_->seekg(static_cast<std::streamoff>(offset));
        file_->read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (static_cast<usize>(file_->gcount()) != out.size()) {
            return fail(ErrorCode::io, "Cannot read the DMG image at byte " + std::to_string(offset));
        }
        return {};
    }

    std::unique_ptr<std::ifstream> file_;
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

/// Reads the trailer, then the XML property list, then each "mish" table of the "blkx" array.
Result<std::unique_ptr<BlockSource>> open_dmg_source(const std::filesystem::path& dmg) {
    auto file = std::make_unique<std::ifstream>(dmg, std::ios::binary);
    if (!*file) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(dmg));
    }
    file->seekg(0, std::ios::end);
    const auto size = static_cast<u64>(file->tellg());
    if (size < kKolyBytes) {
        return fail(ErrorCode::parse, path_to_utf8(dmg) + " is not a DMG image");
    }
    std::array<u8, kKolyBytes> koly{};
    file->seekg(static_cast<std::streamoff>(size - kKolyBytes));
    file->read(reinterpret_cast<char*>(koly.data()), kKolyBytes);
    if (!*file || std::memcmp(koly.data(), "koly", 4) != 0) {
        std::array<char, 8> head{};
        file->clear();
        file->seekg(0);
        file->read(head.data(), 8);
        if (std::memcmp(head.data(), "encrcdsa", 8) == 0 || std::memcmp(head.data() + 4, "sprs", 4) == 0) {
            return fail(ErrorCode::unsupported, path_to_utf8(dmg) + " is an encrypted or sparse disk image");
        }
        return fail(ErrorCode::parse, path_to_utf8(dmg) + " has no UDIF trailer (koly)");
    }
    const u64 data_fork = get_be(&koly[24], 8);
    const u64 xml_offset = get_be(&koly[216], 8);
    const u64 xml_length = get_be(&koly[224], 8);
    const u64 total = get_be(&koly[492], 8);
    if (xml_length == 0 || xml_offset + xml_length > size || xml_length > (u64{64} << 20)) {
        return fail(ErrorCode::unsupported, path_to_utf8(dmg) + " has no XML property list");
    }
    std::string xml(static_cast<usize>(xml_length), '\0');
    file->seekg(static_cast<std::streamoff>(xml_offset));
    file->read(xml.data(), static_cast<std::streamsize>(xml_length));
    const usize blkx = xml.find("<key>blkx</key>");
    if (!*file || blkx == std::string::npos) {
        return fail(ErrorCode::parse, path_to_utf8(dmg) + " has no blkx table");
    }
    const usize array_end = xml.find("</array>", blkx);
    std::vector<Chunk> chunks;
    u64 sectors = total;
    usize at = blkx;
    while (const auto text = next_data(xml, at, array_end)) {
        const auto mish = base64_decode(*text);
        if (mish.size() < 204 || std::memcmp(mish.data(), "mish", 4) != 0) {
            return fail(ErrorCode::parse, path_to_utf8(dmg) + " has a damaged blkx table");
        }
        const u64 first = get_be(&mish[8], 8);
        const u64 base = get_be(&mish[24], 8);
        const u64 count = get_be(&mish[200], 4);
        if (mish.size() < 204 + count * 40) {
            return fail(ErrorCode::parse, path_to_utf8(dmg) + " has a short blkx table");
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
            chunk.offset = data_fork + base + get_be(c + 24, 8);
            chunk.length = get_be(c + 32, 8);
            if (chunk.sectors == 0) {
                continue;
            }
            if (chunk.offset + chunk.length > size || chunk.sectors > (u64{1} << 24)) {
                return fail(ErrorCode::parse, path_to_utf8(dmg) + " has a chunk outside the file");
            }
            sectors = std::max(sectors, chunk.sector + chunk.sectors);
            chunks.push_back(chunk);
        }
    }
    if (chunks.empty()) {
        return fail(ErrorCode::parse, path_to_utf8(dmg) + " has no chunks");
    }
    std::sort(chunks.begin(), chunks.end(), [](const Chunk& a, const Chunk& b) { return a.sector < b.sector; });
    return std::unique_ptr<BlockSource>(std::make_unique<DmgSource>(std::move(file), std::move(chunks), sectors));
}

/// One Mode 1 track over the DMG sectors, four for each 2048-byte sector.
Result<std::unique_ptr<DiscImage>> open_dmg(const std::filesystem::path& dmg) {
    auto opened = open_dmg_source(dmg);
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
