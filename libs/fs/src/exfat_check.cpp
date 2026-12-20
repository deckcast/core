// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The exFAT checker (check_exfat()), from the exFAT file system specification that Microsoft published in 2019. The
/// passes follow fsck.exfat: the boot region and its backup, the FAT, the allocation bitmap and the up-case table, each
/// entry set of each folder from the root, then the clusters against the allocation bitmap.

#include "exfat_util.hpp"
#include "fat_checker.hpp"
#include "le_bytes.hpp"
#include "report_text.hpp"

#include <deckcast/fs/volume_format.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <unordered_set>

namespace dc::fs {

namespace detail {

namespace {

/// The bytes of one directory entry.
constexpr usize kEntryBytes = 32;
/// The entry types.
constexpr u8 kTypeEnd = 0x00;
constexpr u8 kTypeBitmap = 0x81;
constexpr u8 kTypeUpcase = 0x82;
constexpr u8 kTypeLabel = 0x83;
constexpr u8 kTypeFile = 0x85;
constexpr u8 kTypeStream = 0xC0;
constexpr u8 kTypeName = 0xC1;
/// The bits of the general secondary flags.
constexpr u8 kAllocationPossible = 0x01;
constexpr u8 kNoFatChain = 0x02;
/// The folder attribute.
constexpr u16 kAttrDirectory = 0x0010;
/// The characters of one File Name entry.
constexpr usize kNameChars = 15;
/// The largest folder of exFAT: 256 MiB.
constexpr u64 kFolderMaxBytes = u64{256} << 20U;
/// The bits of the volume flags.
constexpr u16 kVolumeDirty = 0x0002;
constexpr u16 kMediaFailure = 0x0004;

/// Tells if the checksum sector of a boot region (sector 11) holds the checksum of sectors 0 to 10 in each of its
/// four-byte words.
bool boot_region_valid(std::span<const u8> region, u32 sector_bytes) {
    const u32 sum = exfat_boot_checksum(region.first(11 * usize{sector_bytes}), sector_bytes);
    for (usize i = 11 * usize{sector_bytes}; i + 4 <= 12 * usize{sector_bytes}; i += 4) {
        if (le32(region.data() + i) != sum) {
            return false;
        }
    }
    return true;
}

}  // namespace

/// Reads the boot sector, then runs the passes.
Result<void> ExfatChecker::check() {
    std::array<u8, 512> first{};
    if (auto r = read(0, first); !r.ok()) {
        return r.error();
    }
    auto parsed = parse_exfat_boot(first);
    if (!parsed.ok()) {
        return parsed.error();
    }
    boot_ = parsed.value();
    report_.version = std::to_string(boot_.revision >> 8U) + "." + std::to_string(boot_.revision & 0xFFU);
    clusters_ = boot_.clusters;
    cluster_bytes_ = boot_.cluster_bytes;
    heap_offset_ = boot_.heap_offset;
    entry_bits_ = 32;
    bad_mark_ = 0xFFFFFFF7;
    size_limit_ = ~u64{0};

    if (auto r = check_boot_region(); !r.ok()) {
        return r.error();
    }
    if (restored_) {
        return {};  // The next pass reads the volume with the boot region of the backup.
    }
    if (auto r = load_fat(boot_.fat_offset, boot_.fat_bytes, 1, boot_.fat_bytes); !r.ok()) {
        return r.error();
    }
    if (fat_[0] != 0xFFFFFFF8 || fat_[1] != 0xFFFFFFFF) {
        add(FindingLevel::warning, "fat-media",
            "FAT entries 0 and 1 are " + hex(fat_[0], 8) + "h and " + hex(fat_[1], 8) +
                "h, not FFFFFFF8h and FFFFFFFFh",
            boot_.fat_offset);
        if (repairing()) {
            fat_set(0, 0xFFFFFFF8);
            fat_set(1, 0xFFFFFFFF);
            fix("fat-media", "Wrote FFFFFFF8h and FFFFFFFFh to FAT entries 0 and 1", boot_.fat_offset);
        }
    }
    progress(0.1);

    visited_.assign(static_cast<usize>((u64{clusters_} + 2 + 7) / 8), 0);
    visited_[boot_.root_cluster / 8] |= static_cast<u8>(1U << (boot_.root_cluster % 8));
    std::vector<Folder> todo;
    todo.push_back(Folder{boot_.root_cluster, false, 0, add_owner("/"), "/"});
    u64 done = 0;
    while (!todo.empty()) {
        if (stopped()) {
            return {};
        }
        const Folder folder = std::move(todo.back());
        todo.pop_back();
        auto bytes = folder_bytes(folder);
        if (!bytes.ok()) {
            return bytes.error();
        }
        if (folder.path == "/") {
            if (auto r = load_root_tables(bytes.value()); !r.ok()) {
                return r.error();
            }
        }
        check_folder(folder, bytes.value(), todo);
        ++done;
        progress(0.1 + 0.8 * static_cast<f64>(done) / static_cast<f64>(done + todo.size()));
    }

    if (have_bitmap_) {
        check_bitmap();
    }
    if (repairing()) {
        return write_fat(boot_.fat_offset, 1, boot_.fat_bytes);
    }
    return {};
}

/// Compares the clusters of the files with the allocation bitmap and the percent in use of the boot sector. In the
/// repair mode the bitmap takes the clusters of the files, as fsck.exfat writes it again.
void ExfatChecker::check_bitmap() {
    if (repairing()) {
        bitmap_fixed_ = bitmap_;
    }
    // The bitmap starts at cluster 2; the ledger uses cluster numbers.
    std::vector<u8> shifted(static_cast<usize>((u64{clusters_} + 2 + 7) / 8), 0);
    shifted[0] = 0x03;
    for_each_bit_run(bitmap_, 0, clusters_, true, [&](u64 from, u64 count) {
        for (u64 c = from + 2; c < from + 2 + count; ++c) {
            shifted[static_cast<usize>(c / 8)] |= static_cast<u8>(1U << (c % 8));
        }
    });
    check_clusters(shifted, {});
    if (repairing()) {
        cut_shared();
        write_bitmap();
    }
    if (boot_.percent_in_use != 0xFF) {
        const u64 used = count_set_bits(repairing() ? bitmap_fixed_ : bitmap_, clusters_);
        const u64 percent = used * 100 / clusters_;
        if (static_cast<u64>(std::llabs(static_cast<long long>(percent) - boot_.percent_in_use)) > 1) {
            add(FindingLevel::info, "percent-in-use",
                "The boot sector gives " + std::to_string(boot_.percent_in_use) + " percent in use, the bitmap " +
                    std::to_string(percent),
                112);
            if (repairing() && bitmap_fixed_ != bitmap_) {
                // The percent is not in the boot checksum. Like the other info findings, it changes only with the
                // bitmap.
                const std::array<u8, 1> value{static_cast<u8>(percent)};
                (void)patch(112, value);
                fix("percent-in-use", "Set the percent in use of the boot sector to " + std::to_string(percent), 112);
            }
        }
    }
}

/// Reads both boot regions (24 sectors) and checks the checksums, the signatures and the flags.
Result<void> ExfatChecker::check_boot_region() {
    const u32 sb = boot_.sector_bytes;
    const u64 region = 12 * u64{sb};
    if (boot_.sectors * sb > source_bytes()) {
        add(FindingLevel::problem, "boot-size",
            "The boot sector gives " + std::to_string(boot_.sectors * sb) + " bytes, but the source has only " +
                std::to_string(source_bytes()) + " bytes: the end of the volume is missing",
            72);
    }
    std::vector<u8> main(static_cast<usize>(region));
    if (auto r = read(0, main); !r.ok()) {
        return r.error();
    }
    const bool main_ok = boot_region_valid(main, sb);
    if (!main_ok) {
        add(FindingLevel::problem, "boot-checksum",
            "The checksum sector of the main boot region does not agree with sectors 0 to 10", 11 * u64{sb});
    }
    for (u32 s = 1; s <= 8; ++s) {
        if (le32(main.data() + u64{s} * sb + sb - 4) != 0xAA550000U) {
            add(FindingLevel::warning, "boot-extended-signature",
                "Extended boot sector " + std::to_string(s) + " does not end with its signature", u64{s} * sb + sb - 4);
        }
    }
    if ((boot_.flags & kVolumeDirty) != 0) {
        add(FindingLevel::warning, "volume-dirty",
            "The VolumeDirty flag is set: the volume was not unmounted correctly", 106);
    }
    if ((boot_.flags & kMediaFailure) != 0) {
        add(FindingLevel::warning, "media-failure",
            "The MediaFailure flag is set: the system found a read or write error on the volume", 106);
    }
    if (boot_.fats == 2) {
        add(FindingLevel::info, "texfat", "The volume has two FATs (TexFAT); the check reads the first FAT", 110);
    }
    std::vector<u8> backup(static_cast<usize>(region));
    bool backup_ok = false;
    if (region * 2 > source_bytes() || !read(region, backup).ok()) {
        add(FindingLevel::info, "boot-backup-missing", "The backup boot region cannot be read", region);
    } else if (!boot_region_valid(backup, sb)) {
        add(FindingLevel::warning, "boot-backup-invalid",
            "The checksum sector of the backup boot region does not agree with its sectors", region + 11 * u64{sb});
    } else {
        backup_ok = true;
        for (usize i = 0; i < main.size(); ++i) {
            if (main[i] != backup[i] && i != 106 && i != 107 && i != 112) {
                add(FindingLevel::warning, "boot-backup-differs",
                    "The backup boot region is not the same as the main boot region, first at byte " +
                        std::to_string(i),
                    region + i);
                break;
            }
        }
    }
    if (repairing()) {
        return repair_boot_region(main, backup_ok ? &backup : nullptr, main_ok);
    }
    return {};
}

/// A main region that is not valid takes the backup when the backup is valid (as fsck.exfat restores it), else its
/// checksum is written again. A valid main region goes to a backup that is not valid or not the same. The dirty
/// flag of the main region is cleared.
Result<void> ExfatChecker::repair_boot_region(std::vector<u8>& main, const std::vector<u8>* backup, bool main_ok) {
    const u32 sb = boot_.sector_bytes;
    const u64 region = 12 * u64{sb};
    if (!main_ok && backup != nullptr) {
        if (auto r = patch(0, *backup); !r.ok()) {
            return r;
        }
        fix("boot-checksum", "Wrote the backup boot region to the main boot region", 0);
        restored_ = true;
        return {};
    }
    if (!main_ok) {
        const u32 sum = exfat_boot_checksum(std::span<const u8>(main).first(11 * usize{sb}), sb);
        for (usize i = 11 * usize{sb}; i + 4 <= 12 * usize{sb}; i += 4) {
            put_le32(main.data() + i, sum);
        }
        if (auto r = patch(11 * u64{sb}, std::span<const u8>(main).subspan(11 * usize{sb}, sb)); !r.ok()) {
            return r;
        }
        fix("boot-checksum", "Wrote the checksum sector of the main boot region again", 11 * u64{sb});
    }
    bool same = backup != nullptr;
    for (usize i = 0; same && i < main.size(); ++i) {
        same = main[i] == (*backup)[i] || i == 106 || i == 107 || i == 112;
    }
    if (region * 2 <= source_bytes() && !same) {
        if (auto r = patch(region, main); !r.ok()) {
            return r;
        }
        fix("boot-backup-differs", "Wrote the main boot region to the backup boot region", region);
    }
    if ((boot_.flags & kVolumeDirty) != 0) {
        std::array<u8, 2> flags{};
        put_le16(flags.data(), static_cast<u16>(boot_.flags & ~kVolumeDirty));
        if (auto r = patch(106, flags); !r.ok()) {
            return r;
        }
        fix("volume-dirty", "Cleared the VolumeDirty flag", 106);
    }
    return {};
}

/// Follows the chain of the folder (or takes its run), adds its clusters to the ledger and reads them.
Result<std::vector<u8>> ExfatChecker::folder_bytes(const Folder& folder) {
    folder_clusters_.clear();
    const u64 offset = cluster_offset(folder.cluster);
    if (folder.contiguous) {
        const u64 count = (folder.size + cluster_bytes_ - 1) / cluster_bytes_;
        if (add_run(folder.cluster, count, folder.owner, offset)) {
            for (u64 i = 0; i < count; ++i) {
                folder_clusters_.push_back(static_cast<u32>(folder.cluster + i));
            }
        }
    } else {
        (void)follow_chain(folder.cluster, folder.owner, offset, &folder_clusters_);
        if (folder.path != "/") {
            check_chain_size(folder_clusters_.size(), folder.size, folder.owner, offset);
        }
    }
    const u64 max_clusters = std::max<u64>(1, kFolderMaxBytes / cluster_bytes_);
    if (folder_clusters_.size() > max_clusters) {
        add(FindingLevel::warning, "folder-size", describe(folder.owner) + " is larger than 256 MiB", offset);
        folder_clusters_.resize(static_cast<usize>(max_clusters));
    }
    std::vector<u8> bytes(static_cast<usize>(folder_clusters_.size() * cluster_bytes_));
    for (usize i = 0; i < folder_clusters_.size(); ++i) {
        const auto part =
            std::span<u8>(bytes).subspan(static_cast<usize>(i * cluster_bytes_), static_cast<usize>(cluster_bytes_));
        if (auto r = read(cluster_offset(folder_clusters_[i]), part); !r.ok()) {
            add(FindingLevel::problem, "folder-read",
                describe(folder.owner) + " cannot be read at cluster " + std::to_string(folder_clusters_[i]),
                cluster_offset(folder_clusters_[i]));
            bytes.resize(static_cast<usize>(i * cluster_bytes_));
            folder_clusters_.resize(i);
            break;
        }
    }
    return bytes;
}

/// Gives the place of the byte through the clusters that folder_bytes() read.
u64 ExfatChecker::folder_offset(const Folder& folder, usize at) const {
    const usize i = static_cast<usize>(at / cluster_bytes_);
    return i < folder_clusters_.size() ? cluster_offset(folder_clusters_[i]) + at % cluster_bytes_
                                       : cluster_offset(folder.cluster);
}

/// Finds the bitmap entry of the first FAT, the up-case table entry and the label entries of the root folder.
Result<void> ExfatChecker::load_root_tables(std::span<const u8> root) {
    bool have_upcase = false;
    u32 labels = 0;
    for (usize at = 0; at + kEntryBytes <= root.size() && root[at] != kTypeEnd; at += kEntryBytes) {
        const u8* e = root.data() + at;
        const u64 off =
            cluster_offset(folder_clusters_.empty() ? boot_.root_cluster
                                                    : folder_clusters_[static_cast<usize>(at / cluster_bytes_)]) +
            at % cluster_bytes_;
        if (e[0] == kTypeBitmap && (e[1] & 1U) == 0 && !have_bitmap_) {
            const u32 first = le32(e + 20);
            const u64 length = le64(e + 24);
            const u64 owner = add_owner("$Bitmap");
            const u64 need = (u64{clusters_} + 7) / 8;
            std::vector<u32> chain;
            (void)follow_chain(first, owner, off, &chain);
            check_chain_size(chain.size(), length, owner, off);
            if (length < need) {
                add(FindingLevel::problem, "bitmap-size",
                    "The allocation bitmap has " + std::to_string(length) + " bytes; the volume needs " +
                        std::to_string(need),
                    off);
                continue;
            }
            bitmap_.assign(static_cast<usize>(need), 0);
            bool ok = chain.size() * cluster_bytes_ >= need;
            for (usize i = 0; ok && u64{i} * cluster_bytes_ < need; ++i) {
                const u64 n = std::min<u64>(cluster_bytes_, need - u64{i} * cluster_bytes_);
                ok = read(cluster_offset(chain[i]),
                          std::span<u8>(bitmap_).subspan(static_cast<usize>(u64{i} * cluster_bytes_),
                                                         static_cast<usize>(n)))
                         .ok();
            }
            if (!ok) {
                add(FindingLevel::problem, "bitmap-read", "The allocation bitmap cannot be read", off);
                bitmap_.clear();
                continue;
            }
            have_bitmap_ = true;
            bitmap_chain_ = std::move(chain);
        } else if (e[0] == kTypeUpcase && !have_upcase) {
            have_upcase = true;
            const u32 sum = le32(e + 4);
            const u32 first = le32(e + 20);
            const u64 length = le64(e + 24);
            const u64 owner = add_owner("$UpCase");
            std::vector<u32> chain;
            (void)follow_chain(first, owner, off, &chain);
            check_chain_size(chain.size(), length, owner, off);
            if (length == 0 || length > 131072 || chain.size() * cluster_bytes_ < length) {
                add(FindingLevel::problem, "upcase-size",
                    "The up-case table has " + std::to_string(length) + " bytes, which is not valid", off);
                continue;
            }
            std::vector<u8> table(static_cast<usize>(chain.size() * cluster_bytes_));
            bool ok = true;
            for (usize i = 0; ok && i < chain.size(); ++i) {
                ok = read(cluster_offset(chain[i]), std::span<u8>(table).subspan(static_cast<usize>(i * cluster_bytes_),
                                                                                 static_cast<usize>(cluster_bytes_)))
                         .ok();
            }
            if (!ok) {
                add(FindingLevel::problem, "upcase-read", "The up-case table cannot be read", off);
                continue;
            }
            table.resize(static_cast<usize>(length));
            u32 actual = 0;
            for (const u8 b : table) {
                actual = exfat_sum32_step(actual, b);
            }
            if (actual != sum) {
                add(FindingLevel::problem, "upcase-checksum",
                    "The up-case table has the checksum " + hex(actual, 8) + "h; its entry gives " + hex(sum, 8) + "h",
                    off);
                if (repairing()) {
                    std::array<u8, 4> value{};
                    put_le32(value.data(), actual);
                    (void)patch(off + 4, value);
                    fix("upcase-checksum", "Set the checksum of the up-case table entry to " + hex(actual, 8) + "h",
                        off);
                }
            }
            upcase_ = exfat_expand_upcase(table);
        } else if (e[0] == kTypeLabel) {
            if (++labels > 1) {
                add(FindingLevel::warning, "label-duplicate", "The root folder has more than one volume label entry",
                    off);
                if (repairing()) {
                    drop_records(std::span<const u64>(&off, 1));
                    fix("label-duplicate", "Deleted a second volume label entry of the root folder", off);
                }
            } else if (e[1] > 11) {
                add(FindingLevel::warning, "label-invalid",
                    "The volume label entry gives " + std::to_string(e[1]) + " characters; the largest is 11", off);
            } else {
                std::u16string label;
                for (usize i = 0; i < e[1]; ++i) {
                    label += static_cast<char16_t>(le16(e + 2 + 2 * i));
                }
                report_.label = name_text(label);
            }
        }
    }
    if (!have_bitmap_ && bitmap_.empty()) {
        add(FindingLevel::problem, "bitmap-missing", "The root folder has no usable allocation bitmap entry",
            cluster_offset(boot_.root_cluster));
    }
    if (!have_upcase) {
        add(FindingLevel::problem, "upcase-missing", "The root folder has no up-case table entry",
            cluster_offset(boot_.root_cluster));
    }
    return {};
}

/// Adds the run, or follows the chain and compares it with the size.
void ExfatChecker::add_stream(u32 first, bool contiguous, u64 size, u64 owner, u64 entry_offset) {
    if (first == 0) {
        if (size != 0) {
            add(FindingLevel::problem, "chain-short",
                describe(owner) + " has " + std::to_string(size) + " bytes, but no cluster", entry_offset);
        }
        return;
    }
    if (contiguous) {
        add_run(first, (size + cluster_bytes_ - 1) / cluster_bytes_, owner, entry_offset);
        return;
    }
    check_chain_size(follow_chain(first, owner, entry_offset), size, owner, entry_offset);
}

/// Reads each entry set: the File entry, the Stream Extension entry, the File Name entries and other secondary
/// entries. It checks the set checksum, the name hash, the sizes and the clusters. In the repair mode it makes the
/// changes of a set in a copy of the set, then writes the copy with a new set checksum.
void ExfatChecker::check_folder(const Folder& folder, std::span<const u8> bytes, std::vector<Folder>& todo) {
    const bool root = folder.path == "/";
    std::unordered_set<std::u16string> names;
    usize at = 0;
    const auto drop_one = [&](std::string_view code, u64 off, const std::string& what) {
        if (repairing()) {
            drop_records(std::span<const u64>(&off, 1));
            fix(code, "In " + describe(folder.owner) + ", deleted " + what, off);
        }
    };
    while (at + kEntryBytes <= bytes.size()) {
        const u8 type = bytes[at];
        const u64 off = folder_offset(folder, at);
        if (type == kTypeEnd) {
            break;
        }
        if ((type & 0x80U) == 0) {  // An entry that is not in use.
            at += kEntryBytes;
            continue;
        }
        if (type == kTypeBitmap || type == kTypeUpcase || type == kTypeLabel) {
            if (!root) {
                add(FindingLevel::warning, "entry-place",
                    describe(folder.owner) + " has an entry of type " + hex(type, 2) +
                        "h that only the root folder can have",
                    off);
                drop_one("entry-place", off, "an entry of type " + hex(type, 2) + "h");
            }
            at += kEntryBytes;
            continue;
        }
        if (type >= 0xA0 && type <= 0xBF) {  // A benign primary entry and its secondary entries.
            at += kEntryBytes * (1 + usize{bytes[at + 1]});
            continue;
        }
        if (type >= 0xC0) {
            add(FindingLevel::warning, "entry-orphan",
                "In " + describe(folder.owner) + ", a secondary entry of type " + hex(type, 2) +
                    "h has no primary entry",
                off);
            drop_one("entry-orphan", off, "a secondary entry of type " + hex(type, 2) + "h without a primary entry");
            at += kEntryBytes;
            continue;
        }
        if (type != kTypeFile) {
            add(FindingLevel::warning, "entry-unknown",
                "In " + describe(folder.owner) + ", an entry has the critical type " + hex(type, 2) +
                    "h, which the check does not know",
                off);
            at += kEntryBytes;
            continue;
        }

        const usize count = bytes[at + 1];
        const usize set_bytes = (1 + count) * kEntryBytes;
        if (count < 2 || count > 18 || at + set_bytes > bytes.size()) {
            add(FindingLevel::problem, "set-invalid",
                "In " + describe(folder.owner) + ", a File entry has " + std::to_string(count) +
                    " secondary entries, which is not valid",
                off);
            drop_one("set-invalid", off, "a File entry with " + std::to_string(count) + " secondary entries");
            at += kEntryBytes;
            continue;
        }
        const auto set = bytes.subspan(at, set_bytes);
        const u8* stream = set.data() + kEntryBytes;
        if (stream[0] != kTypeStream) {
            add(FindingLevel::problem, "set-invalid",
                "In " + describe(folder.owner) + ", a File entry is not followed by a Stream Extension entry", off);
            drop_one("set-invalid", off, "a File entry without a Stream Extension entry");
            at += kEntryBytes;
            continue;
        }
        std::vector<u64> slots;
        std::vector<u8> fixed;
        if (repairing()) {
            for (usize i = 0; i <= count; ++i) {
                slots.push_back(folder_offset(folder, at + i * kEntryBytes));
            }
            fixed.assign(set.begin(), set.end());
        }
        u8* fixed_stream = fixed.empty() ? nullptr : fixed.data() + kEntryBytes;
        bool changed = false;
        u8 flags = stream[1];
        const usize name_length = stream[3];
        const u16 hash = le16(stream + 4);
        u64 valid = le64(stream + 8);
        const u32 first = le32(stream + 20);
        u64 length = le64(stream + 24);
        const usize name_entries = (name_length + kNameChars - 1) / kNameChars;
        bool names_ok = name_length != 0 && name_entries <= count - 1;
        std::u16string name;
        for (usize i = 0; names_ok && i < name_entries; ++i) {
            const u8* n = set.data() + kEntryBytes * (2 + i);
            if (n[0] != kTypeName) {
                names_ok = false;
                break;
            }
            for (usize c = 0; c < kNameChars && name.size() < name_length; ++c) {
                name += static_cast<char16_t>(le16(n + 2 + 2 * c));
            }
        }
        const std::string text = name_text(name);
        const u64 owner = add_owner(child_path(folder.path, names_ok ? text : "(no name)"));
        if (!names_ok) {
            add(FindingLevel::problem, "set-invalid",
                describe(owner) + " has a name length of " + std::to_string(name_length) +
                    " that its File Name entries do not hold",
                off);
            if (repairing()) {
                // fsck.exfat deletes the set; its clusters become free in the next pass.
                drop_records(slots);
                fix("set-invalid", "Deleted the entry set of " + describe(owner) + ", whose name is not valid", off);
                at += set_bytes;
                continue;
            }
        }
        const bool checksum_bad = le16(set.data() + 2) != exfat_set_checksum(set);
        if (checksum_bad) {
            add(FindingLevel::problem, "set-checksum",
                describe(owner) + " has an entry set checksum that does not agree with its entries", off);
        }
        const auto name_key = [&](const std::u16string& units, u16& sum) {
            std::u16string key = units;
            sum = 0;
            for (auto& c : key) {
                if (!upcase_.empty()) {
                    c = static_cast<char16_t>(upcase_[static_cast<u16>(c)]);
                }
                sum = exfat_sum_step(sum, static_cast<u8>(c & 0xFFU));
                sum = exfat_sum_step(sum, static_cast<u8>(static_cast<u16>(c) >> 8U));
            }
            return key;
        };
        if (names_ok) {
            u16 sum = 0;
            std::u16string key = name_key(name, sum);
            if (!upcase_.empty() && sum != hash) {
                add(FindingLevel::problem, "name-hash",
                    describe(owner) + " has the name hash " + hex(hash, 4) + "h; the name gives " + hex(sum, 4) + "h",
                    off);
                if (fixed_stream != nullptr) {
                    put_le16(fixed_stream + 4, sum);
                    changed = true;
                    fix("name-hash", "Set the name hash of " + describe(owner) + " to " + hex(sum, 4) + "h", off);
                }
            }
            if (!names.insert(key).second) {
                add(FindingLevel::problem, "name-duplicate",
                    describe(owner) + " has the same name as another entry of the folder", off);
                if (fixed_stream != nullptr && name.size() >= 2) {
                    // A new end of the name, of the same length, that the folder does not have.
                    std::u16string fresh = name;
                    for (u32 n = 1; n < 100000; ++n) {
                        const std::string tail = "~" + std::to_string(n);
                        if (tail.size() > name.size()) {
                            break;
                        }
                        fresh = name;
                        for (usize i = 0; i < tail.size(); ++i) {
                            fresh[name.size() - tail.size() + i] = static_cast<char16_t>(tail[i]);
                        }
                        key = name_key(fresh, sum);
                        if (names.count(key) == 0) {
                            break;
                        }
                    }
                    names.insert(key);
                    for (usize i = 0; i < fresh.size(); ++i) {
                        put_le16(fixed.data() + kEntryBytes * (2 + i / kNameChars) + 2 + 2 * (i % kNameChars),
                                 static_cast<u16>(fresh[i]));
                    }
                    put_le16(fixed_stream + 4, sum);
                    changed = true;
                    fix("name-duplicate", "Renamed " + describe(owner) + " to \"" + name_text(fresh) + "\"", off);
                }
            }
        }
        const u32 created = le32(set.data() + 8);
        const u32 modified = le32(set.data() + 12);
        check_dos_time(static_cast<u16>(created >> 16U), static_cast<u16>(created), owner, "creation", off);
        check_dos_time(static_cast<u16>(modified >> 16U), static_cast<u16>(modified), owner, "modification", off);
        if (valid > length) {
            add(FindingLevel::problem, "stream-sizes",
                describe(owner) + " has a valid data length of " + std::to_string(valid) +
                    ", larger than its data length of " + std::to_string(length),
                off);
            if (fixed_stream != nullptr) {
                valid = length;
                put_le64(fixed_stream + 8, valid);
                changed = true;
                fix("stream-sizes", "Set the valid data length of " + describe(owner) + " to its data length", off);
            }
        }
        if ((flags & kAllocationPossible) == 0 && (first != 0 || length != 0)) {
            add(FindingLevel::warning, "stream-no-allocation",
                describe(owner) + " has clusters, but its AllocationPossible flag is not set", off);
            if (fixed_stream != nullptr) {
                flags |= kAllocationPossible;
                fixed_stream[1] = flags;
                changed = true;
                fix("stream-no-allocation", "Set the AllocationPossible flag of " + describe(owner), off);
            }
        }
        const bool contiguous = (flags & kNoFatChain) != 0;
        const bool is_folder = (le16(set.data() + 4) & kAttrDirectory) != 0;
        if (is_folder && (length == 0 || length % cluster_bytes_ != 0 || valid != length)) {
            add(FindingLevel::warning, "folder-size",
                describe(owner) + " is a folder with a data length of " + std::to_string(length) +
                    " and a valid data length of " + std::to_string(valid) +
                    "; both must be the same whole number of clusters",
                off);
            if (fixed_stream != nullptr && in_heap(first)) {
                const u64 clusters =
                    contiguous ? std::max<u64>(1, (length + cluster_bytes_ - 1) / cluster_bytes_) : chain_length(first);
                length = clusters * cluster_bytes_;
                valid = length;
                put_le64(fixed_stream + 8, valid);
                put_le64(fixed_stream + 24, length);
                changed = true;
                fix("folder-size", "Set the sizes of the folder " + describe(owner) + " to " + std::to_string(length),
                    off);
            }
        }
        if (fixed_stream != nullptr && (changed || checksum_bad)) {
            put_le16(fixed.data() + 2, exfat_set_checksum(fixed));
            write_set(slots, set, fixed);
            if (checksum_bad) {
                fix("set-checksum", "Wrote the entry set checksum of " + describe(owner) + " again", off);
            }
        }
        if (repairing()) {
            set_ref(owner, OwnerRef{std::move(slots), first, is_folder, contiguous});
        }
        if (is_folder) {
            ++report_.stats.folders;
            if (first == 0) {
                add(FindingLevel::problem, "folder-no-cluster", describe(owner) + " is a folder with no cluster", off);
                clear_start(owner, "folder-no-cluster");
            } else if (!in_heap(first)) {
                add(FindingLevel::problem, "entry-cluster-invalid",
                    describe(owner) + " starts at cluster " + std::to_string(first) + ", which is not in the volume",
                    off);
                clear_start(owner, "entry-cluster-invalid");
            } else if ((visited_[first / 8] & (1U << (first % 8))) != 0) {
                add(FindingLevel::problem, "folder-loop",
                    describe(owner) + " points to cluster " + std::to_string(first) +
                        ", which starts a folder that the check already read",
                    off);
                if (repairing()) {
                    drop_entry(owner);
                    fix("folder-loop", "Deleted the entry " + describe(owner) + ", a second link to a folder", off);
                }
            } else {
                visited_[first / 8] |= static_cast<u8>(1U << (first % 8));
                todo.push_back(
                    Folder{first, contiguous, length, owner, child_path(folder.path, names_ok ? text : "(no name)")});
            }
        } else {
            ++report_.stats.files;
            add_stream(first, contiguous, length, owner, off);
        }
        // The other secondary entries: a benign entry with AllocationPossible has clusters (for example vendor
        // allocation entries); an unknown critical entry stops the set for the system. Their clusters get an owner
        // of their own, without an entry, so that the repair does not change the stream of the file for them.
        for (usize i = 1 + name_entries + 1; i <= count; ++i) {
            const u8* s = set.data() + kEntryBytes * i;
            if ((s[0] & 0x80U) == 0 || s[0] < 0xC0) {
                add(FindingLevel::problem, "set-invalid",
                    describe(owner) + " has a secondary entry of type " + hex(s[0], 2) + "h that is not valid", off);
                if (repairing()) {
                    drop_entry(owner);
                    fix("set-invalid",
                        "Deleted the entry set of " + describe(owner) +
                            ", which has a secondary entry that is not valid",
                        off);
                }
                break;
            }
            if (s[0] < 0xE0) {
                add(FindingLevel::warning, "entry-unknown",
                    describe(owner) + " has a critical secondary entry of type " + hex(s[0], 2) +
                        "h, which the check does not know",
                    off);
            } else if ((s[1] & kAllocationPossible) != 0) {
                const u64 extra = add_owner(child_path(folder.path, names_ok ? text : "(no name)"));
                add_stream(le32(s + 20), (s[1] & kNoFatChain) != 0, le64(s + 24), extra, off);
            }
        }
        at += set_bytes;
    }
}

/// Reads 32 bytes at each place.
std::vector<u8> ExfatChecker::read_set(std::span<const u64> slots) {
    std::vector<u8> out(slots.size() * kEntryBytes);
    for (usize i = 0; i < slots.size(); ++i) {
        (void)read(slots[i], std::span<u8>(out).subspan(i * kEntryBytes, kEntryBytes));
    }
    return out;
}

/// Writes each record whose bytes changed.
void ExfatChecker::write_set(std::span<const u64> slots, std::span<const u8> before, std::span<const u8> after) {
    for (usize i = 0; i < slots.size(); ++i) {
        const auto b = before.subspan(i * kEntryBytes, kEntryBytes);
        const auto a = after.subspan(i * kEntryBytes, kEntryBytes);
        if (!std::equal(a.begin(), a.end(), b.begin())) {
            (void)patch(slots[i], a);
        }
    }
}

/// Clears bit 7 of the type of each record.
void ExfatChecker::drop_records(std::span<const u64> slots) {
    for (const u64 at : slots) {
        std::array<u8, 1> type{};
        if (read(at, type).ok()) {
            type[0] = static_cast<u8>(type[0] & 0x7FU);
            (void)patch(at, type);
        }
    }
}

/// Reads the set (with the changes of the pass), changes its stream and writes it with a new checksum.
void ExfatChecker::set_entry(u64 owner, u32 first, u64 size) {
    const OwnerRef* ref = ref_of(owner);
    if (ref == nullptr || ref->slots.size() < 2) {
        return;
    }
    const std::vector<u64> slots = ref->slots;
    const bool folder = ref->folder;
    const auto before = read_set(slots);
    auto after = before;
    u8* stream = after.data() + kEntryBytes;
    const u64 valid = le64(stream + 8);
    put_le32(stream + 20, first);
    put_le64(stream + 24, first == 0 ? 0 : size);
    put_le64(stream + 8, first == 0 ? 0 : folder ? size : std::min(valid, size));
    if (first == 0) {
        stream[1] = static_cast<u8>(stream[1] & ~kNoFatChain);
    }
    put_le16(after.data() + 2, exfat_set_checksum(after));
    write_set(slots, before, after);
    set_ref(owner, OwnerRef{slots, first, folder, first != 0 && (stream[1] & kNoFatChain) != 0});
}

/// Deletes all the records of the set.
void ExfatChecker::drop_entry(u64 owner) {
    if (const OwnerRef* ref = ref_of(owner); ref != nullptr) {
        const std::vector<u64> slots = ref->slots;
        drop_records(slots);
    }
}

/// Clears the bits of the range (cluster c is bit c - 2).
void ExfatChecker::on_lost(u64 first, u64 count) {
    for (u64 c = std::max<u64>(first, 2); c < first + count; ++c) {
        bitmap_fixed_[static_cast<usize>((c - 2) / 8)] &= static_cast<u8>(~(1U << ((c - 2) % 8)));
    }
    fix("bitmap-lost",
        "Freed " + std::to_string(count) + " clusters from cluster " + std::to_string(first) + " that no file uses",
        cluster_offset(first));
}

/// Sets the bits of the range.
void ExfatChecker::on_free_in_use(u64 first, u64 count) {
    for (u64 c = std::max<u64>(first, 2); c < first + count; ++c) {
        bitmap_fixed_[static_cast<usize>((c - 2) / 8)] |= static_cast<u8>(1U << ((c - 2) % 8));
    }
    fix("bitmap-free-in-use",
        "Marked " + std::to_string(count) + " clusters from cluster " + std::to_string(first) +
            " as used in the allocation bitmap",
        cluster_offset(first));
}

/// Writes, in each cluster of the bitmap, the bytes from the first to the last one that changed.
void ExfatChecker::write_bitmap() {
    const usize per = static_cast<usize>(cluster_bytes_);
    for (usize k = 0; k < bitmap_chain_.size() && k * per < bitmap_fixed_.size(); ++k) {
        const usize from = k * per;
        const usize to = std::min(bitmap_fixed_.size(), from + per);
        usize lo = to;
        usize hi = from;
        for (usize i = from; i < to; ++i) {
            if (bitmap_fixed_[i] != bitmap_[i]) {
                lo = std::min(lo, i);
                hi = i + 1;
            }
        }
        if (lo < hi) {
            (void)patch(cluster_offset(bitmap_chain_[k]) + (lo - from),
                        std::span<const u8>(bitmap_fixed_).subspan(lo, hi - lo));
        }
    }
}

/// Makes the exFAT checker behind the base class.
std::unique_ptr<VolumeChecker> make_exfat_checker(BlockSource& source, const CheckOptions& options) {
    return std::make_unique<ExfatChecker>(source, options);
}

}  // namespace detail

/// Runs the exFAT checker.
Result<ConsistencyReport> check_exfat(BlockSource& volume, const CheckOptions& options) {
    detail::ExfatChecker checker(volume, options);
    return checker.run();
}

}  // namespace dc::fs
