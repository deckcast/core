// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/apple2.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <optional>

namespace dc::fs {
namespace {

/// The bytes of an Apple II sector.
constexpr u64 kSector = 256;
/// The bytes of a ProDOS block.
constexpr u64 kBlock = 512;
/// The sectors of a 5.25-inch track.
constexpr u32 kSectorsPerTrack = 16;
/// The extent block of a part without storage: it reads as zeros.
constexpr u64 kHole = ~u64{0};
/// The bytes of a ProDOS directory entry.
constexpr usize kEntryBytes = 39;
/// The entries of a ProDOS directory block.
constexpr usize kEntriesPerBlock = 13;
/// The deepest folder that the reader follows.
constexpr u32 kMaxDepth = 32;

/// The physical sector of each DOS 3.3 logical sector.
constexpr std::array<u8, 16> kDosToPhysical{0, 13, 11, 9, 7, 5, 3, 1, 14, 12, 10, 8, 6, 4, 2, 15};
/// The physical sector of each ProDOS logical sector (half block).
constexpr std::array<u8, 16> kProdosToPhysical{0, 2, 4, 6, 8, 10, 12, 14, 1, 3, 5, 7, 9, 11, 13, 15};

/// Gives the inverse of a sector table.
constexpr std::array<u8, 16> inverse(const std::array<u8, 16>& table) noexcept {
    std::array<u8, 16> out{};
    for (u8 i = 0; i < 16; ++i) {
        out[table[i]] = i;
    }
    return out;
}

/// The DOS 3.3 logical sector of each physical sector.
constexpr std::array<u8, 16> kPhysicalToDos = inverse(kDosToPhysical);
/// The ProDOS logical sector of each physical sector.
constexpr std::array<u8, 16> kPhysicalToProdos = inverse(kProdosToPhysical);

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Reads a little-endian 24-bit value.
u32 le24(const u8* p) noexcept {
    return le16(p) | (u32{p[2]} << 16U);
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return le16(p) | (le16(p + 2) << 16U);
}

/// Gives the date of a ProDOS date and time (4 bytes: the date word, the minute and the hour).
DateTime prodos_date(const u8* p) {
    DateTime d;
    const u32 date = le16(p);
    const u32 day = date & 31U;
    const u32 month = (date >> 5U) & 15U;
    const u32 year = date >> 9U;
    if (day == 0 || month == 0 || month > 12 || p[2] > 59 || p[3] > 23) {
        return d;
    }
    d.year = static_cast<int>(year < 40 ? 2000 + year : 1900 + year);
    d.month = static_cast<int>(month);
    d.day = static_cast<int>(day);
    d.hour = p[3];
    d.minute = p[2];
    return d;
}

/// Gives the ProDOS name of a file type, for example "SYS", or "$XX".
std::string prodos_type_name(u8 type) {
    switch (type) {
        case 0x00: return "NON";
        case 0x04: return "TXT";
        case 0x06: return "BIN";
        case 0x0F: return "DIR";
        case 0x19: return "ADB";
        case 0x1A: return "AWP";
        case 0x1B: return "ASP";
        case 0xB3: return "S16";
        case 0xD8: return "SND";
        case 0xEF: return "PAS";
        case 0xF0: return "CMD";
        case 0xFA: return "INT";
        case 0xFB: return "IVR";
        case 0xFC: return "BAS";
        case 0xFD: return "VAR";
        case 0xFE: return "REL";
        case 0xFF: return "SYS";
        default: break;
    }
    static constexpr char kHex[] = "0123456789ABCDEF";
    return std::string{'$', kHex[type >> 4U], kHex[type & 15U]};
}

/// Gives the DOS 3.3 letter of a file type byte (without bit 7).
std::string dos_type_name(u8 type) {
    switch (type) {
        case 0x00: return "T";
        case 0x01: return "I";
        case 0x02: return "A";
        case 0x04: return "B";
        case 0x08: return "S";
        case 0x10: return "R";
        case 0x20: return "AA";
        case 0x40: return "BB";
        default: return "?";
    }
}

/// Compares names without case.
bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}

/// Adds a piece of a file to extents, and joins it to the last extent when they touch.
void add_extent(std::vector<Extent>& extents, u64 at, u64 length) {
    if (!extents.empty()) {
        auto& last = extents.back();
        if ((at == kHole && last.block == kHole) ||
            (at != kHole && last.block != kHole && last.block + last.length == at)) {
            last.length += length;
            return;
        }
    }
    extents.push_back({at, length});
}

/// Cuts extents to a size.
void cut_extents(std::vector<Extent>& extents, u64 size) {
    u64 pos = 0;
    std::vector<Extent> out;
    for (const auto& e : extents) {
        if (pos >= size) {
            break;
        }
        out.push_back({e.block, std::min(e.length, size - pos)});
        pos += out.back().length;
    }
    extents = std::move(out);
}

}  // namespace

/// Reads the structures of an Apple II image: the sector order, the catalog or the directories, and the files.
struct Apple2Reader {
    BlockSource& source;  ///< The image.
    u64 data{0};          ///< The offset of the sectors.
    u64 bytes{0};         ///< The bytes of the sectors.
    Apple2Order order{};  ///< The sector order.

    /// Gives the offset of a DOS 3.3 sector (track, logical sector) in the source.
    [[nodiscard]] u64 sector_at(u32 track, u32 sector) const noexcept {
        u32 s = sector;
        if (order == Apple2Order::prodos) {
            s = kPhysicalToProdos[kDosToPhysical[sector]];
        }
        return data + (u64{track} * kSectorsPerTrack + s) * kSector;
    }

    /// Gives the offsets of the two halves of a ProDOS block in the source.
    [[nodiscard]] std::array<u64, 2> block_at(u32 block) const noexcept {
        if (order == Apple2Order::prodos) {
            return {data + u64{block} * kBlock, data + u64{block} * kBlock + kSector};
        }
        const u32 track = block / 8;
        const u32 half = (block % 8) * 2;
        return {data + (u64{track} * kSectorsPerTrack + kPhysicalToDos[kProdosToPhysical[half]]) * kSector,
                data + (u64{track} * kSectorsPerTrack + kPhysicalToDos[kProdosToPhysical[half + 1]]) * kSector};
    }

    /// Reads a DOS 3.3 sector.
    [[nodiscard]] Result<std::array<u8, kSector>> sector(u32 track, u32 s) const {
        std::array<u8, kSector> out{};
        if (s >= kSectorsPerTrack || (u64{track} * kSectorsPerTrack + s + 1) * kSector > bytes) {
            return fail(ErrorCode::parse, "A sector of the Apple II disk is past its end");
        }
        if (auto r = source.read_bytes(sector_at(track, s), out); !r.ok()) {
            return r.error();
        }
        return out;
    }

    /// Reads a ProDOS block.
    [[nodiscard]] Result<std::array<u8, kBlock>> block(u32 b) const {
        std::array<u8, kBlock> out{};
        if ((u64{b} + 1) * kBlock > bytes) {
            return fail(ErrorCode::parse, "A block of the ProDOS volume is past its end");
        }
        const auto at = block_at(b);
        if (auto r = source.read_bytes(at[0], std::span<u8>(out).first(kSector)); !r.ok()) {
            return r.error();
        }
        if (auto r = source.read_bytes(at[1], std::span<u8>(out).subspan(kSector)); !r.ok()) {
            return r.error();
        }
        return out;
    }

    /// Adds the bytes of a ProDOS block (or a hole for block 0) to extents.
    void add_block(std::vector<Extent>& extents, u32 b) const {
        if (b == 0) {
            add_extent(extents, kHole, kBlock);
            return;
        }
        const auto at = block_at(b);
        add_extent(extents, at[0], kSector);
        add_extent(extents, at[1], kSector);
    }

    /// Tells if block 2 is a ProDOS volume directory key block.
    [[nodiscard]] bool prodos_ok() const {
        auto b = block(2);
        if (!b.ok()) {
            return false;
        }
        const u8* h = b.value().data() + 4;
        return le16(b.value().data()) == 0 && (h[0] >> 4U) == 0xF && (h[0] & 15U) != 0 && h[0x1F] == kEntryBytes &&
               h[0x20] == kEntriesPerBlock && le16(h + 0x25) >= 6;
    }

    /// Gives the length of the valid catalog chain of a DOS 3.3 disk, or no value when the VTOC is not valid.
    [[nodiscard]] std::optional<u32> dos_catalog_score() const {
        auto vtoc = sector(17, 0);
        if (!vtoc.ok()) {
            return std::nullopt;
        }
        const auto& v = vtoc.value();
        if (v[1] == 0 || v[1] >= 50 || v[2] >= kSectorsPerTrack || v[0x27] != 122 || v[0x34] < 35 || v[0x34] > 50 ||
            v[0x35] != kSectorsPerTrack || le16(&v[0x36]) != kSector) {
            return std::nullopt;
        }
        u32 score = 0;
        u32 t = v[1];
        u32 s = v[2];
        for (u32 hops = 0; t != 0 && hops < 64; ++hops) {
            auto cat = sector(t, s);
            if (!cat.ok()) {
                break;
            }
            ++score;
            t = cat.value()[1];
            s = cat.value()[2];
            if (t >= v[0x34] || s >= kSectorsPerTrack) {
                return score > 0 ? std::optional<u32>(score - 1) : std::nullopt;
            }
        }
        return score;
    }
};

namespace {

/// Finds the 2MG header, the sector order and the file system of a source. It gives the reader and true for ProDOS.
Result<std::pair<Apple2Reader, bool>> find_layout(BlockSource& source) {
    Apple2Reader r{source, 0, source.block_count() * source.block_size(), Apple2Order::dos};
    std::array<u8, 64> head{};
    std::optional<Apple2Order> fixed;
    if (r.bytes >= head.size() && source.read_bytes(0, head).ok() && head[0] == '2' && head[1] == 'I' &&
        head[2] == 'M' && head[3] == 'G') {
        const u32 format = le32(&head[12]);
        const u32 offset = le32(&head[24]);
        u32 length = le32(&head[28]);
        if (format > 1 || offset < 64 || offset > r.bytes) {
            return fail(ErrorCode::unsupported, "The 2MG file holds nibbles or has a bad header");
        }
        if (length == 0 && format == 1) {
            length = le32(&head[20]) * static_cast<u32>(kBlock);
        }
        r.data = offset;
        r.bytes = std::min<u64>(length == 0 ? r.bytes - offset : length, r.bytes - offset);
        fixed = format == 0 ? Apple2Order::dos : Apple2Order::prodos;
    }
    if (r.bytes < kApple2DiskBytes) {
        return fail(ErrorCode::parse, "The source is too small for an Apple II disk");
    }
    const bool small = r.bytes == kApple2DiskBytes;
    std::vector<Apple2Order> orders;
    if (fixed) {
        orders.push_back(*fixed);
    } else if (small) {
        orders = {Apple2Order::prodos, Apple2Order::dos};
    } else {
        orders = {Apple2Order::prodos};
    }
    for (const auto o : orders) {
        r.order = o;
        if (r.prodos_ok()) {
            return std::make_pair(r, true);
        }
    }
    if (r.bytes <= kApple2DiskBytes * 2) {
        std::optional<Apple2Order> best;
        u32 best_score = 0;
        for (const auto o : fixed ? std::vector<Apple2Order>{*fixed}
                                  : std::vector<Apple2Order>{Apple2Order::dos, Apple2Order::prodos}) {
            r.order = o;
            if (const auto score = r.dos_catalog_score(); score && (!best || *score > best_score)) {
                best = o;
                best_score = *score;
            }
        }
        if (best) {
            r.order = *best;
            return std::make_pair(r, false);
        }
    }
    return fail(ErrorCode::parse, "The source has no DOS 3.3 or ProDOS volume");
}

}  // namespace

/// Fills a volume from the catalog of a DOS 3.3 disk or the directories of a ProDOS volume.
struct Apple2Builder {
    Apple2Volume& v;        ///< The volume to fill.
    const Apple2Reader& r;  ///< The reader of the image.

    /// Adds a record to a folder and gives its Entry::id.
    u64 add(u64 parent, Apple2Volume::Record rec) {
        rec.entry.id = v.records_.size() + 1;
        v.records_.push_back(std::move(rec));
        const u64 id = v.records_.size();
        (parent == 0 ? v.root_kids_ : v.records_[static_cast<usize>(parent - 1)].kids).push_back(id);
        return id;
    }

    /// Reads the catalog chain from the VTOC and the track/sector list of each file.
    Result<void> dos() {
        auto vtoc = r.sector(17, 0);
        if (!vtoc.ok()) {
            return vtoc.error();
        }
        const auto v0 = vtoc.value();
        const u32 tracks = v0[0x34];
        v.info_.prodos = false;
        v.info_.volume = v0[6];
        v.info_.label = "DOS 3.3 VOLUME " + std::to_string(v0[6]);
        v.info_.blocks = static_cast<u32>(r.bytes / kBlock);
        u32 free = 0;
        for (u32 t = 0; t < tracks && 0x38 + t * 4 + 1 < kSector; ++t) {
            const u32 bits = (u32{v0[0x38 + t * 4]} << 8U) | v0[0x38 + t * 4 + 1];
            free += static_cast<u32>(std::popcount(bits));
        }
        v.info_.free_blocks = free / 2;
        u32 t = v0[1];
        u32 s = v0[2];
        for (u32 hops = 0; t != 0 && hops < 64; ++hops) {
            auto cat = r.sector(t, s);
            if (!cat.ok()) {
                return cat.error();
            }
            const auto& c = cat.value();
            for (u32 i = 0; i < 7; ++i) {
                const u8* e = c.data() + 0x0B + i * 35;
                if (e[0] == 0) {
                    return {};  // The end of the catalog.
                }
                if (e[0] == 0xFF) {
                    continue;  // A deleted file.
                }
                if (auto f = dos_file(e, tracks); !f.ok()) {
                    return f.error();
                }
            }
            t = c[1];
            s = c[2];
            if (t >= tracks || s >= kSectorsPerTrack) {
                return fail(ErrorCode::parse, "The catalog of the DOS 3.3 disk points past the disk");
            }
        }
        return {};
    }

    /// Adds one DOS 3.3 file: its track/sector lists give its sectors; its header gives its length.
    Result<void> dos_file(const u8* e, u32 tracks) {
        Apple2Volume::Record rec;
        std::string name;
        for (u32 i = 0; i < 30; ++i) {
            const char ch = static_cast<char>(e[3 + i] & 0x7FU);
            name += ch == '/' ? '_' : (ch < 0x20 ? '?' : ch);
        }
        while (!name.empty() && name.back() == ' ') {
            name.pop_back();
        }
        rec.entry.name = name;
        rec.file.type = static_cast<u8>(e[2] & 0x7FU);
        rec.file.locked = (e[2] & 0x80U) != 0;
        rec.file.type_name = dos_type_name(rec.file.type);
        std::vector<std::pair<u8, u8>> pairs;
        u32 t = e[0];
        u32 s = e[1];
        for (u32 hops = 0; t != 0 && hops < 600; ++hops) {
            if (t >= tracks || s >= kSectorsPerTrack) {
                return fail(ErrorCode::parse, "A track/sector list of " + name + " points past the disk");
            }
            auto list = r.sector(t, s);
            if (!list.ok()) {
                return list.error();
            }
            const auto& l = list.value();
            for (u32 i = 0; i < 122; ++i) {
                pairs.emplace_back(l[0x0C + i * 2], l[0x0C + i * 2 + 1]);
            }
            t = l[1];
            s = l[2];
        }
        while (!pairs.empty() && pairs.back().first == 0 && pairs.back().second == 0) {
            pairs.pop_back();
        }
        for (const auto& [pt, ps] : pairs) {
            if (pt == 0 && ps == 0) {
                add_extent(rec.entry.extents, kHole, kSector);
            } else if (pt >= tracks || ps >= kSectorsPerTrack) {
                return fail(ErrorCode::parse, "The file " + name + " points past the disk");
            } else {
                add_extent(rec.entry.extents, r.sector_at(pt, ps), kSector);
            }
        }
        u64 size = pairs.size() * kSector;
        if (!pairs.empty() && (pairs[0].first != 0 || pairs[0].second != 0)) {
            auto first = r.sector(pairs[0].first, pairs[0].second);
            if (!first.ok()) {
                return first.error();
            }
            const auto& d = first.value();
            if (rec.file.type == 0x04) {
                size = std::min<u64>(size, 4 + u64{le16(&d[2])});
            } else if (rec.file.type == 0x01 || rec.file.type == 0x02) {
                size = std::min<u64>(size, 2 + u64{le16(&d[0])});
            } else if (rec.file.type == 0x00) {
                // A sequential text file ends at the first 00h.
                u64 at = 0;
                for (const auto& [pt, ps] : pairs) {
                    if (pt == 0 && ps == 0) {
                        break;  // A random-access text file: keep all sectors.
                    }
                    auto sec = r.sector(pt, ps);
                    if (!sec.ok()) {
                        return sec.error();
                    }
                    const auto zero = std::find(sec.value().begin(), sec.value().end(), u8{0});
                    if (zero != sec.value().end()) {
                        size = at + static_cast<u64>(zero - sec.value().begin());
                        break;
                    }
                    at += kSector;
                }
            }
        }
        rec.entry.size = size;
        cut_extents(rec.entry.extents, size);
        add(0, std::move(rec));
        return {};
    }

    /// Gives the extents of the data of a ProDOS file by its storage type and key block, cut to eof.
    Result<std::vector<Extent>> prodos_data(u8 storage, u32 key, u64 eof) {
        std::vector<Extent> extents;
        const u64 need = (eof + kBlock - 1) / kBlock;
        /// Adds the data blocks of an index block.
        const auto index = [&](u32 b) -> Result<void> {
            if (b == 0) {
                add_extent(extents, kHole, 256 * kBlock);
                return {};
            }
            auto ix = r.block(b);
            if (!ix.ok()) {
                return ix.error();
            }
            for (u32 i = 0; i < 256; ++i) {
                r.add_block(extents, ix.value()[i] | (u32{ix.value()[256 + i]} << 8U));
            }
            return {};
        };
        if (storage == 1) {
            r.add_block(extents, key);
        } else if (storage == 2) {
            if (auto x = index(key); !x.ok()) {
                return x.error();
            }
        } else if (storage == 3) {
            auto master = r.block(key);
            if (!master.ok()) {
                return master.error();
            }
            const u64 indexes = std::min<u64>(128, (need + 255) / 256);
            for (u32 i = 0; i < indexes; ++i) {
                if (auto x = index(master.value()[i] | (u32{master.value()[256 + i]} << 8U)); !x.ok()) {
                    return x.error();
                }
            }
        } else {
            return fail(ErrorCode::parse, "A ProDOS file has an unknown storage type");
        }
        cut_extents(extents, eof);
        u64 have = 0;
        for (const auto& e : extents) {
            have += e.length;
        }
        if (have < eof) {
            add_extent(extents, kHole, eof - have);
        }
        return extents;
    }

    /// Reads the entries of a ProDOS directory from its key block, and its subdirectories.
    Result<void> prodos_dir(u32 key, u64 parent, u32 depth) {
        if (depth > kMaxDepth) {
            return fail(ErrorCode::parse, "The folders of the ProDOS volume are nested too deeply");
        }
        std::vector<bool> seen(v.info_.blocks + 1, false);
        bool header = true;
        for (u32 b = key, hops = 0; b != 0; ++hops) {
            if (b >= seen.size() || seen[b] || hops > 4096) {
                return fail(ErrorCode::parse, "A directory of the ProDOS volume loops or points past the volume");
            }
            seen[b] = true;
            auto blk = r.block(b);
            if (!blk.ok()) {
                return blk.error();
            }
            const auto& d = blk.value();
            for (usize i = 0; i < kEntriesPerBlock; ++i) {
                const u8* e = d.data() + 4 + i * kEntryBytes;
                if (header) {
                    header = false;
                    continue;
                }
                const u8 storage = e[0] >> 4U;
                const u32 len = e[0] & 15U;
                if (storage == 0 || len == 0) {
                    continue;
                }
                Apple2Volume::Record rec;
                rec.entry.name.assign(reinterpret_cast<const char*>(e + 1), len);
                rec.file.type = e[0x10];
                rec.file.type_name = prodos_type_name(rec.file.type);
                rec.file.aux_type = static_cast<u16>(le16(e + 0x1F));
                rec.file.locked = (e[0x1E] & 0x02U) == 0;
                rec.file.storage = storage;
                rec.entry.modified = prodos_date(e + 0x21);
                const u32 file_key = le16(e + 0x11);
                if (storage == 0xD) {
                    rec.entry.folder = true;
                    const u64 id = add(parent, std::move(rec));
                    if (auto sub = prodos_dir(file_key, id, depth + 1); !sub.ok()) {
                        return sub;
                    }
                    continue;
                }
                u8 data_storage = storage;
                u32 data_key = file_key;
                u64 eof = le24(e + 0x15);
                if (storage == 5) {
                    // An extended file: the data fork is the mini entry at the start of the key block.
                    auto ext = r.block(file_key);
                    if (!ext.ok()) {
                        return ext.error();
                    }
                    data_storage = ext.value()[0];
                    data_key = le16(&ext.value()[1]);
                    eof = le24(&ext.value()[5]);
                }
                auto extents = prodos_data(data_storage, data_key, eof);
                if (!extents.ok()) {
                    return extents.error();
                }
                rec.entry.size = eof;
                rec.entry.extents = std::move(extents.value());
                add(parent, std::move(rec));
            }
            b = le16(d.data() + 2);
        }
        return {};
    }

    /// Reads the volume header, the bitmap and the directories.
    Result<void> prodos() {
        auto key = r.block(2);
        if (!key.ok()) {
            return key.error();
        }
        const u8* h = key.value().data() + 4;
        v.info_.prodos = true;
        v.info_.label.assign(reinterpret_cast<const char*>(h + 1), h[0] & 15U);
        v.info_.created = prodos_date(h + 0x18);
        v.info_.blocks = std::min<u32>(le16(h + 0x25), static_cast<u32>(r.bytes / kBlock));
        const u32 bitmap = le16(h + 0x23);
        u32 free = 0;
        for (u32 b = 0; b * 4096 < v.info_.blocks; ++b) {
            auto map = r.block(bitmap + b);
            if (!map.ok()) {
                break;
            }
            for (u32 i = 0; i < 4096 && b * 4096 + i < v.info_.blocks; ++i) {
                free += (map.value()[i / 8] >> (7 - i % 8)) & 1U;
            }
        }
        v.info_.free_blocks = free;
        v.root_.name = v.info_.label;
        v.root_.modified = v.info_.created;
        return prodos_dir(2, 0, 0);
    }
};

/// Finds the layout and checks it.
bool has_apple2(BlockSource& source) {
    return find_layout(source).ok();
}

/// Finds the layout, then reads the catalog or the directories.
Result<Apple2Volume> open_apple2(BlockSource& source) {
    auto layout = find_layout(source);
    if (!layout.ok()) {
        return layout.error();
    }
    const auto& [reader, prodos] = layout.value();
    Apple2Volume v(source);
    v.info_.order = reader.order;
    v.info_.data_offset = reader.data;
    v.root_.folder = true;
    Apple2Builder builder{v, reader};
    if (auto r = prodos ? builder.prodos() : builder.dos(); !r.ok()) {
        return r.error();
    }
    if (!prodos) {
        v.root_.name = v.info_.label;
    }
    return v;
}

/// Gives the contents of a folder.
const std::vector<u64>& Apple2Volume::kids_of(u64 id) const noexcept {
    return id == 0 ? root_kids_ : records_[static_cast<usize>(id - 1)].kids;
}

/// Gives the entries of the contents of a folder.
Result<std::vector<Entry>> Apple2Volume::list(const Entry& folder) const {
    if (!folder.folder || folder.id > records_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder of this volume");
    }
    std::vector<Entry> out;
    for (const u64 k : kids_of(folder.id)) {
        out.push_back(records_[static_cast<usize>(k - 1)].entry);
    }
    return out;
}

/// Walks the path one name at a time from the root.
Result<Entry> Apple2Volume::find(std::string_view path) const {
    const Entry* at = &root_;
    while (!path.empty()) {
        while (!path.empty() && path.front() == '/') {
            path.remove_prefix(1);
        }
        if (path.empty()) {
            break;
        }
        const auto slash = path.find('/');
        const auto name = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash);
        if (!at->folder) {
            return fail(ErrorCode::not_found, "Not a folder: " + at->name);
        }
        const Entry* next = nullptr;
        for (const u64 k : kids_of(at->id)) {
            if (same_name(records_[static_cast<usize>(k - 1)].entry.name, name)) {
                next = &records_[static_cast<usize>(k - 1)].entry;
                break;
            }
        }
        if (next == nullptr) {
            return fail(ErrorCode::not_found, "No such file: " + std::string(name));
        }
        at = next;
    }
    return *at;
}

/// Copies the bytes of the extents, with zeros for the parts without storage.
Result<usize> Apple2Volume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is a folder");
    }
    if (offset >= file.size) {
        return usize{0};
    }
    const u64 want = std::min<u64>(out.size(), file.size - offset);
    u64 done = 0;
    u64 pos = 0;
    for (const auto& e : file.extents) {
        if (done == want) {
            break;
        }
        if (offset + done < pos + e.length) {
            const u64 inside = offset + done - pos;
            const u64 n = std::min(e.length - inside, want - done);
            const auto part = out.subspan(static_cast<usize>(done), static_cast<usize>(n));
            if (e.block == kHole) {
                std::fill(part.begin(), part.end(), u8{0});
            } else if (auto r = source_->read_bytes(e.block + inside, part); !r.ok()) {
                return r.error();
            }
            done += n;
        }
        pos += e.length;
    }
    return static_cast<usize>(done);
}

/// Gives the facts of the record of the entry.
Result<Apple2File> Apple2Volume::file_info(const Entry& entry) const {
    if (entry.id == 0 || entry.id > records_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a file of this volume");
    }
    return records_[static_cast<usize>(entry.id - 1)].file;
}

/// Visits the entries of each folder in the order of the directory, depth first.
Result<void> Apple2Volume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) const {
    /// Visits the contents of one folder. It gives false when visit stopped.
    std::function<bool(u64, const std::string&)> go = [&](u64 id, const std::string& prefix) {
        for (const u64 k : kids_of(id)) {
            const auto& r = records_[static_cast<usize>(k - 1)];
            const std::string path = prefix + "/" + r.entry.name;
            if (!visit(path, r.entry)) {
                return false;
            }
            if (r.entry.folder && !go(r.entry.id, path)) {
                return false;
            }
        }
        return true;
    };
    go(0, "");
    return {};
}

}  // namespace dc::fs
