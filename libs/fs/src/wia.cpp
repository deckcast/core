// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "wia.hpp"

#include "codecs.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::detail {

namespace {

/// The bytes of the file header, which the disc header follows.
constexpr usize kFileHeader = 0x48;
/// The bytes of the disc header with all of the compressor data.
constexpr usize kDiscHeader = 0xDC;
/// The bytes of the start of the disc that the disc header keeps.
constexpr usize kDiscStart = 0x80;
/// The sector of a Wii disc. The ranges of raw data start at a multiple of it.
constexpr u64 kSector = 0x8000;
/// The largest chunk that the reader accepts.
constexpr u32 kMaxChunk = u32{1} << 27U;
/// The most entries of a table.
constexpr u32 kMaxEntries = u32{1} << 24U;

/// The compression methods, with the numbers of the file.
enum class WiaMethod : u8 { none = 0, purge = 1, bzip2 = 2, lzma = 3, lzma2 = 4, zstd = 5 };

/// The compression of a file, with the parameters of LZMA.
struct WiaCompression {
    WiaMethod method{WiaMethod::none};
    RawLzma lzma;
};

/// A range of the disc and the groups that hold it.
struct WiaRange {
    u64 start{0};           ///< The first byte on the disc.
    u64 end{0};             ///< The byte after the range.
    u32 group{0};           ///< The first group.
    u32 groups{0};          ///< The number of groups.
    bool partition{false};  ///< The data of a Wii partition, which is stored without its encryption.
};

/// The place of a chunk in the file.
struct WiaGroup {
    u64 offset{0};
    u32 stored{0};          ///< The stored bytes. 0 is a chunk of zeros.
    u32 packed{0};          ///< The bytes of the RVZ packing, or 0 without packing.
    bool compressed{true};  ///< The method of the file applies.
};

/// Gives the LZMA parameters of the compressor data. It gives false when they are not valid.
bool read_lzma_options(std::span<const u8> data, WiaCompression& out) {
    if (out.method == WiaMethod::lzma) {
        if (data.size() < 5 || data[0] >= 9 * 5 * 5) {
            return false;
        }
        out.lzma.lc = data[0] % 9U;
        out.lzma.lp = data[0] / 9U % 5U;
        out.lzma.pb = data[0] / 45U;
        out.lzma.dictionary = le32(&data[1]);
    } else if (out.method == WiaMethod::lzma2) {
        if (data.empty() || data[0] > 40) {
            return false;
        }
        out.lzma.lzma2 = true;
        out.lzma.dictionary = data[0] == 40 ? 0xFFFFFFFFU : (2U | (data[0] & 1U)) << (data[0] / 2U + 11U);
    }
    // The dictionary is never larger than a chunk needs. This limits the memory that a damaged file can request.
    out.lzma.dictionary = std::min(out.lzma.dictionary, kMaxChunk);
    return true;
}

/// Expands the PURGE method: runs with their offset and size, zeros between them, and a SHA-1 hash at the end.
Result<usize> expand_purge(std::span<const u8> in, std::span<u8> out) {
    constexpr usize kHash = 20;
    std::fill(out.begin(), out.end(), u8{0});
    usize at = 0;
    while (at + 8 + kHash <= in.size()) {
        const u64 to = be32(&in[at]);
        const u64 bytes = be32(&in[at + 4]);
        at += 8;
        if (to + bytes > out.size() || bytes > in.size() - at) {
            return fail(ErrorCode::parse, "A PURGE run is outside its chunk");
        }
        std::memcpy(out.data() + to, in.data() + at, static_cast<usize>(bytes));
        at += static_cast<usize>(bytes);
    }
    return out.size();
}

/// Expands bytes with the method of the file into out. The result must fill out.
Result<void> expand(const WiaCompression& c, std::span<const u8> in, std::span<u8> out) {
    Result<usize> n = usize{0};
    switch (c.method) {
        case WiaMethod::none:
            n = std::min(in.size(), out.size());
            std::copy_n(in.begin(), n.value(), out.begin());
            break;
        case WiaMethod::purge: n = expand_purge(in, out); break;
        case WiaMethod::bzip2: n = bunzip2_block(in, out); break;
        case WiaMethod::lzma:
        case WiaMethod::lzma2: n = raw_lzma_decompress(in, out, c.lzma); break;
        case WiaMethod::zstd: n = zstd_decompress(in, out); break;
    }
    if (!n.ok()) {
        return n.error();
    }
    if (n.value() != out.size()) {
        return fail(ErrorCode::parse, "A chunk gives fewer bytes than its size");
    }
    return {};
}

/// The image of a WIA or RVZ file. The last chunk that was expanded stays in memory.
class WiaSource final : public PackedByteSource {
public:
    /// Keeps the file and its tables. The ranges are in the order of the disc.
    WiaSource(std::unique_ptr<RandomFile> file, u64 size, u32 chunk, WiaCompression compression,
              std::vector<WiaRange> ranges, std::vector<WiaGroup> groups, std::span<const u8, kDiscStart> start,
              PackedInfo info)
        : PackedByteSource(size, std::move(info)),
          file_(std::move(file)),
          chunk_(chunk),
          compression_(compression),
          ranges_(std::move(ranges)),
          groups_(std::move(groups)) {
        std::copy(start.begin(), start.end(), start_.begin());
        mutable_info().block_bytes = chunk;
    }

protected:
    /// Copies the bytes from each range. A part of the disc without a range is zeros.
    Result<void> read_at(u64 offset, std::span<u8> out) override {
        for (usize done = 0; done < out.size();) {
            const u64 at = offset + done;
            const auto next = std::upper_bound(ranges_.begin(), ranges_.end(), at,
                                               [](u64 v, const WiaRange& r) { return v < r.start; });
            const bool inside = next != ranges_.begin() && at < (next - 1)->end;
            const u64 stop = inside ? (next - 1)->end : (next == ranges_.end() ? byte_size() : next->start);
            auto part = out.subspan(done, static_cast<usize>(std::min<u64>(out.size() - done, stop - at)));
            if (!inside) {
                std::fill(part.begin(), part.end(), u8{0});
            } else if (auto r = read_range(*(next - 1), at, part); !r.ok()) {
                return r;
            }
            done += part.size();
        }
        // The start of the disc is in the disc header, not in the first chunk.
        if (offset < kDiscStart) {
            const usize n = std::min<usize>(out.size(), kDiscStart - static_cast<usize>(offset));
            std::copy_n(start_.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
        }
        return {};
    }

private:
    /// Copies bytes of one range from its chunks.
    Result<void> read_range(const WiaRange& range, u64 at, std::span<u8> out) {
        if (range.partition) {
            return fail(ErrorCode::unsupported,
                        name_of(file_->path()) + " keeps this part of the disc without its encryption");
        }
        for (usize done = 0; done < out.size();) {
            const u64 in_range = at + done - range.start;
            const u64 index = in_range / chunk_;
            const u64 skip = in_range % chunk_;
            if (index >= range.groups) {
                return fail(ErrorCode::parse, name_of(file_->path()) + " has too few chunks");
            }
            const usize n = static_cast<usize>(std::min<u64>(out.size() - done, chunk_ - skip));
            const u32 group = range.group + static_cast<u32>(index);
            if (cached_ != group) {
                cached_ = kNoGroup;
                const u64 start = range.start + index * chunk_;
                cache_.resize(static_cast<usize>(std::min<u64>(chunk_, range.end - start)));
                if (auto r = load(groups_[group], start); !r.ok()) {
                    return fail(r.error().code, r.error().message + " in " + name_of(file_->path()));
                }
                cached_ = group;
            }
            std::memcpy(out.data() + done, cache_.data() + skip, n);
            done += n;
        }
        return {};
    }

    /// Expands a chunk that starts at a byte of the disc into the cache, which has the size of the chunk.
    Result<void> load(const WiaGroup& group, u64 disc_offset) {
        if (group.stored == 0) {
            std::fill(cache_.begin(), cache_.end(), u8{0});
            return {};
        }
        stored_.resize(group.stored);
        if (auto r = file_->read(group.offset, stored_); !r.ok()) {
            return r;
        }
        const WiaCompression method = group.compressed ? compression_ : WiaCompression{};
        if (group.packed == 0) {
            return expand(method, stored_, cache_);
        }
        packed_.resize(group.packed);
        if (auto r = expand(method, stored_, packed_); !r.ok()) {
            return r;
        }
        return unpack_rvz(packed_, disc_offset, cache_);
    }

    static constexpr u32 kNoGroup = 0xFFFFFFFF;
    std::unique_ptr<RandomFile> file_;
    u32 chunk_;
    WiaCompression compression_;
    std::vector<WiaRange> ranges_;
    std::vector<WiaGroup> groups_;
    std::array<u8, kDiscStart> start_{};
    std::vector<u8> cache_;
    std::vector<u8> stored_;
    std::vector<u8> packed_;
    u32 cached_{kNoGroup};
};

/// Reads a table of the file. The method of the file can compress it.
/// @param offset The byte in the file.
/// @param stored The stored bytes.
/// @param bytes The bytes of the expanded table.
Result<std::vector<u8>> read_table(RandomFile& file, const WiaCompression& c, u64 offset, u64 stored, u64 bytes) {
    if (offset > file.size() || stored > file.size() - offset) {
        return fail(ErrorCode::parse, name_of(file.path()) + " has a table outside the file");
    }
    std::vector<u8> in(static_cast<usize>(stored));
    std::vector<u8> out(static_cast<usize>(bytes));
    if (auto r = file.read(offset, in); !r.ok()) {
        return r.error();
    }
    if (auto r = expand(c, in, out); !r.ok()) {
        return r.error();
    }
    return out;
}

}  // namespace

/// The words after the seed come from the words before them, and four full steps mix them.
PaddingGenerator::PaddingGenerator(std::span<const u8, kSeedBytes> seed) noexcept {
    constexpr usize kSeedWords = kSeedBytes / 4;
    for (usize i = 0; i < kSeedWords; ++i) {
        words_[i] = be32(&seed[i * 4]);
    }
    for (usize i = kSeedWords; i < kWords; ++i) {
        words_[i] = (words_[i - 17] << 23U) ^ (words_[i - 16] >> 9U) ^ words_[i - 1];
    }
    for (int i = 0; i < 4; ++i) {
        advance();
    }
}

/// Each word is the exclusive-or of the word 521 before it and the word 32 before it.
void PaddingGenerator::advance() noexcept {
    for (usize i = 0; i < kWords; ++i) {
        words_[i] ^= words_[i < kLag ? i + kWords - kLag : i - kLag];
    }
}

/// Makes the words of each full step that it skips.
void PaddingGenerator::skip(usize bytes) noexcept {
    at_ += bytes;
    while (at_ >= kWords * 4) {
        advance();
        at_ -= kWords * 4;
    }
}

/// The bytes of a word are bits 24 to 31, 18 to 25, 8 to 15 and 0 to 7.
void PaddingGenerator::fill(std::span<u8> out) noexcept {
    static constexpr std::array<u32, 4> kShifts{24, 18, 8, 0};
    for (u8& b : out) {
        if (at_ == kWords * 4) {
            advance();
            at_ = 0;
        }
        b = static_cast<u8>(words_[at_ / 4] >> kShifts[at_ % 4]);
        ++at_;
    }
}

/// The high bit of the size of a run marks padding, which has only its seed.
Result<void> unpack_rvz(std::span<const u8> in, u64 offset, std::span<u8> out) {
    constexpr u32 kPadding = 0x80000000;
    usize at = 0;
    usize done = 0;
    while (done < out.size()) {
        if (in.size() - at < 4) {
            return fail(ErrorCode::parse, "The RVZ packing ends too early");
        }
        const u32 head = be32(&in[at]);
        at += 4;
        const usize bytes = head & ~kPadding;
        const usize needed = (head & kPadding) != 0 ? PaddingGenerator::kSeedBytes : bytes;
        if (bytes > out.size() - done || needed > in.size() - at) {
            return fail(ErrorCode::parse, "The RVZ packing is damaged");
        }
        if ((head & kPadding) != 0) {
            PaddingGenerator padding(in.subspan(at).first<PaddingGenerator::kSeedBytes>());
            padding.skip(static_cast<usize>((offset + done) % kSector));
            padding.fill(out.subspan(done, bytes));
        } else {
            std::copy_n(in.begin() + static_cast<std::ptrdiff_t>(at), bytes,
                        out.begin() + static_cast<std::ptrdiff_t>(done));
        }
        at += needed;
        done += bytes;
    }
    return {};
}

/// Reads the two headers, the partitions (stored plain), and the tables of the raw ranges and the groups.
Result<std::unique_ptr<PackedByteSource>> open_wia(std::unique_ptr<RandomFile> file, PackedFormat format) {
    const std::string name = name_of(file->path());
    std::array<u8, kFileHeader + kDiscHeader> h{};
    if (auto r = file->read_padded(0, h); !r.ok()) {
        return r.error();
    }
    const u64 size = be64(&h[0x24]);
    const u8* d = &h[kFileHeader];
    const u32 method = be32(d + 4);
    const u32 chunk = be32(d + 12);
    const u32 partitions = be32(d + 0x90);
    const u32 partition_bytes = be32(d + 0x94);
    const u64 partitions_at = be64(d + 0x98);
    const u32 raw_count = be32(d + 0xB4);
    const u64 raw_at = be64(d + 0xB8);
    const u32 raw_stored = be32(d + 0xC0);
    const u32 group_count = be32(d + 0xC4);
    const u64 groups_at = be64(d + 0xC8);
    const u32 groups_stored = be32(d + 0xD0);
    const u8 options = d[0xD4];
    if (chunk < kSector || chunk > kMaxChunk || partitions > 1024 || partition_bytes > 4096 ||
        raw_count > kMaxEntries || group_count > kMaxEntries || options > 7) {
        return fail(ErrorCode::parse, name + " has a damaged header");
    }
    if (method > static_cast<u32>(WiaMethod::zstd)) {
        return fail(ErrorCode::unsupported, name + " has a compression method that is not known");
    }
    WiaCompression compression{static_cast<WiaMethod>(method), {}};
    if (!read_lzma_options({d + 0xD5, options}, compression)) {
        return fail(ErrorCode::parse, name + " has LZMA parameters that are not valid");
    }

    std::vector<WiaRange> ranges;
    // The two data ranges of each partition follow its 16-byte key.
    auto table =
        read_table(*file, {}, partitions_at, u64{partitions} * partition_bytes, u64{partitions} * partition_bytes);
    if (!table.ok()) {
        return table.error();
    }
    for (usize at = 0; at + 48 <= table.value().size() && partition_bytes >= 48; at += partition_bytes) {
        for (usize i = 0; i < 2; ++i) {
            const u8* p = &table.value()[at + 16 + i * 16];
            const u64 start = u64{be32(p)} * kSector;
            ranges.push_back({start, start + u64{be32(p + 4)} * kSector, be32(p + 8), be32(p + 12), true});
        }
    }
    table = read_table(*file, compression, raw_at, raw_stored, u64{raw_count} * 24);
    if (!table.ok()) {
        return table.error();
    }
    for (usize i = 0; i < raw_count; ++i) {
        const u8* p = &table.value()[i * 24];
        const u64 start = be64(p);
        const u64 bytes = be64(p + 8);
        if (start > size || bytes > size - start) {
            return fail(ErrorCode::parse, name + " has a range outside the disc");
        }
        ranges.push_back({start / kSector * kSector, start + bytes, be32(p + 16), be32(p + 20), false});
    }
    std::erase_if(ranges, [](const WiaRange& r) { return r.end <= r.start; });
    std::sort(ranges.begin(), ranges.end(), [](const WiaRange& a, const WiaRange& b) { return a.start < b.start; });
    for (const auto& r : ranges) {
        if (r.group > group_count || r.groups > group_count - r.group) {
            return fail(ErrorCode::parse, name + " has a range without its chunks");
        }
    }

    const bool rvz = format == PackedFormat::rvz;
    const usize entry = rvz ? 12 : 8;
    table = read_table(*file, compression, groups_at, groups_stored, u64{group_count} * entry);
    if (!table.ok()) {
        return table.error();
    }
    std::vector<WiaGroup> groups(group_count);
    for (usize i = 0; i < groups.size(); ++i) {
        const u8* p = &table.value()[i * entry];
        WiaGroup& g = groups[i];
        g.offset = u64{be32(p)} * 4;
        g.stored = be32(p + 4);
        if (rvz) {
            g.compressed = (g.stored & 0x80000000U) != 0;
            g.stored &= 0x7FFFFFFFU;
            g.packed = be32(p + 8);
        }
        if (g.stored != 0 && (g.offset > file->size() || g.stored > file->size() - g.offset || g.packed > kMaxChunk)) {
            return fail(ErrorCode::parse, name + " has a chunk outside the file");
        }
    }
    PackedInfo info;
    info.format = format;
    return std::unique_ptr<PackedByteSource>(
        std::make_unique<WiaSource>(std::move(file), size, chunk, compression, std::move(ranges), std::move(groups),
                                    std::span<const u8, kDiscStart>(d + 16, kDiscStart), std::move(info)));
}

}  // namespace dc::fs::detail
