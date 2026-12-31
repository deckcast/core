// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "wia.hpp"

#include "codecs.hpp"
#include "le_bytes.hpp"
#include "wii_cluster.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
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
    u64 start{0};                    ///< The first byte on the disc.
    u64 end{0};                      ///< The byte after the range.
    u32 group{0};                    ///< The first group.
    u32 groups{0};                   ///< The number of groups.
    std::optional<usize> partition;  ///< The partition, for data that is stored without its encryption.
    u64 data_start{0};               ///< The first byte of the data of the partition on the disc.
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

/// Expands bytes with the method of the file into out. Gives the bytes written.
Result<usize> expand_some(const WiaCompression& c, std::span<const u8> in, std::span<u8> out) {
    switch (c.method) {
        case WiaMethod::purge: return expand_purge(in, out);
        case WiaMethod::bzip2: return bunzip2_block(in, out);
        case WiaMethod::lzma:
        case WiaMethod::lzma2: return raw_lzma_decompress(in, out, c.lzma);
        case WiaMethod::zstd: return zstd_decompress(in, out);
        case WiaMethod::none: break;
    }
    const usize n = std::min(in.size(), out.size());
    std::copy_n(in.begin(), n, out.begin());
    return n;
}

/// Expands bytes with the method of the file into out. The result must fill out.
Result<void> expand(const WiaCompression& c, std::span<const u8> in, std::span<u8> out) {
    const auto n = expand_some(c, in, out);
    if (!n.ok()) {
        return n.error();
    }
    if (n.value() != out.size()) {
        return fail(ErrorCode::parse, "A chunk gives fewer bytes than its size");
    }
    return {};
}

/// A hash that is different from the hash that the data gives.
struct HashException {
    usize at{0};                ///< The byte in the hash blocks of a group, one after the other.
    std::array<u8, 20> hash{};  ///< The hash of the disc.
};

/// Reads one list of exceptions: a 16-bit number and then the entries. It gives the bytes of the list, or no value for
/// a list that is longer than the data.
/// @param base The byte in the hash blocks of the group where the offsets of the list start.
std::optional<usize> read_exceptions(std::span<const u8> in, usize base, std::vector<HashException>& out) {
    constexpr usize kEntry = 22;
    if (in.size() < 2) {
        return std::nullopt;
    }
    const usize count = be16(in.data());
    if (2 + count * kEntry > in.size()) {
        return std::nullopt;
    }
    for (usize i = 0; i < count; ++i) {
        const u8* p = &in[2 + i * kEntry];
        HashException e;
        e.at = base + be16(p);
        std::copy_n(p + 2, e.hash.size(), e.hash.begin());
        out.push_back(e);
    }
    return 2 + count * kEntry;
}

/// The image of a WIA or RVZ file. The last chunk that was expanded stays in memory.
class WiaSource final : public PackedByteSource {
public:
    /// Keeps the file and its tables. The ranges are in the order of the disc.
    WiaSource(std::unique_ptr<RandomFile> file, u64 size, u32 chunk, WiaCompression compression,
              std::vector<WiaRange> ranges, std::vector<WiaGroup> groups, std::vector<AesCbc> keys,
              std::span<const u8, kDiscStart> start, PackedInfo info)
        : PackedByteSource(size, std::move(info)),
          file_(std::move(file)),
          chunk_(chunk),
          compression_(compression),
          ranges_(std::move(ranges)),
          groups_(std::move(groups)),
          keys_(std::move(keys)) {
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
            return read_partition(range, at, out);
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

    /// Copies bytes of a Wii partition. They come from groups of 64 clusters that the reader hashes and encrypts.
    Result<void> read_partition(const WiaRange& range, u64 at, std::span<u8> out) {
        for (usize done = 0; done < out.size();) {
            const u64 in_range = at + done - range.start;
            const u64 start = range.start + in_range / kWiiGroup * kWiiGroup;
            const usize skip = static_cast<usize>(in_range % kWiiGroup);
            const usize n = std::min(out.size() - done, kWiiGroup - skip);
            if (disc_group_at_ != start) {
                disc_group_at_ = kNoOffset;
                if (auto r = make_group(range, start); !r.ok()) {
                    return fail(r.error().code, r.error().message + " in " + name_of(file_->path()));
                }
                disc_group_at_ = start;
            }
            std::memcpy(out.data() + done, disc_group_.data() + skip, n);
            done += n;
        }
        return {};
    }

    /// Makes the 2 MiB of the disc that start at a byte: the data of the chunks, the hashes, the exceptions and the
    /// encryption. A group at the end of the range has zeros after its data.
    Result<void> make_group(const WiaRange& range, u64 start) {
        disc_group_.assign(kWiiGroup, 0);
        exceptions_.clear();
        const u64 end = std::min(range.end, start + kWiiGroup);
        // A chunk can be larger or smaller than a group. Both are whole clusters.
        for (u64 at = start; at < end;) {
            const u64 index = (at - range.start) / chunk_;
            const u64 chunk_start = range.start + index * chunk_;
            const u64 chunk_end = std::min(chunk_start + chunk_, range.end);
            if (index >= range.groups) {
                return fail(ErrorCode::parse, "The file has too few chunks");
            }
            if (auto r = load_partition_chunk(range, range.group + static_cast<u32>(index), chunk_start, chunk_end);
                !r.ok()) {
                return r;
            }
            const u64 stop = std::min(chunk_end, end);
            for (u64 cluster = at; cluster < stop; cluster += kWiiCluster) {
                const usize from = static_cast<usize>((cluster - chunk_start) / kWiiCluster) * kWiiClusterData;
                std::memcpy(&disc_group_[static_cast<usize>(cluster - start) + kWiiClusterHashes], &chunk_data_[from],
                            kWiiClusterData);
            }
            const usize list = static_cast<usize>((at - chunk_start) / kWiiGroup);
            const usize base = static_cast<usize>((at - start) / kWiiCluster) * kWiiClusterHashes;
            for (HashException e : chunk_exceptions_[list]) {
                e.at += base;
                exceptions_.push_back(e);
            }
            at = stop;
        }
        hash_wii_group(std::span<u8, kWiiGroup>(disc_group_));
        for (const HashException& e : exceptions_) {
            const usize cluster = e.at / kWiiClusterHashes;
            const usize in_cluster = e.at % kWiiClusterHashes;
            if (cluster < kWiiGroupClusters && in_cluster + e.hash.size() <= kWiiClusterHashes) {
                std::copy(e.hash.begin(), e.hash.end(), &disc_group_[cluster * kWiiCluster + in_cluster]);
            }
        }
        if (!encrypt_wii_clusters(keys_[*range.partition], disc_group_)) {
            return fail(ErrorCode::unsupported, "This build cannot make the encryption of a Wii disc");
        }
        return {};
    }

    /// Expands a chunk of a partition: the lists of exceptions, one for each 2 MiB, and then the data.
    Result<void> load_partition_chunk(const WiaRange& range, u32 group_index, u64 start, u64 end) {
        if (partition_chunk_ == group_index) {
            return {};
        }
        partition_chunk_ = kNoGroup;
        const WiaGroup& group = groups_[group_index];
        const usize lists = std::max<usize>(1, chunk_ / kWiiGroup);
        chunk_exceptions_.assign(lists, {});
        chunk_data_.assign(static_cast<usize>((end - start) / kWiiCluster) * kWiiClusterData, 0);
        if (group.stored != 0) {
            stored_.resize(group.stored);
            if (auto r = file_->read(group.offset, stored_); !r.ok()) {
                return r;
            }
            const WiaCompression method = group.compressed ? compression_ : WiaCompression{};
            // The simple methods keep the lists plain before the data. The others compress both.
            const bool plain_lists = method.method == WiaMethod::none || method.method == WiaMethod::purge;
            if (!plain_lists) {
                constexpr usize kMaxList = 2 + 22 * 3328;
                packed_.resize(lists * kMaxList + std::max<usize>(chunk_data_.size(), group.packed));
                const auto n = expand_some(method, stored_, packed_);
                if (!n.ok()) {
                    return n.error();
                }
                packed_.resize(n.value());
            }
            std::span<const u8> rest(plain_lists ? stored_ : packed_);
            usize used = 0;
            for (auto& list : chunk_exceptions_) {
                const auto n = read_exceptions(rest.subspan(used), 0, list);
                if (!n) {
                    return fail(ErrorCode::parse, "A chunk has a damaged list of hashes");
                }
                used += *n;
            }
            if (plain_lists) {
                used = std::min((used + 3) / 4 * 4, rest.size());
            }
            rest = rest.subspan(used);
            // The padding of RVZ counts only the data of the partition, without the hashes.
            const u64 data_offset = (start - range.data_start) / kWiiCluster * kWiiClusterData;
            const auto r = group.packed != 0 ? unpack_rvz(rest, data_offset, chunk_data_)
                                             : expand(method.method == WiaMethod::purge ? method : WiaCompression{},
                                                      rest, chunk_data_);
            if (!r.ok()) {
                return r;
            }
        }
        partition_chunk_ = group_index;
        return {};
    }

    static constexpr u32 kNoGroup = 0xFFFFFFFF;
    static constexpr u64 kNoOffset = ~u64{0};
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

    // The Wii partitions.
    std::vector<AesCbc> keys_;  ///< The title keys, by partition.
    std::vector<u8> chunk_data_;
    std::vector<std::vector<HashException>> chunk_exceptions_;
    u32 partition_chunk_{kNoGroup};
    std::vector<HashException> exceptions_;
    std::vector<u8> disc_group_;
    u64 disc_group_at_{kNoOffset};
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
    std::vector<AesCbc> keys;
    for (usize at = 0; at + 48 <= table.value().size() && partition_bytes >= 48; at += partition_bytes) {
        const u8* row = &table.value()[at];
        DiscKey key{};
        std::copy_n(row, key.size(), key.begin());
        keys.emplace_back(key, AesCbc::Mode::encrypt);
        const u64 data_start = u64{be32(row + 16)} * kSector;
        for (usize i = 0; i < 2; ++i) {
            const u8* p = row + 16 + i * 16;
            const u64 start = u64{be32(p)} * kSector;
            const u64 end = std::min(size, start + u64{be32(p + 4)} * kSector);
            ranges.push_back({start, end, be32(p + 8), be32(p + 12), keys.size() - 1, std::min(data_start, start)});
        }
    }
    if (!keys.empty() && chunk % kWiiGroup != 0 && kWiiGroup % chunk != 0) {
        return fail(ErrorCode::parse, name + " has a chunk size that does not agree with the groups of a Wii disc");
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
        ranges.push_back({start / kSector * kSector, start + bytes, be32(p + 16), be32(p + 20), std::nullopt, 0});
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
    return std::unique_ptr<PackedByteSource>(std::make_unique<WiaSource>(
        std::move(file), size, chunk, compression, std::move(ranges), std::move(groups), std::move(keys),
        std::span<const u8, kDiscStart>(d + 16, kDiscStart), std::move(info)));
}

}  // namespace dc::fs::detail
