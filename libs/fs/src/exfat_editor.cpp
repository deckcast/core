// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The editor of an exFAT volume on a drive, from the exFAT file system specification that Microsoft published in
// 2019: the main boot sector, the FAT, the allocation bitmap, the up-case table, and the File, Stream Extension and
// File Name entries of the folders.

#include "exfat_editor.hpp"

#include "exfat_util.hpp"
#include "le_bytes.hpp"
#include "udf_descriptors.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace dc::fs::detail {

namespace {

/// The size of a directory entry.
constexpr usize kEntry = 32;
/// The entry types, with the InUse bit.
constexpr u8 kTypeBitmap = 0x81;
constexpr u8 kTypeUpcase = 0x82;
constexpr u8 kTypeFile = 0x85;
constexpr u8 kTypeStream = 0xC0;
constexpr u8 kTypeName = 0xC1;
/// The InUse bit of an entry type.
constexpr u8 kInUse = 0x80;
/// The flags of a Stream Extension entry.
constexpr u8 kAllocationPossible = 0x01;
constexpr u8 kNoFatChain = 0x02;
/// The attribute bits.
constexpr u16 kAttrFolder = 0x10;
constexpr u16 kAttrArchive = 0x20;
/// The FAT values of the end of a chain and of a bad cluster.
constexpr u32 kEndOfChain = 0xFFFFFFFF;
constexpr u32 kBad = 0xFFFFFFF7;
/// The UTF-16 characters of one File Name entry, and of a name.
constexpr usize kNameChars = 15;
constexpr usize kMaxName = 255;
/// The VolumeDirty bit of VolumeFlags.
constexpr u16 kVolumeDirty = 0x0002;

/// Gives the exFAT timestamp of a date: the years from 1980, the month, the day, the hours, the minutes and the
/// seconds divided by 2. A date that is not set gives 1980-01-01.
u32 exfat_stamp(const DateTime& d) noexcept {
    if (!d.valid() || d.year < 1980) {
        return (1U << 21U) | (1U << 16U);
    }
    const u32 year = static_cast<u32>(std::min(d.year, 2107) - 1980);
    return (year << 25U) | (static_cast<u32>(std::clamp(d.month, 1, 12)) << 21U) |
           (static_cast<u32>(std::clamp(d.day, 1, 31)) << 16U) | (static_cast<u32>(std::clamp(d.hour, 0, 23)) << 11U) |
           (static_cast<u32>(std::clamp(d.minute, 0, 59)) << 5U) | static_cast<u32>(std::clamp(d.second, 0, 59) / 2);
}

/// Gives the UTC offset byte of a date: the valid bit and the offset in 15-minute steps.
u8 exfat_utc(const DateTime& d) noexcept {
    if (!d.valid()) {
        return 0;
    }
    const int quarters = std::clamp(d.utc_offset_min / 15, -64, 63);
    return static_cast<u8>(0x80U | (static_cast<u32>(quarters) & 0x7FU));
}

}  // namespace

/// Reads the boot sector, then the bitmap and up-case entries of the root folder and their clusters.
Result<std::unique_ptr<ExfatEditor>> ExfatEditor::open(RawDrive& drive, u64 offset, u64 bytes) {
    const u32 unit = drive.sector_size();
    std::vector<u8> first(std::max<u32>(unit, 512));
    if (bytes < first.size()) {
        return fail(ErrorCode::parse, "The volume is too small for exFAT");
    }
    if (auto r = drive.read(offset, first); !r.ok()) {
        return r.error();
    }
    const u8* b = first.data();
    if (std::memcmp(b + 3, "EXFAT   ", 8) != 0 || b[510] != 0x55 || b[511] != 0xAA || b[108] < 9 || b[108] > 12 ||
        b[109] > 25 - b[108]) {
        return fail(ErrorCode::parse, "The volume has no exFAT boot sector");
    }
    if (b[110] != 1) {
        return fail(ErrorCode::unsupported, "Dub can write only to exFAT volumes with one FAT");
    }
    std::unique_ptr<ExfatEditor> e(new ExfatEditor(drive, offset));
    e->sector_bytes_ = u32{1} << b[108];
    e->cluster_shift_ = b[109];
    const u32 sb = e->sector_bytes_;
    if (sb % unit != 0) {
        return fail(ErrorCode::unsupported, "The exFAT sectors are smaller than the sectors of the drive");
    }
    const u64 sectors = le64(b + 72);
    const u64 fat_sector = le32(b + 80);
    const u64 fat_sectors = le32(b + 84);
    const u64 heap_sector = le32(b + 88);
    e->clusters_ = le32(b + 92);
    e->root_cluster_ = le32(b + 96);
    if (sectors * sb > bytes || fat_sector < 24 || fat_sectors == 0 || heap_sector < fat_sector + fat_sectors ||
        e->clusters_ == 0 || e->clusters_ > 0xFFFFFFF5U || (u64{e->clusters_} + 2) * 4 > fat_sectors * sb ||
        heap_sector + (u64{e->clusters_} << e->cluster_shift_) > sectors || e->root_cluster_ < 2 ||
        e->root_cluster_ >= u64{e->clusters_} + 2) {
        return fail(ErrorCode::parse, "The exFAT boot sector gives places that do not fit the volume");
    }
    if ((le16(b + 104) >> 8U) != 1) {
        return fail(ErrorCode::unsupported, "Dub can write only to exFAT revision 1");
    }
    e->fat_offset_ = fat_sector * sb;
    e->heap_offset_ = heap_sector * sb;
    e->boot_.assign(first.begin(), first.end());
    if (e->boot_.size() < sb) {
        e->boot_.resize(sb);
        if (auto r = drive.read(offset, e->boot_); !r.ok()) {
            return r.error();
        }
    }
    e->was_dirty_ = (le16(e->boot_.data() + 106) & kVolumeDirty) != 0;

    // The root folder holds the bitmap entry and the up-case table entry.
    auto list = e->folder_slots(Folder{e->root_cluster_, false, 0, {}});
    if (!list.ok()) {
        return list.error();
    }
    u32 bitmap_first = 0;
    u64 bitmap_length = 0;
    u32 upcase_first = 0;
    u64 upcase_length = 0;
    for (const u64 at : list.value()) {
        auto got = e->bytes_at(at);
        if (!got.ok()) {
            return got.error();
        }
        const u8* x = got.value();
        if (x[0] == 0x00) {
            break;
        }
        if (x[0] == kTypeBitmap && (x[1] & 1U) == 0 && bitmap_first == 0) {
            bitmap_first = le32(x + 20);
            bitmap_length = le64(x + 24);
        } else if (x[0] == kTypeUpcase && upcase_first == 0) {
            upcase_first = le32(x + 20);
            upcase_length = le64(x + 24);
        }
    }
    const u64 bitmap_need = (u64{e->clusters_} + 7) / 8;
    if (bitmap_first == 0 || bitmap_length < bitmap_need || upcase_first == 0 || upcase_length < 2 ||
        upcase_length > 131072) {
        return fail(ErrorCode::parse, "The exFAT root folder has no valid bitmap or up-case table");
    }
    auto bitmap_chain = e->chain(bitmap_first);
    if (!bitmap_chain.ok()) {
        return bitmap_chain.error();
    }
    e->bitmap_clusters_ = std::move(bitmap_chain).value();
    if (u64{e->bitmap_clusters_.size()} * e->cluster_bytes() < bitmap_need) {
        return fail(ErrorCode::parse, "The exFAT bitmap is shorter than its length");
    }
    e->bitmap_.resize(static_cast<usize>(bitmap_need));
    const u64 cb = e->cluster_bytes();
    for (usize i = 0; u64{i} * cb < bitmap_need; ++i) {
        const u64 take = std::min<u64>(cb, bitmap_need - u64{i} * cb);
        std::vector<u8> part(static_cast<usize>((take + sb - 1) / sb * sb));
        if (auto r = drive.read(offset + e->cluster_offset(e->bitmap_clusters_[i]), part); !r.ok()) {
            return r.error();
        }
        std::copy_n(part.begin(), static_cast<usize>(take), e->bitmap_.begin() + static_cast<std::ptrdiff_t>(i * cb));
    }
    e->bitmap_dirty_.reset(static_cast<usize>((bitmap_need + sb - 1) / sb));
    for (u32 c = 2; c < e->clusters_ + 2; ++c) {
        e->free_ += e->used(c) ? 0U : 1U;
    }

    // The up-case table: FFFFh and a count give a run of characters that map to themselves.
    auto upcase_chain = e->chain(upcase_first);
    if (!upcase_chain.ok()) {
        return upcase_chain.error();
    }
    std::vector<u8> table;
    for (const u32 c : upcase_chain.value()) {
        if (table.size() >= upcase_length) {
            break;
        }
        std::vector<u8> part(static_cast<usize>(cb));
        if (auto r = drive.read(offset + e->cluster_offset(c), part); !r.ok()) {
            return r.error();
        }
        table.insert(table.end(), part.begin(), part.end());
    }
    if (table.size() < upcase_length) {
        return fail(ErrorCode::parse, "The exFAT up-case table is shorter than its length");
    }
    e->upcase_.resize(65536);
    for (u32 i = 0; i < 65536; ++i) {
        e->upcase_[i] = static_cast<u16>(i);
    }
    u32 code = 0;
    for (usize i = 0; i + 1 < upcase_length && code < 65536; i += 2) {
        const u16 v = le16(table.data() + i);
        if (v == 0xFFFF && i + 3 < upcase_length) {
            i += 2;
            code += le16(table.data() + i);
            continue;
        }
        e->upcase_[code++] = v;
    }
    return e;
}

/// Multiplies the free clusters by the cluster size.
u64 ExfatEditor::free_bytes() const {
    return u64{free_} * cluster_bytes();
}

/// The cluster heap starts with cluster 2.
u64 ExfatEditor::cluster_offset(u32 cluster) const noexcept {
    return heap_offset_ + (u64{cluster - 2} << (cluster_shift_ + static_cast<u32>(std::countr_zero(sector_bytes_))));
}

/// Bit 0 of the bitmap is cluster 2.
bool ExfatEditor::used(u32 cluster) const noexcept {
    const u32 i = cluster - 2;
    return (bitmap_[i / 8] & (1U << (i % 8))) != 0;
}

/// Changes the bit, the free count and the dirty mark of its sector.
void ExfatEditor::set_used(u32 cluster, bool on) noexcept {
    const u32 i = cluster - 2;
    const auto bit = static_cast<u8>(1U << (i % 8));
    u8& byte = bitmap_[i / 8];
    if (((byte & bit) != 0) == on) {
        return;
    }
    byte = on ? static_cast<u8>(byte | bit) : static_cast<u8>(byte & ~bit);
    free_ = on ? free_ - 1 : free_ + 1;
    bitmap_dirty_.mark(i / 8 / sector_bytes_);
}

/// Reads the entry through the sector cache.
Result<u32> ExfatEditor::fat_get(u32 cluster) const {
    auto got = bytes_at(fat_offset_ + u64{cluster} * 4);
    if (!got.ok()) {
        return got.error();
    }
    return le32(got.value());
}

/// Writes the entry through the sector cache.
Result<void> ExfatEditor::fat_set(u32 cluster, u32 value) {
    const u64 at = fat_offset_ + u64{cluster} * 4;
    auto got = bytes_at(at);
    if (!got.ok()) {
        return got.error();
    }
    put_le32(got.value(), value);
    touch(at);
    return {};
}

/// Follows the links until the end of the chain.
Result<std::vector<u32>> ExfatEditor::chain(u32 first) const {
    std::vector<u32> out;
    u32 c = first;
    while (true) {
        if (c < 2 || c >= u64{clusters_} + 2 || out.size() > clusters_) {
            return fail(ErrorCode::parse, "A cluster chain of the exFAT FAT is damaged");
        }
        out.push_back(c);
        auto next = fat_get(c);
        if (!next.ok()) {
            return next.error();
        }
        if (next.value() == kEndOfChain || next.value() >= kBad) {
            return out;
        }
        c = next.value();
    }
}

/// Looks from the cluster after the last allocation to the end, then from the start; full bytes go 8 at a time.
u32 ExfatEditor::find_run(u32 count) const noexcept {
    const u32 end = clusters_ + 2;
    const auto scan = [&](u32 from, u32 to) -> u32 {
        u32 run = 0;
        u32 start = 0;
        for (u32 c = from; c < to;) {
            const u32 i = c - 2;
            if ((i & 7U) == 0 && c + 8 <= to && bitmap_[i / 8] == 0xFF) {
                run = 0;
                c += 8;
                continue;
            }
            if (used(c)) {
                run = 0;
            } else {
                start = run == 0 ? c : start;
                if (++run == count) {
                    return start;
                }
            }
            ++c;
        }
        return 0;
    };
    const u32 hint = next_ >= 2 && next_ < end ? next_ : 2;
    const u32 found = scan(hint, end);
    return found != 0 || hint == 2 ? found : scan(2, std::min(end, hint + count));
}

/// Takes a run when there is one; else the first free clusters, linked in the FAT.
Result<ExfatEditor::Run> ExfatEditor::allocate(u32 count) {
    if (count > free_) {
        return fail(ErrorCode::io, "The disk is full");
    }
    Run run;
    run.clusters.reserve(count);
    if (const u32 start = find_run(count); start != 0) {
        for (u32 k = 0; k < count; ++k) {
            run.clusters.push_back(start + k);
        }
        run.contiguous = true;
    } else {
        for (u32 c = 2; c < clusters_ + 2 && run.clusters.size() < count; ++c) {
            if (!used(c)) {
                run.clusters.push_back(c);
            }
        }
        for (usize i = 0; i < run.clusters.size(); ++i) {
            const u32 link = i + 1 < run.clusters.size() ? run.clusters[i + 1] : kEndOfChain;
            if (auto r = fat_set(run.clusters[i], link); !r.ok()) {
                return r.error();
            }
        }
    }
    for (const u32 c : run.clusters) {
        set_used(c, true);
    }
    next_ = run.clusters.back() + 1;
    return run;
}

/// Clears the bits of the run, or of each cluster of the chain (and its FAT entries).
Result<void> ExfatEditor::release(u32 first, bool contiguous, u64 size) {
    if (first < 2 || first >= u64{clusters_} + 2) {
        return {};
    }
    const u64 count = std::max<u64>(1, (size + cluster_bytes() - 1) / cluster_bytes());
    if (contiguous) {
        for (u64 k = 0; k < count && first + k < u64{clusters_} + 2; ++k) {
            set_used(static_cast<u32>(first + k), false);
        }
        return {};
    }
    auto list = chain(first);
    if (!list.ok()) {
        return list.error();
    }
    for (const u32 c : list.value()) {
        set_used(c, false);
        if (auto r = fat_set(c, 0); !r.ok()) {
            return r;
        }
    }
    return {};
}

/// The root folder and a folder with a FAT chain follow the chain; another folder is its run of clusters.
Result<std::vector<u64>> ExfatEditor::folder_slots(const Folder& folder) const {
    std::vector<u32> clusters;
    if (folder.first == root_cluster_ || !folder.contiguous) {
        auto list = chain(folder.first);
        if (!list.ok()) {
            return list.error();
        }
        clusters = std::move(list).value();
    } else {
        const u64 count = (folder.size + cluster_bytes() - 1) / cluster_bytes();
        if (folder.first + count > u64{clusters_} + 2) {
            return fail(ErrorCode::parse, "An exFAT folder goes past the end of the cluster heap");
        }
        for (u64 k = 0; k < count; ++k) {
            clusters.push_back(static_cast<u32>(folder.first + k));
        }
    }
    std::vector<u64> out;
    const u64 per = cluster_bytes() / kEntry;
    out.reserve(static_cast<usize>(per * clusters.size()));
    for (const u32 c : clusters) {
        for (u64 i = 0; i < per; ++i) {
            out.push_back(cluster_offset(c) + i * kEntry);
        }
    }
    return out;
}

/// Reads the attributes of the File entry, the stream values and the name of the File Name entries, and puts the
/// name in upper case.
ExfatEditor::Found ExfatEditor::found_of(std::span<const u8> set, std::vector<u64> slots, u32 parent) const {
    Found f;
    f.parent = parent;
    f.slots = std::move(slots);
    f.attributes = le16(set.data() + 4);
    const u8* stream = set.data() + kEntry;
    f.contiguous = (stream[1] & kNoFatChain) != 0;
    f.first = le32(stream + 20);
    f.size = le64(stream + 24);
    const usize length = stream[3];
    for (usize k = 2; k * kEntry < set.size() && f.name.size() < length; ++k) {
        const u8* n = set.data() + k * kEntry;
        if (n[0] != kTypeName) {
            continue;
        }
        for (usize c = 0; c < kNameChars && f.name.size() < length; ++c) {
            f.name += static_cast<char16_t>(le16(n + 2 + c * 2));
        }
    }
    f.key = upcase(f.name);
    return f;
}

/// Reads each File entry with its secondary entries and checks the set checksum.
Result<const std::vector<ExfatEditor::Found>*> ExfatEditor::entries(const Folder& folder) const {
    if (const auto* kept = listings_.find(folder.first); kept != nullptr) {
        return kept;
    }
    auto slots = folder_slots(folder);
    if (!slots.ok()) {
        return slots.error();
    }
    const auto& s = slots.value();
    std::vector<Found> out;
    std::vector<u8> set;
    for (usize i = 0; i < s.size(); ++i) {
        auto got = bytes_at(s[i]);
        if (!got.ok()) {
            return got.error();
        }
        const u8* e = got.value();
        if (e[0] == 0x00) {
            break;
        }
        const usize count = e[1];
        if (e[0] != kTypeFile || count < 2 || i + count >= s.size()) {
            continue;
        }
        set.clear();
        for (usize k = 0; k <= count; ++k) {
            auto part = bytes_at(s[i + k]);
            if (!part.ok()) {
                return part.error();
            }
            set.insert(set.end(), part.value(), part.value() + kEntry);
        }
        if (le16(set.data() + 2) != exfat_set_checksum(set) || set[kEntry] != kTypeStream) {
            continue;
        }
        Found f = found_of(set,
                           std::vector<u64>(s.begin() + static_cast<std::ptrdiff_t>(i),
                                            s.begin() + static_cast<std::ptrdiff_t>(i + count + 1)),
                           folder.first);
        out.push_back(std::move(f));
        i += count;
    }
    return &listings_.store(folder.first, std::move(out));
}

/// Walks the folders of the path from the root folder.
Result<std::pair<ExfatEditor::Folder, std::string>> ExfatEditor::parent_of(std::string_view path) const {
    const auto names = path_names(path);
    if (names.empty()) {
        return fail(ErrorCode::invalid_argument, "The path names the root folder");
    }
    Folder folder{root_cluster_, false, 0, {}};
    for (usize i = 0; i + 1 < names.size(); ++i) {
        auto found = lookup(folder, names[i]);
        if (!found.ok()) {
            return fail(ErrorCode::not_found, "The folder " + names[i] + " is not on the disk");
        }
        if (!found.value().folder()) {
            return fail(ErrorCode::not_found, names[i] + " is a file, not a folder");
        }
        folder = found.value().as_folder();
    }
    return std::pair<Folder, std::string>{std::move(folder), names.back()};
}

/// Compares the names in upper case, as the volume does.
Result<ExfatEditor::Found> ExfatEditor::lookup(const Folder& folder, std::string_view name) const {
    auto list = entries(folder);
    if (!list.ok()) {
        return list.error();
    }
    const std::u16string want = upcase(udf::utf8_to_utf16(name));
    for (const auto& f : *list.value()) {
        if (f.key == want) {
            return f;
        }
    }
    return fail(ErrorCode::not_found, std::string(name) + " is not on the disk");
}

/// Maps each unit through the table.
std::u16string ExfatEditor::upcase(const std::u16string& name) const {
    std::u16string out(name);
    for (auto& c : out) {
        c = static_cast<char16_t>(upcase_[c]);
    }
    return out;
}

/// Fills the three kinds of entries and computes the name hash and the set checksum.
std::vector<u8> ExfatEditor::make_set(const std::u16string& name, u16 attributes, const DateTime& modified,
                                      bool contiguous, u32 first, u64 size) const {
    const usize names = (name.size() + kNameChars - 1) / kNameChars;
    std::vector<u8> set((2 + names) * kEntry, 0);
    u8* file = set.data();
    file[0] = kTypeFile;
    file[1] = static_cast<u8>(1 + names);
    put_le16(file + 4, attributes);
    const u32 stamp = exfat_stamp(modified);
    put_le32(file + 8, stamp);
    put_le32(file + 12, stamp);
    put_le32(file + 16, stamp);
    const u8 tens = modified.valid() && modified.year >= 1980 && modified.second % 2 == 1 ? 100 : 0;
    file[20] = tens;
    file[21] = tens;
    file[22] = exfat_utc(modified);
    file[23] = exfat_utc(modified);
    file[24] = exfat_utc(modified);
    u8* stream = set.data() + kEntry;
    stream[0] = kTypeStream;
    stream[1] = static_cast<u8>(kAllocationPossible | (contiguous && first != 0 ? kNoFatChain : 0U));
    stream[3] = static_cast<u8>(name.size());
    u16 hash = 0;
    for (const char16_t c : upcase(name)) {
        hash = exfat_sum_step(hash, static_cast<u8>(c & 0xFFU));
        hash = exfat_sum_step(hash, static_cast<u8>(c >> 8U));
    }
    put_le16(stream + 4, hash);
    put_le64(stream + 8, size);
    put_le32(stream + 20, first);
    put_le64(stream + 24, size);
    for (usize k = 0; k < names; ++k) {
        u8* n = set.data() + (2 + k) * kEntry;
        n[0] = kTypeName;
        for (usize c = 0; c < kNameChars && k * kNameChars + c < name.size(); ++c) {
            put_le16(n + 2 + c * 2, name[k * kNameChars + c]);
        }
    }
    put_le16(file + 2, exfat_set_checksum(set));
    return set;
}

/// Finds a run of entries that are not in use (the end entry and the entries after it count), else extends.
Result<std::vector<u64>> ExfatEditor::write_set(Folder& folder, std::span<u8> set) {
    const usize need = set.size() / kEntry;
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto slots = folder_slots(folder);
        if (!slots.ok()) {
            return slots.error();
        }
        const auto& s = slots.value();
        usize run = 0;
        for (usize i = 0; i < s.size(); ++i) {
            auto got = bytes_at(s[i]);
            if (!got.ok()) {
                return got.error();
            }
            run = (got.value()[0] & kInUse) == 0 ? run + 1 : 0;
            if (run < need) {
                continue;
            }
            std::vector<u64> out(s.begin() + static_cast<std::ptrdiff_t>(i + 1 - need),
                                 s.begin() + static_cast<std::ptrdiff_t>(i + 1));
            for (usize k = 0; k < need; ++k) {
                auto slot = bytes_at(out[k]);
                if (!slot.ok()) {
                    return slot.error();
                }
                std::memcpy(slot.value(), set.data() + k * kEntry, kEntry);
                touch(out[k]);
            }
            if (auto* kept = listings_.edit(folder.first); kept != nullptr) {
                kept->push_back(found_of(set, out, folder.first));
            }
            return out;
        }
        if (auto r = extend(folder); !r.ok()) {
            return r.error();
        }
    }
    return fail(ErrorCode::io, "The folder is full");
}

/// Takes the next cluster for a run when it is free, else changes the run to a FAT chain; then writes the new length
/// in the Stream Extension entry of the folder.
Result<void> ExfatEditor::extend(Folder& folder) {
    const u64 cb = cluster_bytes();
    if (folder.first == root_cluster_) {
        auto list = chain(folder.first);
        if (!list.ok()) {
            return list.error();
        }
        auto more = allocate(1);
        if (!more.ok()) {
            return more.error();
        }
        const u32 added = more.value().clusters.front();
        if (auto r = fat_set(list.value().back(), added); !r.ok()) {
            return r;
        }
        if (auto r = fat_set(added, kEndOfChain); !r.ok()) {
            return r;
        }
        clear_range(cluster_offset(added), cb);
        return {};
    }
    if (folder.size >= u64{256} << 20U) {
        return fail(ErrorCode::io, "An exFAT folder has 256 MiB at most");
    }
    const auto count = static_cast<u32>((folder.size + cb - 1) / cb);
    u32 added = 0;
    if (folder.contiguous) {
        const u32 after = folder.first + count;
        if (after < clusters_ + 2 && !used(after)) {
            set_used(after, true);
            added = after;
        } else {
            // The run becomes a FAT chain.
            for (u32 k = 0; k < count; ++k) {
                if (auto r = fat_set(folder.first + k, k + 1 < count ? folder.first + k + 1 : kEndOfChain); !r.ok()) {
                    return r;
                }
            }
            folder.contiguous = false;
        }
    }
    if (added == 0) {
        auto list = chain(folder.first);
        if (!list.ok()) {
            return list.error();
        }
        auto more = allocate(1);
        if (!more.ok()) {
            return more.error();
        }
        added = more.value().clusters.front();
        if (auto r = fat_set(list.value().back(), added); !r.ok()) {
            return r;
        }
        if (auto r = fat_set(added, kEndOfChain); !r.ok()) {
            return r;
        }
    }
    clear_range(cluster_offset(added), cb);
    folder.size += cb;
    auto got = bytes_at(folder.set.at(1));
    if (!got.ok()) {
        return got.error();
    }
    u8* stream = got.value();
    stream[1] = static_cast<u8>(kAllocationPossible | (folder.contiguous ? kNoFatChain : 0U));
    put_le64(stream + 8, folder.size);
    put_le64(stream + 24, folder.size);
    touch(folder.set[1]);
    listings_.drop(folder.parent);
    return reseal(folder.set);
}

/// Reads the entries of the set, computes the checksum and writes it in the File entry.
Result<void> ExfatEditor::reseal(const std::vector<u64>& slots) {
    std::vector<u8> set;
    for (const u64 at : slots) {
        auto got = bytes_at(at);
        if (!got.ok()) {
            return got.error();
        }
        set.insert(set.end(), got.value(), got.value() + kEntry);
    }
    auto file = bytes_at(slots.front());
    if (!file.ok()) {
        return file.error();
    }
    put_le16(file.value() + 2, exfat_set_checksum(set));
    touch(slots.front());
    return {};
}

/// Changes bit 7 of the type of each entry, and takes the name out of the kept list of the folder.
Result<void> ExfatEditor::set_in_use(const Found& found, bool on) {
    for (const u64 at : found.slots) {
        auto got = bytes_at(at);
        if (!got.ok()) {
            return got.error();
        }
        got.value()[0] = on ? static_cast<u8>(got.value()[0] | kInUse) : static_cast<u8>(got.value()[0] & ~kInUse);
        touch(at);
    }
    if (auto* kept = on ? nullptr : listings_.edit(found.parent); kept != nullptr) {
        std::erase_if(*kept, [&found](const Found& f) { return f.slots == found.slots; });
    } else {
        listings_.drop(found.parent);
    }
    return {};
}

/// Writes VolumeFlags with VolumeDirty in the main boot sector (the boot checksum does not cover it) and flushes.
Result<void> ExfatEditor::begin_change() {
    if (changing_ || was_dirty_) {
        return {};
    }
    put_le16(boot_.data() + 106, static_cast<u16>(le16(boot_.data() + 106) | kVolumeDirty));
    if (auto r = drive_.write(offset_, boot_); !r.ok()) {
        return r;
    }
    changing_ = true;
    return drive_.flush();
}

/// Checks the name, takes the clusters, writes the data, then the bitmap, the FAT and the entry set.
Result<void> ExfatEditor::add_file(std::string_view path, u64 size, const FileDataReader& read,
                                   const AddFileOptions& options) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    auto& [folder, name] = parent.value();
    const std::u16string utf16 = udf::utf8_to_utf16(name);
    if (bad_windows_name(name) || utf16.size() > kMaxName) {
        return fail(ErrorCode::invalid_argument, "The name " + name + " is not valid on exFAT");
    }
    if (auto old = lookup(folder, name); old.ok()) {
        if (!options.replace || old.value().folder()) {
            return fail(ErrorCode::conflict, name + " is on the disk already");
        }
        if (auto r = begin_change(); !r.ok()) {
            return r;
        }
        if (auto r = remove_now(path); !r.ok()) {
            return r;
        }
    }
    const u64 cb = cluster_bytes();
    if ((size + cb - 1) / cb > free_) {
        return fail(ErrorCode::io, "The disk is full");
    }
    if (auto r = begin_change(); !r.ok()) {
        return r;
    }
    Run run;
    if (size > 0) {
        auto got = allocate(static_cast<u32>((size + cb - 1) / cb));
        if (!got.ok()) {
            return got.error();
        }
        run = std::move(got).value();
    }
    const u32 first = run.clusters.empty() ? 0 : run.clusters.front();
    auto wrote = write_runs(run.clusters, cb, size, read, options);
    if (wrote.ok()) {
        auto set = make_set(utf16, kAttrArchive, options.modified, run.contiguous, first, size);
        auto slots = write_set(folder, set);
        if (slots.ok()) {
            return flush();
        }
        wrote = slots.error();
    }
    (void)release(first, run.contiguous, size);
    (void)flush();
    return wrote;
}

/// Makes each missing folder of the path (or only the last one) with one cleared cluster and no FAT chain.
Result<void> ExfatEditor::make_folder(std::string_view path, const DateTime& modified, bool parents) {
    const auto names = path_names(path);
    Folder folder{root_cluster_, false, 0, {}};
    for (usize i = 0; i < names.size(); ++i) {
        auto found = lookup(folder, names[i]);
        if (found.ok()) {
            if (!found.value().folder()) {
                return fail(ErrorCode::conflict, names[i] + " is a file, not a folder");
            }
            folder = found.value().as_folder();
            continue;
        }
        if (i + 1 < names.size() && !parents) {
            return fail(ErrorCode::not_found, "The folder " + names[i] + " is not on the disk");
        }
        const std::u16string utf16 = udf::utf8_to_utf16(names[i]);
        if (bad_windows_name(names[i]) || utf16.size() > kMaxName) {
            return fail(ErrorCode::invalid_argument, "The name " + names[i] + " is not valid on exFAT");
        }
        if (auto r = begin_change(); !r.ok()) {
            return r;
        }
        auto got = allocate(1);
        if (!got.ok()) {
            return got.error();
        }
        const u32 cluster = got.value().clusters.front();
        listings_.drop(cluster);
        clear_range(cluster_offset(cluster), cluster_bytes());
        auto set = make_set(utf16, kAttrFolder, modified, true, cluster, cluster_bytes());
        auto slots = write_set(folder, set);
        if (!slots.ok()) {
            (void)release(cluster, true, cluster_bytes());
            (void)flush();
            return slots.error();
        }
        folder = Folder{cluster, true, cluster_bytes(), std::move(slots).value(), folder.first};
    }
    return flush();
}

/// Deletes the path, then writes the changes.
Result<void> ExfatEditor::remove(std::string_view path) {
    if (auto r = begin_change(); !r.ok()) {
        return r;
    }
    auto removed = remove_now(path);
    auto flushed = flush();
    return removed.ok() ? flushed : removed;
}

/// Deletes the files and folders inside a folder first, then the entry set, then frees the clusters.
Result<void> ExfatEditor::remove_now(std::string_view path) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    auto found = lookup(parent.value().first, parent.value().second);
    if (!found.ok()) {
        return found.error();
    }
    const Found f = std::move(found).value();
    if (f.folder() && f.first != 0) {
        auto inside = entries(f.as_folder());
        if (!inside.ok()) {
            return inside.error();
        }
        const std::vector<Found> children = *inside.value();
        listings_.drop(f.first);
        for (const auto& child : children) {
            if (auto r = remove_now(child_path(path, utf8_of(child.name))); !r.ok()) {
                return r;
            }
        }
    }
    if (auto r = set_in_use(f, false); !r.ok()) {
        return r;
    }
    return release(f.first, f.contiguous, f.size);
}

/// Writes the new set first with the attributes, the dates and the stream of the old set; then deletes the old set.
Result<void> ExfatEditor::rename(std::string_view path, std::string_view new_name) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    auto& folder = parent.value().first;
    auto found = lookup(folder, parent.value().second);
    if (!found.ok()) {
        return found.error();
    }
    const std::u16string utf16 = udf::utf8_to_utf16(new_name);
    if (bad_windows_name(new_name) || utf16.size() > kMaxName) {
        return fail(ErrorCode::invalid_argument, "The name " + std::string(new_name) + " is not valid on exFAT");
    }
    if (auto other = lookup(folder, new_name); other.ok() && other.value().slots != found.value().slots) {
        return fail(ErrorCode::conflict, std::string(new_name) + " is on the disk already");
    }
    const Found f = std::move(found).value();
    std::array<u8, kEntry * 2> old{};
    for (usize k = 0; k < 2; ++k) {
        auto got = bytes_at(f.slots[k]);
        if (!got.ok()) {
            return got.error();
        }
        std::memcpy(old.data() + k * kEntry, got.value(), kEntry);
    }
    auto set = make_set(utf16, f.attributes, {}, f.contiguous, f.first, f.size);
    // Keep the dates of the File entry and the lengths and flags of the stream.
    std::memcpy(set.data() + 4, old.data() + 4, 28);
    std::memcpy(set.data() + kEntry + 1, old.data() + kEntry + 1, 2);
    std::memcpy(set.data() + kEntry + 6, old.data() + kEntry + 6, 26);
    put_le16(set.data() + 2, exfat_set_checksum(set));
    if (auto r = begin_change(); !r.ok()) {
        return r;
    }
    if (auto r = set_in_use(f, false); !r.ok()) {
        return r;
    }
    auto slots = write_set(folder, set);
    if (!slots.ok()) {
        (void)set_in_use(f, true);
        (void)flush();
        return slots.error();
    }
    return flush();
}

/// Writes the changed bitmap sectors, then the FAT and folder sectors, then clears VolumeDirty.
Result<void> ExfatEditor::flush() {
    const u64 sb = sector_bytes_;
    const u64 cb = cluster_bytes();
    std::vector<u8> sector(static_cast<usize>(sb));
    for (const usize s : bitmap_dirty_.take()) {
        const u64 from = u64{s} * sb;
        std::fill(sector.begin(), sector.end(), u8{0});
        std::copy_n(bitmap_.begin() + static_cast<std::ptrdiff_t>(from),
                    static_cast<usize>(std::min<u64>(sb, bitmap_.size() - from)), sector.begin());
        const u64 at = cluster_offset(bitmap_clusters_[static_cast<usize>(from / cb)]) + from % cb;
        if (auto r = drive_.write(offset_ + at, sector); !r.ok()) {
            return r;
        }
    }
    if (auto r = write_cached(); !r.ok()) {
        return r;
    }
    if (changing_) {
        if (auto r = drive_.flush(); !r.ok()) {
            return r;
        }
        put_le16(boot_.data() + 106, static_cast<u16>(le16(boot_.data() + 106) & ~kVolumeDirty));
        if (auto r = drive_.write(offset_, boot_); !r.ok()) {
            return r;
        }
        changing_ = false;
    }
    return drive_.flush();
}

}  // namespace dc::fs::detail
