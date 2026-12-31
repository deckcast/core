// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The partitions of a disc as folders, and the readers of Wii and PlayStation 3 discs. The Wii layout is from
// wiibrew.org/wiki/Wii_disc. See the format note console-discs-format.md for each fact.

#include <deckcast/fs/encrypted_disc.hpp>

#include <deckcast/base/crypto.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/nintendo_disc.hpp>

#include "byte_source.hpp"
#include "disc_crypto.hpp"
#include "le_bytes.hpp"
#include "text_codec.hpp"
#include "wii_cluster.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>

namespace dc::fs {

using detail::AesCbc;
using detail::AesIv;
using detail::be32;

namespace {

/// The bits of Entry::id that hold the ID in the partition. The bits above them hold the number of the partition.
constexpr unsigned kPartShift = 48;
constexpr u64 kInnerMask = (u64{1} << kPartShift) - 1;

/// The bytes of a source.
u64 bytes_of(const BlockSource& source) {
    return source.block_count() * source.block_size();
}

/// The data of a Wii partition: the user bytes of its clusters, decrypted. The last cluster stays in memory.
class WiiPartitionSource final : public detail::ByteSource {
public:
    /// Keeps the disc.
    /// @param disc The disc.
    /// @param offset The first byte of the first cluster on the disc.
    /// @param clusters The number of clusters.
    /// @param key The title key.
    WiiPartitionSource(BlockSource& disc, u64 offset, u64 clusters, const DiscKey& key)
        : ByteSource(clusters * detail::kWiiClusterData, 2048),
          disc_(disc),
          offset_(offset),
          aes_(key, AesCbc::Mode::decrypt) {}

    /// Tells if the first data block has the hash that the hash block of its cluster gives, so that the key is right.
    [[nodiscard]] bool key_is_right() {
        if (!load(0).ok()) {
            return false;
        }
        const auto hash =
            sha1({reinterpret_cast<const char*>(cluster_.data() + detail::kWiiClusterHashes), detail::kWiiHashedBlock});
        return std::equal(hash.begin(), hash.end(), cluster_.begin());
    }

protected:
    /// Copies the bytes from each cluster.
    Result<void> read_at(u64 offset, std::span<u8> out) override {
        for (usize done = 0; done < out.size();) {
            const u64 at = offset + done;
            if (auto r = load(at / detail::kWiiClusterData); !r.ok()) {
                return r;
            }
            const usize skip = static_cast<usize>(at % detail::kWiiClusterData);
            const usize n = std::min(out.size() - done, detail::kWiiClusterData - skip);
            std::memcpy(out.data() + done, cluster_.data() + detail::kWiiClusterHashes + skip, n);
            done += n;
        }
        return {};
    }

private:
    /// Reads and decrypts a cluster: the hashes with an IV of zeros, and the data with an IV from the encrypted hashes.
    Result<void> load(u64 index) {
        if (loaded_ == index) {
            return {};
        }
        loaded_ = ~u64{0};
        if (auto r = disc_.read_bytes(offset_ + index * detail::kWiiCluster, encrypted_); !r.ok()) {
            return r;
        }
        const std::span<const u8> in(encrypted_);
        const std::span<u8> out(cluster_);
        if (!aes_.run({}, in.first(detail::kWiiClusterHashes), out.first(detail::kWiiClusterHashes)) ||
            !aes_.run(detail::wii_data_iv(in), in.subspan(detail::kWiiClusterHashes),
                      out.subspan(detail::kWiiClusterHashes))) {
            return fail(ErrorCode::unsupported, "This build cannot decrypt discs");
        }
        loaded_ = index;
        return {};
    }

    BlockSource& disc_;
    u64 offset_;
    AesCbc aes_;
    std::vector<u8> encrypted_ = std::vector<u8>(detail::kWiiCluster);
    std::vector<u8> cluster_ = std::vector<u8>(detail::kWiiCluster);
    u64 loaded_{~u64{0}};
};

/// Gives the folder name of a Wii partition type.
std::string wii_partition_name(u32 type) {
    switch (type) {
        case 0: return "DATA";
        case 1: return "UPDATE";
        case 2: return "CHANNEL";
        default: break;
    }
    // Other types are the four letters of a game code (the Virtual Console games of a disc).
    std::string name;
    for (unsigned shift = 32; shift > 0; shift -= 8) {
        const auto c = static_cast<char>(type >> (shift - 8) & 0xFFU);
        if (c <= ' ' || c > 'z' || c == '/' || c == '\\') {
            return "PARTITION";
        }
        name.push_back(c);
    }
    return name;
}

/// Makes the source of a Wii partition with the key that is right, or gives nullptr.
std::unique_ptr<WiiPartitionSource> unlock_wii_partition(BlockSource& disc, u64 partition,
                                                         std::span<const DiscKey> keys) {
    std::array<u8, 0x2C0> head{};
    if (!disc.read_bytes(partition, head).ok()) {
        return nullptr;
    }
    const u64 data = partition + (u64{be32(&head[0x2B8])} << 2U);
    const u64 bytes = u64{be32(&head[0x2BC])} << 2U;
    const u64 size = bytes_of(disc);
    if (data >= size || bytes < detail::kWiiCluster) {
        return nullptr;
    }
    // An image can end before the end of a partition, because the rest is empty.
    const u64 clusters = std::min(bytes, size - data) / detail::kWiiCluster;
    for (const DiscKey& key : keys) {
        for (const DiscKey& title : {detail::ticket_key(head, key), key}) {
            auto source = std::make_unique<WiiPartitionSource>(disc, data, clusters, title);
            if (source->key_is_right()) {
                return source;
            }
        }
    }
    return nullptr;
}

/// A PlayStation 3 disc whose encrypted parts are decrypted. Without a key, a read of these parts fails.
class Ps3Source final : public BlockSource {
public:
    /// A range of encrypted sectors.
    struct Range {
        u64 first{0};
        u64 end{0};
    };

    /// Keeps the disc and its encrypted ranges, in order.
    Ps3Source(std::unique_ptr<BlockSource> disc, std::vector<Range> ranges)
        : disc_(std::move(disc)), ranges_(std::move(ranges)) {}

    /// Selects a key.
    void set_key(const DiscKey& key) { aes_.emplace(key, AesCbc::Mode::decrypt); }
    /// Removes the key.
    void clear_key() { aes_.reset(); }

    /// Gives the size of one block.
    [[nodiscard]] u32 block_size() const noexcept override { return disc_->block_size(); }
    /// Gives the blocks of the disc.
    [[nodiscard]] u64 block_count() const noexcept override { return disc_->block_count(); }

    /// Reads the sectors, then decrypts each sector of an encrypted range. The IV is the number of the sector.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        if (!aes_ && std::any_of(ranges_.begin(), ranges_.end(),
                                 [&](const Range& r) { return first < r.end && first + count > r.first; })) {
            return fail(ErrorCode::unsupported, "This part of the disc is encrypted. It needs the key of the disc");
        }
        if (auto r = disc_->read(first, count, out); !r.ok()) {
            return r;
        }
        for (const Range& range : ranges_) {
            for (u64 s = std::max(first, range.first); s < std::min(first + count, range.end); ++s) {
                AesIv iv{};
                detail::put_be32(&iv[12], static_cast<u32>(s));
                const auto sector = out.subspan(static_cast<usize>(s - first) * block_size(), block_size());
                if (!aes_->run(iv, sector, sector)) {
                    return fail(ErrorCode::unsupported, "This build cannot decrypt discs");
                }
            }
        }
        return {};
    }

private:
    std::unique_ptr<BlockSource> disc_;
    std::vector<Range> ranges_;
    std::optional<AesCbc> aes_;
};

/// Reads the table in sector 0: the number of plain ranges, a zero, then the first and the last sector of each plain
/// range. The sectors between two plain ranges are encrypted. A sector 0 with other data gives no range.
std::vector<Ps3Source::Range> ps3_ranges(BlockSource& source) {
    std::vector<u8> sector(source.block_size());
    if (source.block_size() != 2048 || source.block_count() == 0 || !source.read(0, 1, sector).ok()) {
        return {};
    }
    const usize count = be32(sector.data());
    if (count < 2 || count > (sector.size() - 8) / 8 || be32(&sector[4]) != 0) {
        return {};
    }
    std::vector<Ps3Source::Range> out;
    u64 next = 0;
    for (usize i = 0; i < count; ++i) {
        const u64 first = be32(&sector[8 + i * 8]);
        const u64 last = be32(&sector[12 + i * 8]);
        if ((i == 0 && first != 0) || (i > 0 && first < next) || last < first) {
            return {};
        }
        if (i > 0 && first > next) {
            out.push_back({next, first});
        }
        next = last + 1;
    }
    return out;
}

/// Tells if a disc has the name of the system in sector 1, or the file that each PlayStation 3 disc has. The table in
/// sector 0 is only a few numbers, which another disc can have too.
bool has_ps3_name(BlockSource& source) {
    constexpr std::string_view kName = "PlayStation3";
    std::array<u8, kName.size()> text{};
    if (source.read_bytes(2048, text).ok() && std::equal(kName.begin(), kName.end(), text.begin())) {
        return true;
    }
    auto volume = open_iso9660(source);
    return volume.ok() && volume.value().find("/PS3_DISC.SFB").ok();
}

/// Tells if the program of a PlayStation 3 disc starts with its signature, so that the source gives plain data.
bool ps3_program_is_plain(BlockSource& source) {
    constexpr std::array<u8, 4> kSignature{'S', 'C', 'E', 0};
    auto volume = open_iso9660(source);
    if (!volume.ok()) {
        return false;
    }
    const auto program = volume.value().find("/PS3_GAME/USRDIR/EBOOT.BIN");
    std::array<u8, 4> head{};
    return program.ok() && volume.value().read(program.value(), 0, head).ok() && head == kSignature;
}

}  // namespace

/// Finds a free name, then keeps the partition.
void PartitionedVolume::add(std::string name, std::unique_ptr<BlockSource> source, std::unique_ptr<Volume> volume) {
    /// Tells if a partition has a name.
    const auto used = [this](const std::string& n) {
        return std::any_of(parts_.begin(), parts_.end(), [&n](const Part& p) { return p.name == n; });
    };
    std::string free = name;
    for (int i = 2; used(free); ++i) {
        free = name + " " + std::to_string(i);
    }
    parts_.push_back({std::move(free), std::move(source), std::move(volume)});
}

/// The high bits of the ID give the partition, and the other bits give the ID in it.
PartitionedVolume::Part* PartitionedVolume::part_of(Entry& entry) {
    const u64 number = entry.id >> kPartShift;
    if (number == 0 || number > parts_.size()) {
        return nullptr;
    }
    entry.id &= kInnerMask;
    return &parts_[static_cast<usize>(number - 1)];
}

/// The root has one folder for each partition. The contents of a partition are those of its volume, with other IDs.
Result<std::vector<Entry>> PartitionedVolume::list(const Entry& folder) {
    std::vector<Entry> out;
    if (folder.folder && folder.id == 0) {
        for (usize i = 0; i < parts_.size(); ++i) {
            Entry e;
            e.name = parts_[i].name;
            e.folder = true;
            e.id = u64{i + 1} << kPartShift;
            out.push_back(std::move(e));
        }
        return out;
    }
    Entry inner = folder;
    Part* part = part_of(inner);
    if (part == nullptr) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder of this volume");
    }
    auto listed = part->volume->list(inner.id == 0 ? part->volume->root() : inner);
    if (listed.ok()) {
        for (Entry& e : listed.value()) {
            e.id |= folder.id & ~kInnerMask;
        }
    }
    return listed;
}

/// The volume of the partition reads the file.
Result<usize> PartitionedVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    Entry inner = file;
    Part* part = part_of(inner);
    if (part == nullptr || file.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is not a file of this volume");
    }
    return part->volume->read(inner, offset, out);
}

/// The names of game discs are ASCII text.
bool PartitionedVolume::names_match(std::string_view entry_name, std::string_view path_part) const {
    return detail::same_name_ascii(entry_name, path_part);
}

/// Four tables of partitions, each with a number of entries and an offset. All offsets are in units of 4 bytes.
Result<std::unique_ptr<PartitionedVolume>> open_wii_disc(BlockSource& source, std::span<const DiscKey> keys) {
    constexpr u64 kTables = 0x40000;
    constexpr u32 kMaxPartitions = 64;
    const auto header = read_nintendo_header(source);
    std::array<u8, 32> tables{};
    if (!header || header->kind != NintendoDiscKind::wii || bytes_of(source) < kTables + tables.size()) {
        return fail(ErrorCode::parse, "The source has no Wii disc");
    }
    if (auto r = source.read_bytes(kTables, tables); !r.ok()) {
        return r.error();
    }
    auto volume = std::make_unique<PartitionedVolume>();
    std::optional<Error> damage;
    for (usize t = 0; t < 4; ++t) {
        const u32 count = std::min(be32(&tables[t * 8]), kMaxPartitions);
        const u64 at = u64{be32(&tables[t * 8 + 4])} << 2U;
        std::vector<u8> rows(usize{count} * 8);
        if (count == 0 || at + rows.size() > bytes_of(source) || !source.read_bytes(at, rows).ok()) {
            continue;
        }
        for (usize i = 0; i < count; ++i) {
            auto data = unlock_wii_partition(source, u64{be32(&rows[i * 8])} << 2U, keys);
            if (data == nullptr) {
                volume->add_locked();
                continue;
            }
            auto files = open_nintendo_disc(*data);
            if (!files.ok()) {
                // A damaged partition does not hide the others.
                if (!damage) {
                    damage = files.error();
                }
                continue;
            }
            volume->add(wii_partition_name(be32(&rows[i * 8 + 4])), std::move(data),
                        std::make_unique<NintendoVolume>(std::move(files).value()));
        }
    }
    if (damage && volume->size() == 0) {
        return *damage;
    }
    return volume;
}

/// Tries the disc without a key first: many images are already decrypted.
Ps3Disc open_ps3_disc(std::unique_ptr<BlockSource>& source, std::span<const DiscKey> keys) {
    auto ranges = ps3_ranges(*source);
    if (ranges.empty()) {
        return Ps3Disc::other;
    }
    if (!has_ps3_name(*source)) {
        return Ps3Disc::other;
    }
    if (ps3_program_is_plain(*source)) {
        return Ps3Disc::plain;
    }
    auto disc = std::make_unique<Ps3Source>(std::move(source), std::move(ranges));
    Ps3Disc result = Ps3Disc::locked;
    for (const DiscKey& key : keys) {
        disc->set_key(key);
        if (ps3_program_is_plain(*disc)) {
            result = Ps3Disc::decrypted;
            break;
        }
        disc->clear_key();
    }
    source = std::move(disc);
    return result;
}

}  // namespace dc::fs
