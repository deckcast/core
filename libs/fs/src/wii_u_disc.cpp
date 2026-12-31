// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The reader of Wii U discs. The layout of the file table is from wiiubrew.org/wiki/FST. The other facts come from the
// format note console-discs-format.md, whose source for them is a description of the behavior of another program. No
// image of a real disc was available for a test.

#include <deckcast/fs/encrypted_disc.hpp>

#include <deckcast/base/crypto.hpp>
#include <deckcast/fs/record_volume.hpp>

#include "disc_crypto.hpp"
#include "disc_text.hpp"
#include "le_bytes.hpp"
#include "text_codec.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace dc::fs {

using detail::AesCbc;
using detail::AesIv;
using detail::be16;
using detail::be24;
using detail::be32;

namespace {

/// The bytes of a sector of the disc.
constexpr u64 kSector = 0x8000;
/// The place of the partition table, which the key of the disc encrypts.
constexpr u64 kTableAt = 0x18000;
/// The signature at the start of the decrypted partition table.
constexpr u32 kTableMagic = 0xCCA6E67B;
/// The signature of a file table: "FST" and a zero byte.
constexpr u32 kFstMagic = 0x46535400;
/// The largest file table that the reader accepts.
constexpr usize kMaxFst = usize{64} << 20U;
/// The bytes of a block with hashes, of its hashes, and of its data.
constexpr usize kHashedBlock = 0x10000;
constexpr usize kHashes = 0x400;
constexpr usize kHashedData = kHashedBlock - kHashes;
/// The blocks that one table of H0 hashes is for.
constexpr u64 kHashFan = 16;
/// The size of a hash.
constexpr usize kHash = 20;

/// What the reader keeps for a file of a partition.
struct WiiUFile {
    u64 data_start{0};   ///< The first byte of the cluster on the disc.
    u64 offset{0};       ///< The offset of the file in the data of the cluster.
    u16 cluster{0};      ///< The number of the cluster.
    bool hashed{false};  ///< The cluster has blocks with hashes.
};

/// The files of one partition.
class WiiUVolume final : public RecordVolume<WiiUFile> {
public:
    /// Reads the file table of a partition. A key that is not right gives not_found.
    /// @param disc The disc.
    /// @param partition The sector number of the partition table entry.
    /// @param key The key of the partition.
    static Result<std::unique_ptr<WiiUVolume>> open(BlockSource& disc, u64 partition, const DiscKey& key) {
        std::unique_ptr<WiiUVolume> volume(new WiiUVolume(disc, key));
        if (auto r = volume->read_table(partition); !r.ok()) {
            return r.error();
        }
        return volume;
    }

    /// Decrypts the blocks of a file and copies the bytes.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override {
        const Record* rec = record_of(file);
        if (rec == nullptr || rec->entry.folder) {
            return fail(ErrorCode::invalid_argument, "The entry is not a file of this volume");
        }
        if (offset >= rec->entry.size) {
            return usize{0};
        }
        const usize total = static_cast<usize>(std::min<u64>(out.size(), rec->entry.size - offset));
        const usize block_data = rec->file.hashed ? kHashedData : static_cast<usize>(kSector);
        for (usize done = 0; done < total;) {
            const u64 at = rec->file.offset + offset + done;
            if (auto r = load(rec->file, at / block_data); !r.ok()) {
                return r.error();
            }
            const usize skip = static_cast<usize>(at % block_data);
            const usize n = std::min(total - done, block_data - skip);
            std::memcpy(out.data() + done, data_.data() + skip, n);
            done += n;
        }
        return total;
    }

private:
    /// Keeps the disc and the key.
    WiiUVolume(BlockSource& disc, const DiscKey& key) : RecordVolume(disc), aes_(key, AesCbc::Mode::decrypt) {
        root_.folder = true;
    }

    /// Reads and decrypts bytes of the disc with an IV that starts with the number of a cluster.
    Result<void> read_encrypted(u64 at, u16 cluster, std::span<u8> out) {
        encrypted_.resize(out.size());
        if (auto r = source_->read_bytes(at, encrypted_); !r.ok()) {
            return r;
        }
        AesIv iv{};
        detail::put_be16(iv.data(), cluster);
        if (!aes_.run(iv, encrypted_, out)) {
            return fail(ErrorCode::unsupported, "This build cannot decrypt discs");
        }
        return {};
    }

    /// Reads one block of a cluster into data_.
    Result<void> load(const WiiUFile& file, u64 block) {
        const u64 at = file.data_start + block * (file.hashed ? kHashedBlock : kSector);
        if (loaded_ == at) {
            return {};
        }
        loaded_ = ~u64{0};
        if (!file.hashed) {
            data_.resize(static_cast<usize>(kSector));
            if (auto r = read_encrypted(at, file.cluster, data_); !r.ok()) {
                return r;
            }
            loaded_ = at;
            return {};
        }
        std::array<u8, kHashes> hashes{};
        if (auto r = read_encrypted(at, file.cluster, hashes); !r.ok()) {
            return r;
        }
        // The IV of the data is the H0 hash of the block. The first block of 16 has the number of the cluster in it.
        std::array<u8, kHash> hash{};
        std::copy_n(&hashes[static_cast<usize>(block % kHashFan) * kHash], kHash, hash.begin());
        if (block % kHashFan == 0) {
            hash[1] = static_cast<u8>(hash[1] ^ (file.cluster & 0xFFU));
        }
        encrypted_.resize(kHashedData);
        if (auto r = source_->read_bytes(at + kHashes, encrypted_); !r.ok()) {
            return r;
        }
        AesIv iv{};
        std::copy_n(hash.begin(), iv.size(), iv.begin());
        data_.resize(kHashedData);
        if (!aes_.run(iv, encrypted_, data_)) {
            return fail(ErrorCode::unsupported, "This build cannot decrypt discs");
        }
        if (sha1({reinterpret_cast<const char*>(data_.data()), data_.size()}) != hash) {
            return fail(ErrorCode::parse, "The data of a block does not agree with its hash");
        }
        loaded_ = at;
        return {};
    }

    /// Reads the first bytes of the file table. The chain of the cipher goes over the complete table.
    Result<std::vector<u8>> table_bytes(u64 at, usize bytes) {
        std::vector<u8> out((bytes + kSector - 1) / kSector * kSector);
        if (out.size() > kMaxFst || at + out.size() > source_->block_count() * source_->block_size()) {
            return fail(ErrorCode::parse, "A file table is outside the disc");
        }
        if (auto r = read_encrypted(at, 0, out); !r.ok()) {
            return r.error();
        }
        return out;
    }

    /// Reads the file table: a header, the clusters, the entries in depth-first order, and the names.
    Result<void> read_table(u64 partition) {
        constexpr usize kHead = 0x20;
        constexpr usize kEntry = 0x10;
        const u64 at = (partition + 1) * kSector;
        auto table = table_bytes(at, 1);
        if (!table.ok()) {
            return table.error();
        }
        if (be32(table.value().data()) != kFstMagic) {
            return fail(ErrorCode::not_found, "The key does not open the partition");
        }
        const u64 factor = be32(&table.value()[4]);
        const usize clusters = be32(&table.value()[8]);
        const u64 entries_at = kHead + u64{clusters} * kHead;
        if (clusters > 0xFFFF) {
            return fail(ErrorCode::parse, "A file table is damaged");
        }
        table = table_bytes(at, static_cast<usize>(entries_at) + kEntry);
        if (!table.ok()) {
            return table.error();
        }
        const u64 count = be32(&table.value()[static_cast<usize>(entries_at) + 8]);
        const u64 names_at = entries_at + count * kEntry;
        if (count == 0 || names_at > kMaxFst) {
            return fail(ErrorCode::parse, "A file table is damaged");
        }
        table = table_bytes(at, static_cast<usize>(names_at));
        if (!table.ok()) {
            return table.error();
        }
        // The names end after the last name, which can be at most 512 bytes long.
        u64 last_name = 0;
        for (u64 i = 1; i < count; ++i) {
            last_name = std::max<u64>(last_name, be24(&table.value()[static_cast<usize>(entries_at + i * kEntry) + 1]));
        }
        table = table_bytes(at, static_cast<usize>(names_at + last_name) + 512);
        if (!table.ok()) {
            return table.error();
        }
        const std::span<const u8> fst(table.value());

        /// An open folder, with the number of the entry after its contents.
        struct Open {
            u64 id;
            u64 end;
        };
        std::vector<Open> open{{0, count}};
        for (u64 i = 1; i < count; ++i) {
            while (i >= open.back().end) {
                open.pop_back();
            }
            const auto row = fst.subspan(static_cast<usize>(entries_at + i * kEntry), kEntry);
            // Bit 7 of the type marks an entry whose data is not on the disc.
            const bool folder = (row[0] & 1U) != 0;
            const bool absent = (row[0] & 0x80U) != 0;
            const u16 cluster = be16(&row[14]);
            Record rec;
            rec.entry.name = detail::file_name_text(fst.subspan(static_cast<usize>(names_at) + be24(&row[1]), 512));
            rec.entry.folder = folder;
            if (folder) {
                const u64 end = be32(&row[8]);
                if (end <= i || end > open.back().end) {
                    return fail(ErrorCode::parse, "A file table has a damaged folder");
                }
                open.push_back({add_record(open.back().id, std::move(rec)), end});
                continue;
            }
            if (absent || cluster >= clusters) {
                continue;
            }
            const u8* info = &fst[kHead + usize{cluster} * kHead];
            const u64 sector = be32(info);
            const u16 flags = be16(&row[12]);
            rec.entry.size = be32(&row[8]);
            rec.file.cluster = cluster;
            rec.file.offset = be32(&row[4]) * factor;
            rec.file.hashed = (flags & 0x0440U) != 0 || (be32(info + 16) == 0x400 && info[20] == 2);
            rec.file.data_start = (partition + (sector > 0 ? sector : 1)) * kSector;
            add_record(open.back().id, std::move(rec));
        }
        return {};
    }

    AesCbc aes_;
    std::vector<u8> encrypted_;
    std::vector<u8> data_;
    u64 loaded_{~u64{0}};  ///< The place of the block in data_.
};

/// Adds the title key of each ticket (title.tik) of a partition to a list, one for each common key.
void collect_title_keys(WiiUVolume& volume, std::span<const DiscKey> common, std::vector<DiscKey>& out) {
    (void)volume.walk([&](const std::string&, const Entry& e) {
        std::array<u8, detail::kTicketBytes> ticket{};
        if (!e.folder && detail::same_name_ascii(e.name, "title.tik") && e.size >= ticket.size() &&
            volume.read(e, 0, ticket).ok()) {
            for (const DiscKey& key : common) {
                out.push_back(detail::ticket_key(ticket, key));
            }
        }
        return true;
    });
}

/// An entry of the partition table.
struct WiiUPartition {
    std::string name;
    u64 sector{0};
};

/// Decrypts the partition table with the key that is right. It gives that key, or no value.
std::optional<DiscKey> read_partition_table(BlockSource& source, std::span<const DiscKey> keys,
                                            std::vector<WiiUPartition>& out) {
    std::vector<u8> encrypted(static_cast<usize>(kSector));
    std::vector<u8> table(encrypted.size());
    if (!source.read_bytes(kTableAt, encrypted).ok()) {
        return std::nullopt;
    }
    for (const DiscKey& key : keys) {
        if (!AesCbc(key, AesCbc::Mode::decrypt).run({}, encrypted, table) || be32(table.data()) != kTableMagic) {
            continue;
        }
        constexpr usize kFirst = 0x800;
        constexpr usize kRow = 0x80;
        const usize count = std::min<usize>(be32(&table[0x1C]), (table.size() - kFirst) / kRow);
        for (usize i = 0; i < count; ++i) {
            const std::span<const u8> row(&table[kFirst + i * kRow], kRow);
            out.push_back({detail::field_text(row.first(0x19)), be32(&row[0x20])});
        }
        return key;
    }
    return std::nullopt;
}

}  // namespace

/// The first sector of the disc is plain text.
bool has_wii_u_disc(BlockSource& source) {
    std::array<u8, 4> text{};
    return source.block_count() * source.block_size() > kTableAt + kSector && source.read_bytes(0, text).ok() &&
           std::memcmp(text.data(), "WUP-", text.size()) == 0;
}

/// The key of the disc opens the system partitions, which have the tickets of the game partitions. Thus the system
/// partitions come first.
Result<std::unique_ptr<PartitionedVolume>> open_wii_u_disc(BlockSource& source, std::span<const DiscKey> keys) {
    if (!has_wii_u_disc(source)) {
        return fail(ErrorCode::parse, "The source has no Wii U disc");
    }
    auto volume = std::make_unique<PartitionedVolume>();
    std::vector<WiiUPartition> partitions;
    const auto disc_key = read_partition_table(source, keys, partitions);
    if (!disc_key) {
        volume->add_locked();
        return volume;
    }
    std::vector<DiscKey> usable{*disc_key};
    std::vector<WiiUPartition> later;
    for (const auto& p : partitions) {
        auto files = WiiUVolume::open(source, p.sector, *disc_key);
        if (!files.ok()) {
            later.push_back(p);
            continue;
        }
        collect_title_keys(*files.value(), keys, usable);
        volume->add(p.name, nullptr, std::move(files).value());
    }
    for (const auto& p : later) {
        bool opened = false;
        for (usize i = 1; i < usable.size() && !opened; ++i) {
            auto files = WiiUVolume::open(source, p.sector, usable[i]);
            if (files.ok()) {
                volume->add(p.name, nullptr, std::move(files).value());
                opened = true;
            }
        }
        if (!opened) {
            volume->add_locked();
        }
    }
    return volume;
}

}  // namespace dc::fs
