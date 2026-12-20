// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The Apple II image makers: DOS 3.3 and ProDOS. The layouts come from the DOS 3.3 and ProDOS technical reference
// manuals of Apple, as for the reader (apple2.cpp).

#include <deckcast/fs/apple2.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "apple2_layout.hpp"

namespace dc::fs {
namespace {

/// The bytes of an Apple II sector.
constexpr usize kSector = 256;
/// The bytes of a ProDOS block.
constexpr usize kBlock = 512;
/// The tracks of a 5.25-inch disk.
constexpr u32 kTracks = 35;
/// The catalog and VTOC track of DOS 3.3.
constexpr u32 kCatalogTrack = 17;
/// The track/sector pairs of a DOS 3.3 track/sector list.
constexpr usize kPairsPerList = 122;
/// The entries of a DOS 3.3 catalog sector.
constexpr usize kCatalogEntries = 7;
/// The bytes of a ProDOS directory entry.
constexpr usize kEntryBytes = 39;
/// The entries of a ProDOS directory block.
constexpr usize kEntriesPerBlock = 13;
/// The blocks of the ProDOS volume directory.
constexpr u32 kVolumeDirBlocks = 4;

/// Writes a little-endian 16-bit value.
void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Writes a little-endian 24-bit value.
void put24(u8* p, u32 v) noexcept {
    put16(p, v);
    p[2] = static_cast<u8>(v >> 16U);
}

/// Puts the sectors of a 5.25-inch image from one order into the other. to_dos is true for ProDOS order to DOS order.
std::vector<u8> reorder(const std::vector<u8>& image, bool to_dos) {
    std::vector<u8> out(image.size());
    for (u32 t = 0; t < kTracks; ++t) {
        for (u32 s = 0; s < detail::kApple2SectorsPerTrack; ++s) {
            // s is a logical sector of the source order; find the same physical sector in the other order.
            const u8 physical = to_dos ? detail::kProdosToPhysical[s] : detail::kDosToPhysical[s];
            const u8 other = to_dos ? detail::kPhysicalToDos[physical] : detail::kPhysicalToProdos[physical];
            std::copy_n(image.begin() + static_cast<std::ptrdiff_t>((usize{t} * 16 + s) * kSector), kSector,
                        out.begin() + static_cast<std::ptrdiff_t>((usize{t} * 16 + other) * kSector));
        }
    }
    return out;
}

/// Gives the error of a bad file.
Error bad(const std::string& what) {
    return Error{ErrorCode::invalid_argument, what};
}

// ----- DOS 3.3 -----

/// Hands out free DOS 3.3 sectors and keeps the free bitmap of the VTOC.
class DosAllocator {
public:
    /// Marks tracks 0 to 2 (DOS) and the catalog track as used, the others as free.
    DosAllocator() {
        for (u32 t = 0; t < kTracks; ++t) {
            used_[t].fill(t <= 2 || t == kCatalogTrack);
        }
    }

    /// Gives the next free sector: tracks 18 to 34, then 16 down to 3, sectors 15 down to 0 on a track.
    std::optional<std::pair<u32, u32>> next() {
        for (const u32 t : order()) {
            for (u32 s = 16; s-- > 0;) {
                if (!used_[t][s]) {
                    used_[t][s] = true;
                    last_track_ = t;
                    return std::make_pair(t, s);
                }
            }
        }
        return std::nullopt;
    }

    /// Writes the free bitmap of each track at byte 38h of the VTOC (4 bytes for each track; bit set is free; the
    /// first byte has sectors 15 to 8, the second 7 to 0) and the last track that was allocated.
    void write(u8* vtoc) const {
        for (u32 t = 0; t < kTracks; ++t) {
            u8* m = vtoc + 0x38 + 4 * t;
            for (u32 s = 0; s < 16; ++s) {
                if (!used_[t][s]) {
                    if (s >= 8) {
                        m[0] = static_cast<u8>(m[0] | (1U << (s - 8)));
                    } else {
                        m[1] = static_cast<u8>(m[1] | (1U << s));
                    }
                }
            }
        }
        vtoc[0x30] = static_cast<u8>(last_track_);
        vtoc[0x31] = 1;
    }

private:
    /// Gives the tracks in the order of allocation.
    static std::vector<u32> order() {
        std::vector<u32> out;
        for (u32 t = kCatalogTrack + 1; t < kTracks; ++t) {
            out.push_back(t);
        }
        for (u32 t = kCatalogTrack; t-- > 3;) {
            out.push_back(t);
        }
        return out;
    }

    std::array<std::array<bool, 16>, kTracks> used_{};  // The used sectors of each track.
    u32 last_track_{kCatalogTrack};                     // The last track that a file used.
};

/// Checks a DOS 3.3 name (1 to 30 printable ASCII characters without a comma) and gives its 30 catalog bytes (with
/// bit 7 set, padded with spaces; small letters become capitals).
Result<std::array<u8, 30>> dos_name(const std::string& name) {
    if (name.empty() || name.size() > 30) {
        return bad("The DOS 3.3 name \"" + name + "\" must have 1 to 30 characters");
    }
    std::array<u8, 30> out{};
    out.fill(0xA0);
    for (usize i = 0; i < name.size(); ++i) {
        auto c = static_cast<u8>(name[i]);
        if (c < 0x20 || c >= 0x7F || c == ',') {
            return bad("The DOS 3.3 name \"" + name + "\" has a character that DOS does not take");
        }
        if (c >= 'a' && c <= 'z') {
            c = static_cast<u8>(c - 0x20);
        }
        out[i] = static_cast<u8>(c | 0x80U);
    }
    return out;
}

// ----- ProDOS -----

/// Hands out free ProDOS blocks in order and keeps the volume bitmap.
class BlockAllocator {
public:
    /// Marks all blocks as free.
    explicit BlockAllocator(u32 blocks) : used_(blocks, false) {}

    /// Marks a block as used.
    void take(u32 block) { used_[block] = true; }

    /// Gives the next free block, or no value when the volume is full.
    std::optional<u32> next() {
        while (next_ < used_.size() && used_[next_]) {
            ++next_;
        }
        if (next_ >= used_.size()) {
            return std::nullopt;
        }
        used_[next_] = true;
        return static_cast<u32>(next_);
    }

    /// Writes the bitmap from a block on: one bit for each block, set when free, block 0 in bit 7 of the first byte.
    void write(u8* bitmap) const {
        for (usize b = 0; b < used_.size(); ++b) {
            if (!used_[b]) {
                bitmap[b / 8] = static_cast<u8>(bitmap[b / 8] | (0x80U >> (b % 8)));
            }
        }
    }

private:
    std::vector<bool> used_;  // The used blocks.
    usize next_{0};           // The first block that can be free.
};

/// Checks a ProDOS name (1 to 15 letters, digits and periods, starting with a letter) and gives it in capitals.
Result<std::string> prodos_name(std::string_view name) {
    if (name.empty() || name.size() > 15) {
        return bad("The ProDOS name \"" + std::string(name) + "\" must have 1 to 15 characters");
    }
    std::string out;
    for (usize i = 0; i < name.size(); ++i) {
        const char c = name[i];
        const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        const bool other = (c >= '0' && c <= '9') || c == '.';
        if (!letter && (i == 0 || !other)) {
            return bad("The ProDOS name \"" + std::string(name) +
                       "\" must start with a letter and have only letters, digits and periods");
        }
        out += c >= 'a' && c <= 'z' ? static_cast<char>(c - 0x20) : c;
    }
    return out;
}

/// Gives the 4 bytes of a ProDOS date and time: the date word (year from 1900 mod 100 in bits 9 to 15, month, day),
/// the minute and the hour. A date that is not set gives zeros.
std::array<u8, 4> prodos_stamp(const DateTime& d) {
    std::array<u8, 4> out{};
    if (!d.valid()) {
        return out;
    }
    const auto year = static_cast<u32>(d.year % 100);
    put16(out.data(), (year << 9U) | (static_cast<u32>(d.month) << 5U) | static_cast<u32>(d.day));
    out[2] = static_cast<u8>(d.minute);
    out[3] = static_cast<u8>(d.hour);
    return out;
}

/// One directory of a new ProDOS volume: its entries (files and folders) in order, and its blocks.
struct NewDir {
    std::string name;            // The ProDOS name (the volume name for the root).
    std::vector<usize> entries;  // The indexes of its entries in the list of files.
    std::vector<u32> blocks;     // Its directory blocks.
    std::optional<usize> self;   // The index of its own entry in the list of files (none for the root).
};

/// Gives the directory block and the entry number (1 to 13) of entry i of a directory (the header is entry 0).
std::pair<u32, u32> entry_place(const NewDir& dir, usize i) {
    const usize slot = i + 1;
    return {dir.blocks[slot / kEntriesPerBlock], static_cast<u32>(slot % kEntriesPerBlock) + 1};
}

}  // namespace

/// Writes each file (its track/sector lists, then its data), then the catalog and the VTOC.
Result<std::vector<u8>> make_dos33_image(u32 volume, std::span<const Apple2NewFile> files, Apple2Order order) {
    if (volume < 1 || volume > 254) {
        return bad("The DOS 3.3 volume number must be 1 to 254");
    }
    if (files.size() > kCatalogEntries * 15) {
        return bad("A DOS 3.3 disk holds at most 105 files");
    }
    std::vector<u8> image(kApple2DiskBytes, 0);
    /// Gives a sector of the image in DOS order.
    const auto sector = [&image](u32 t, u32 s) { return image.data() + (usize{t} * 16 + s) * kSector; };
    DosAllocator alloc;
    struct Placed {
        std::array<u8, 30> name;
        u8 type;
        std::pair<u32, u32> first_list;
        u32 sectors;
    };
    std::vector<Placed> placed;
    for (const auto& f : files) {
        if (f.folder) {
            return bad("DOS 3.3 has no folders: " + f.path);
        }
        auto name = dos_name(f.path);
        if (!name.ok()) {
            return name.error();
        }
        for (const auto& p : placed) {
            if (p.name == name.value()) {
                return bad("Two files have the name " + f.path);
            }
        }
        const usize data_sectors = (f.data.size() + kSector - 1) / kSector;
        const usize lists = std::max<usize>(1, (data_sectors + kPairsPerList - 1) / kPairsPerList);
        std::vector<std::pair<u32, u32>> list_at;
        std::vector<std::pair<u32, u32>> data_at;
        for (usize i = 0; i < lists + data_sectors; ++i) {
            auto at = alloc.next();
            if (!at) {
                return bad("The files do not fit on a DOS 3.3 disk");
            }
            (i < lists ? list_at : data_at).push_back(*at);
        }
        for (usize d = 0; d < data_sectors; ++d) {
            const usize from = d * kSector;
            std::copy_n(f.data.begin() + static_cast<std::ptrdiff_t>(from), std::min(kSector, f.data.size() - from),
                        sector(data_at[d].first, data_at[d].second));
        }
        for (usize l = 0; l < lists; ++l) {
            u8* ts = sector(list_at[l].first, list_at[l].second);
            if (l + 1 < lists) {
                ts[1] = static_cast<u8>(list_at[l + 1].first);
                ts[2] = static_cast<u8>(list_at[l + 1].second);
            }
            put16(ts + 5, static_cast<u32>(l * kPairsPerList));
            for (usize k = 0; k < kPairsPerList && l * kPairsPerList + k < data_sectors; ++k) {
                const auto& d = data_at[l * kPairsPerList + k];
                ts[0x0C + 2 * k] = static_cast<u8>(d.first);
                ts[0x0D + 2 * k] = static_cast<u8>(d.second);
            }
        }
        const u8 type = static_cast<u8>((f.type & 0x7FU) | (f.locked ? 0x80U : 0U));
        placed.push_back({name.value(), type, list_at.front(), static_cast<u32>(lists + data_sectors)});
    }
    // The catalog: sectors 15 down to 1 of track 17, each linked to the next.
    for (u32 s = 15; s >= 1; --s) {
        u8* cat = sector(kCatalogTrack, s);
        if (s > 1) {
            cat[1] = kCatalogTrack;
            cat[2] = static_cast<u8>(s - 1);
        }
        const usize first = (15 - s) * kCatalogEntries;
        for (usize e = 0; e < kCatalogEntries && first + e < placed.size(); ++e) {
            const auto& p = placed[first + e];
            u8* entry = cat + 0x0B + e * 35;
            entry[0] = static_cast<u8>(p.first_list.first);
            entry[1] = static_cast<u8>(p.first_list.second);
            entry[2] = p.type;
            std::copy(p.name.begin(), p.name.end(), entry + 3);
            put16(entry + 33, p.sectors);
        }
    }
    u8* vtoc = sector(kCatalogTrack, 0);
    vtoc[0x01] = kCatalogTrack;
    vtoc[0x02] = 15;
    vtoc[0x03] = 3;
    vtoc[0x06] = static_cast<u8>(volume);
    vtoc[0x27] = static_cast<u8>(kPairsPerList);
    vtoc[0x34] = static_cast<u8>(kTracks);
    vtoc[0x35] = 16;
    put16(vtoc + 0x36, static_cast<u32>(kSector));
    alloc.write(vtoc);
    return order == Apple2Order::dos ? image : reorder(image, false);
}

/// Places the folders, writes each file (seedling, sapling or tree), then the directories, the bitmap and the header.
Result<std::vector<u8>> make_prodos_image(std::string_view label, u32 blocks, std::span<const Apple2NewFile> files,
                                          const DateTime& created, Apple2Order order) {
    auto volume_name = prodos_name(label);
    if (!volume_name.ok()) {
        return volume_name.error();
    }
    if (blocks < 16 || blocks > 65535) {
        return bad("A ProDOS volume has 16 to 65535 blocks");
    }
    if (order == Apple2Order::dos && blocks != kApple2DiskBytes / kBlock) {
        return bad("Only a 5.25-inch ProDOS image (280 blocks) can be in DOS order");
    }
    std::vector<u8> image(usize{blocks} * kBlock, 0);
    /// Gives a block of the image in ProDOS order.
    const auto block = [&image](u32 b) { return image.data() + usize{b} * kBlock; };
    const auto stamp = prodos_stamp(created);

    // The directories: the root, then one for each folder, by its path in capitals.
    std::vector<NewDir> dirs(1);
    dirs[0].name = volume_name.value();
    std::map<std::string, usize> dir_of{{"", 0}};
    std::vector<std::string> names(files.size());
    std::vector<usize> parent(files.size());
    for (usize i = 0; i < files.size(); ++i) {
        const auto& f = files[i];
        const auto slash = f.path.rfind('/');
        const std::string folder = slash == std::string::npos ? std::string() : f.path.substr(0, slash);
        auto name = prodos_name(slash == std::string::npos ? std::string_view(f.path)
                                                           : std::string_view(f.path).substr(slash + 1));
        if (!name.ok()) {
            return name.error();
        }
        std::string upper_folder = folder;
        std::transform(upper_folder.begin(), upper_folder.end(), upper_folder.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        const auto found = dir_of.find(upper_folder);
        if (found == dir_of.end()) {
            return bad("The folder of " + f.path + " is not in the list before it");
        }
        const std::string full = upper_folder.empty() ? name.value() : upper_folder + "/" + name.value();
        for (const usize other : dirs[found->second].entries) {
            if (names[other] == name.value()) {
                return bad("Two entries have the path " + f.path);
            }
        }
        names[i] = name.value();
        parent[i] = found->second;
        dirs[found->second].entries.push_back(i);
        if (f.folder) {
            dir_of[full] = dirs.size();
            NewDir d;
            d.name = name.value();
            d.self = i;
            dirs.push_back(std::move(d));
        }
    }
    if (dirs[0].entries.size() + 1 > kVolumeDirBlocks * kEntriesPerBlock) {
        return bad("The volume directory of ProDOS holds at most 51 entries");
    }

    BlockAllocator alloc(blocks);
    alloc.take(0);
    alloc.take(1);
    for (u32 b = 0; b < kVolumeDirBlocks; ++b) {
        dirs[0].blocks.push_back(2 + b);
        alloc.take(2 + b);
    }
    const u32 bitmap_blocks = (blocks + 4095) / 4096;
    const u32 bitmap_at = 2 + kVolumeDirBlocks;
    for (u32 b = 0; b < bitmap_blocks; ++b) {
        alloc.take(bitmap_at + b);
    }
    /// Gives a free block, or no value when the volume is full.
    const auto take = [&alloc]() { return alloc.next(); };
    for (usize d = 1; d < dirs.size(); ++d) {
        const usize count = (dirs[d].entries.size() + 1 + kEntriesPerBlock - 1) / kEntriesPerBlock;
        for (usize b = 0; b < count; ++b) {
            auto at = take();
            if (!at) {
                return bad("The files do not fit on the ProDOS volume");
            }
            dirs[d].blocks.push_back(*at);
        }
    }

    // The files: the key block, the storage type and the blocks used.
    struct Stored {
        u32 key{0};
        u8 storage{1};
        u32 used{0};
    };
    std::vector<Stored> stored(files.size());
    for (usize i = 0; i < files.size(); ++i) {
        const auto& f = files[i];
        if (f.folder) {
            continue;
        }
        if (f.data.size() > 0xFFFFFFU) {
            return bad("The file " + f.path + " is larger than ProDOS takes (16 MB)");
        }
        const usize data_blocks = std::max<usize>(1, (f.data.size() + kBlock - 1) / kBlock);
        std::vector<u32> data;
        for (usize b = 0; b < data_blocks; ++b) {
            auto at = take();
            if (!at) {
                return bad("The files do not fit on the ProDOS volume");
            }
            data.push_back(*at);
            const usize from = b * kBlock;
            if (from < f.data.size()) {
                std::copy_n(f.data.begin() + static_cast<std::ptrdiff_t>(from), std::min(kBlock, f.data.size() - from),
                            block(*at));
            }
        }
        auto& s = stored[i];
        if (data_blocks == 1) {
            s = {data[0], 1, 1};
            continue;
        }
        /// Writes an index block of up to 256 block pointers (the low bytes, then the high bytes).
        const auto write_index = [&block](u32 at, const u32* pointers, usize n) {
            for (usize k = 0; k < n; ++k) {
                block(at)[k] = static_cast<u8>(pointers[k]);
                block(at)[256 + k] = static_cast<u8>(pointers[k] >> 8U);
            }
        };
        const usize indexes = (data_blocks + 255) / 256;
        std::vector<u32> index_at;
        for (usize k = 0; k < indexes; ++k) {
            auto at = take();
            if (!at) {
                return bad("The files do not fit on the ProDOS volume");
            }
            index_at.push_back(*at);
            write_index(*at, data.data() + k * 256, std::min<usize>(256, data_blocks - k * 256));
        }
        if (indexes == 1) {
            s = {index_at[0], 2, static_cast<u32>(data_blocks + 1)};
            continue;
        }
        auto master = take();
        if (!master) {
            return bad("The files do not fit on the ProDOS volume");
        }
        write_index(*master, index_at.data(), indexes);
        s = {*master, 3, static_cast<u32>(data_blocks + indexes + 1)};
    }

    // The directories: the header and the entries, with the links between the blocks.
    for (usize d = 0; d < dirs.size(); ++d) {
        const auto& dir = dirs[d];
        for (usize b = 0; b < dir.blocks.size(); ++b) {
            u8* blk = block(dir.blocks[b]);
            put16(blk, b > 0 ? dir.blocks[b - 1] : 0);
            put16(blk + 2, b + 1 < dir.blocks.size() ? dir.blocks[b + 1] : 0);
        }
        u8* h = block(dir.blocks[0]) + 4;
        h[0] = static_cast<u8>((d == 0 ? 0xF0U : 0xE0U) | dir.name.size());
        std::copy(dir.name.begin(), dir.name.end(), h + 1);
        if (d != 0) {
            h[0x10] = 0x75;
        }
        std::copy(stamp.begin(), stamp.end(), h + 0x18);
        h[0x1E] = 0xC3;
        h[0x1F] = static_cast<u8>(kEntryBytes);
        h[0x20] = static_cast<u8>(kEntriesPerBlock);
        put16(h + 0x21, static_cast<u32>(dir.entries.size()));
        if (d == 0) {
            put16(h + 0x23, bitmap_at);
            put16(h + 0x25, blocks);
        } else {
            const usize self = *dir.self;
            const auto& up = dirs[parent[self]];
            const auto pos = std::find(up.entries.begin(), up.entries.end(), self) - up.entries.begin();
            const auto [pblock, pnumber] = entry_place(up, static_cast<usize>(pos));
            put16(h + 0x23, pblock);
            h[0x25] = static_cast<u8>(pnumber);
            h[0x26] = static_cast<u8>(kEntryBytes);
        }
        for (usize e = 0; e < dir.entries.size(); ++e) {
            const usize i = dir.entries[e];
            const auto& f = files[i];
            const auto [at_block, number] = entry_place(dir, e);
            u8* entry = block(at_block) + 4 + (number - 1) * kEntryBytes;
            const auto& name = names[i];
            u32 key = 0;
            u32 used = 0;
            u32 eof = 0;
            u8 storage = 0;
            u8 type = f.type;
            if (f.folder) {
                const auto& sub = *std::find_if(dirs.begin(), dirs.end(), [i](const NewDir& x) { return x.self == i; });
                key = sub.blocks[0];
                used = static_cast<u32>(sub.blocks.size());
                eof = used * static_cast<u32>(kBlock);
                storage = 0xD;
                type = 0x0F;
            } else {
                key = stored[i].key;
                used = stored[i].used;
                eof = static_cast<u32>(f.data.size());
                storage = stored[i].storage;
            }
            entry[0] = static_cast<u8>((u32{storage} << 4U) | name.size());
            std::copy(name.begin(), name.end(), entry + 1);
            entry[0x10] = type;
            put16(entry + 0x11, key);
            put16(entry + 0x13, used);
            put24(entry + 0x15, eof);
            std::copy(stamp.begin(), stamp.end(), entry + 0x18);
            entry[0x1E] = f.locked ? 0x21 : 0xE3;
            put16(entry + 0x1F, f.folder ? 0 : f.aux_type);
            std::copy(stamp.begin(), stamp.end(), entry + 0x21);
            put16(entry + 0x25, dir.blocks[0]);
        }
    }
    alloc.write(block(bitmap_at));
    return order == Apple2Order::prodos ? image : reorder(image, true);
}

}  // namespace dc::fs
