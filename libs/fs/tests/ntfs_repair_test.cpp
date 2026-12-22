// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ntfs_blocks.hpp"
#include "ntfs_build.hpp"
#include "ntfs_checker.hpp"
#include "ntfs_records.hpp"
#include "ntfs_volume.hpp"

#include <deckcast/fs/ntfs_reader.hpp>

#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>

namespace dc::fs {
namespace {

using namespace ntfs_volume;
using namespace detail::ntfs_check;
using detail::le16;
using detail::le32;
using detail::le64;
using detail::NtfsMft;
using detail::put_le16;
using detail::put_le32;
using detail::put_le64;
namespace build = ntfs_detail;

using Bytes = std::vector<u8>;
using Edit = std::function<void(std::span<u8>)>;

/// A change of the bytes of a volume.
using Change = std::function<void(Bytes&)>;

constexpr u64 kRecord = 1024;

/// One kind of damage: the code that the check gives, and a function that damages the bytes.
struct Damage {
    std::string code;    ///< The finding code.
    Change apply;        ///< Damages the bytes.
    std::string lost{};  ///< A file that the repair cannot give back or moves, "all", or empty.
};

/// Changes the bytes of an MFT record after its fixups; the first records change in $MFTMirr too.
void edit(Bytes& b, u64 n, const Edit& change) {
    const auto p = places_of(b);
    const std::span<u8> r(b.data() + p.mft + n * kRecord, kRecord);
    ASSERT_TRUE(detail::apply_ntfs_fixups(r, "FILE").ok());
    change(r);
    detail::protect_ntfs_block(r, 0x30, 7);
    if (n < kMirrorRecords) {
        std::copy(r.begin(), r.end(), b.begin() + static_cast<std::ptrdiff_t>(p.mirror + n * kRecord));
    }
}

/// Gives the byte offset of an MFT record.
usize at_record(const Bytes& b, u64 n) {
    return static_cast<usize>(places_of(b).mft + n * kRecord);
}

/// Gives the first record that has a $FILE_NAME with a name.
u64 record(const Bytes& b, const std::string& name) {
    const std::u16string wanted(name.begin(), name.end());
    for (u64 n = 0; std::memcmp(b.data() + at_record(b, n), "FILE", 4) == 0; ++n) {
        const std::span<const u8> r(b.data() + at_record(b, n), kRecord);
        for (usize at = le16(r.data() + 0x14); at + 24 < le32(r.data() + 0x18) && le32(r.data() + at + 4) >= 24;
             at += le32(r.data() + at + 4)) {
            const usize v = at + le16(r.data() + at + 20);
            if (le32(r.data() + at) == kAttrFileName && r[v + 0x40] == wanted.size() &&
                detail::ntfs_units_of(r.data() + v + 0x42, wanted.size()) == wanted) {
                return n;
            }
        }
    }
    ADD_FAILURE() << "no record has the name " << name;
    return 0;
}

/// Gives a damage of the record of a file.
Change in(std::string name, Edit change) {
    return [name = std::move(name), change = std::move(change)](Bytes& b) { edit(b, record(b, name), change); };
}

/// Gives a damage of the record of a system file.
Change in(u64 n, Edit change) {
    return [n, change = std::move(change)](Bytes& b) { edit(b, n, change); };
}

/// Gives a damage of an attribute: the function gets the bytes from the start of the attribute.
Edit of(u32 type, std::u16string name, Edit change) {
    return [type, name = std::move(name), change = std::move(change)](std::span<u8> r) {
        const usize at = NtfsMft::find(r, type, name);
        ASSERT_NE(at, 0U);
        change(r.subspan(at));
    };
}

/// Gives a damage of the value of a resident attribute.
Edit value_of(u32 type, std::u16string name, Edit change) {
    return of(type, std::move(name), [change = std::move(change)](std::span<u8> a) {
        change(a.subspan(le16(a.data() + 20), le32(a.data() + 16)));
    });
}

/// Removes an attribute.
Edit without(u32 type, std::u16string name = {}) {
    return [type, name = std::move(name)](std::span<u8> r) {
        const usize at = NtfsMft::find(r, type, name);
        ASSERT_NE(at, 0U);
        NtfsMft::remove_attribute(r, at);
    };
}

/// Adds a resident attribute.
Edit with(u32 type, std::u16string name, Bytes value) {
    return [type, name = std::move(name), value = std::move(value)](std::span<u8> r) {
        ASSERT_TRUE(NtfsMft::insert_attribute(r, build::resident_attribute(type, name, value, type == 0x30, 0)).ok());
    };
}

/// Gives the runs of a non-resident attribute of a record.
std::vector<NtfsRun> runs_of(const Bytes& b, u64 n, u32 type, std::u16string_view name) {
    Bytes r(b.begin() + static_cast<std::ptrdiff_t>(at_record(b, n)),
            b.begin() + static_cast<std::ptrdiff_t>(at_record(b, n + 1)));
    EXPECT_TRUE(detail::apply_ntfs_fixups(r, "FILE").ok());
    const usize at = NtfsMft::find(r, type, name);
    EXPECT_NE(at, 0U);
    const usize list = le16(r.data() + at + 0x20);
    const auto p = places_of(b);
    return detail::decode_ntfs_runs(std::span<const u8>(r).subspan(at + list, le32(r.data() + at + 4) - list), 0,
                                    p.volume_bytes / p.cluster_bytes, static_cast<u32>(p.cluster_bytes))
        .value();
}

/// Gives the file reference of the last entry of the attribute list of a record.
u64 last_listed(const Bytes& b, u64 n) {
    u64 reference = 0;
    auto copy = b;
    edit(copy, n,
         value_of(kAttrAttributeList, {}, [&](std::span<u8> v) { reference = le64(v.data() + v.size() - 16); }));
    return reference & kRecordMask;
}

/// Gives the byte offset of the data of a non-resident attribute.
usize data_of(const Bytes& b, u64 n, u32 type = kAttrData, std::u16string_view name = {}) {
    return static_cast<usize>(runs_of(b, n, type, name).front().lcn * places_of(b).cluster_bytes);
}

/// Gives a damage of an INDX block of the folder "Many", after its fixups.
Change in_block(u64 block, Edit change) {
    return [block, change = std::move(change)](Bytes& b) {
        const std::span<u8> r(
            b.data() + data_of(b, record(b, "Many"), kAttrIndexAllocation, u"$I30") + block * build::kIndexBlock,
            build::kIndexBlock);
        ASSERT_TRUE(detail::apply_ntfs_fixups(r, "INDX").ok());
        change(r);
        detail::protect_ntfs_block(r, 0x28, 9);
    };
}

/// Gives the bytes of a file of the volume, or nothing.
Bytes content(const Bytes& b, std::string_view path) {
    MemorySource source(b, 512);
    auto volume = open_ntfs(source);
    if (!volume.ok()) {
        return {};
    }
    auto entry = volume.value().find(path);
    if (!entry.ok()) {
        return {};
    }
    Bytes out(static_cast<usize>(entry.value().size));
    auto n = volume.value().read(entry.value(), 0, out);
    return n.ok() ? out : Bytes{};
}

/// Repairs the bytes in place and gives the report.
RepairReport repaired(Bytes& b, bool dry_run = false) {
    MemoryDrive drive(b.size());
    std::copy(b.begin(), b.end(), drive.bytes().begin());
    RepairOptions options;
    options.dry_run = dry_run;
    auto report = repair_volume(drive, 0, drive.size(), options);
    EXPECT_TRUE(report.ok()) << report.error().message;
    b = drive.bytes();
    return report.ok() ? std::move(report).value() : RepairReport{};
}

/// Gives the value of an environment variable, or the standard value if it is not set.
std::string setting(const char* name, std::string standard = {}) {
#if defined(_MSC_VER)
    char* text = nullptr;
    usize size = 0;
    if (_dupenv_s(&text, &size, name) == 0 && text != nullptr) {
        standard = text;
        std::free(text);
    }
#else
    if (const char* text = std::getenv(name); text != nullptr) {  // NOLINT(concurrency-mt-unsafe)
        standard = text;
    }
#endif
    return standard;
}

/// Writes a volume to the folder of DC_NTFS_REPAIR_DIR, for a check with other programs.
void save(const Bytes& b, const std::string& name) {
    if (const std::string folder = setting("DC_NTFS_REPAIR_DIR"); !folder.empty()) {
        std::ofstream out(folder + "/" + name + ".img", std::ios::binary);
        out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    }
}

/// The files that each repair must keep: the damage of the tests is in other files, except the lost file.
constexpr std::string_view kKept[] = {"readme.txt", "Data/big.bin", "Data/second.bin", "Many/file number 2.dat",
                                      "Many/file number 200.dat"};

/// Damages the good volume in each way: the check gives the code, a dry run writes nothing, and the repair gives a
/// volume without a problem or a warning that a second repair does not change and that keeps the data of the files.
void expect_repairs(const Bytes& good, const std::vector<Damage>& damages) {
    int number = 0;
    for (const auto& damage : damages) {
        SCOPED_TRACE(damage.code + " (" + std::to_string(number) + ")");
        auto b = good;
        damage.apply(b);
        ASSERT_NE(b, good);
        const auto found = check(b);
        EXPECT_GT(count_of(found, damage.code), 0U) << codes_of(found);
        auto dry = b;
        const auto planned = repaired(dry, true);
        EXPECT_TRUE(dry == b) << "a dry run wrote";
        EXPECT_FALSE(planned.actions.empty()) << codes_of(planned.before);
        const auto report = repaired(b);
        const auto after = check(b);
        EXPECT_TRUE(report.repaired()) << repair_report_text(report);
        EXPECT_TRUE(after.clean() && after.count(FindingLevel::warning) == 0) << repair_report_text(report);
        EXPECT_LE(report.passes, 6U) << repair_report_text(report);
        const auto again = repaired(b);
        EXPECT_TRUE(again.actions.empty()) << repair_report_text(report) << "\nagain:\n" << repair_report_text(again);
        for (const auto path : kKept) {
            if (path != damage.lost && damage.lost != "all") {
                EXPECT_TRUE(content(b, path) == content(good, path)) << path << "\n" << repair_report_text(report);
            }
        }
        save(b, std::to_string(number) + "-" + damage.code);
        ++number;
    }
}

/// The damage of the records and the attributes of a file.
std::vector<Damage> record_damage() {
    const std::string name = "file number 2.dat";
    const std::string big = "second.bin";
    const auto raw = [name](usize at, u8 mask) {
        return [=](Bytes& b) { b[at_record(b, record(b, name)) + at] ^= mask; };
    };
    const auto data = [](Edit change) { return of(kAttrData, {}, std::move(change)); };
    return {
        {"record-torn", raw(510, 0xFF)},
        {"record-signature", raw(1, 0x20)},
        {"record-baad", [name](Bytes& b) { std::memcpy(b.data() + at_record(b, record(b, name)), "BAAD", 4); }},
        {"record-usa", raw(6, 0x04)},
        {"record-number", in(name, [](std::span<u8> r) { r[0x2C] ^= 1; })},
        {"record-allocated-size", in(name, [](std::span<u8> r) { r[0x1D] ^= 8; })},
        {"record-attribute-offset", in(name, [](std::span<u8> r) { r[0x14] ^= 1; })},
        {"record-used-size", in(name, [](std::span<u8> r) { r[0x1B] = 9; })},
        {"record-sequence-zero", in(name, [](std::span<u8> r) { put_le16(r.data() + 0x10, 0); })},
        {"attribute-length", in(name, of(kAttrFileName, {}, [](std::span<u8> a) { a[4] = 7; }))},
        {"attribute-length", in(name, data([](std::span<u8> a) { put_le32(a.data() + 4, 0xFFFFFF00); }))},
        {"attribute-type", in(name, of(kAttrFileName, {}, [](std::span<u8> a) { a[0] = 0x35; }))},
        {"attribute-order", in(name,
                               [](std::span<u8> r) {
                                   // The $DATA with an empty name goes before the $FILE_NAME.
                                   const usize at = NtfsMft::find(r, kAttrFileName, {});
                                   Bytes a(r.begin() + static_cast<std::ptrdiff_t>(at),
                                           r.begin() + static_cast<std::ptrdiff_t>(at + le32(r.data() + at + 4)));
                                   NtfsMft::remove_attribute(r, at);
                                   const usize used = le32(r.data() + 0x18);
                                   std::copy(a.begin(), a.end(), r.begin() + static_cast<std::ptrdiff_t>(used - 8));
                                   put_le32(r.data() + used - 8 + a.size(), kAttrEnd);
                                   put_le32(r.data() + 0x18, static_cast<u32>(used + a.size()));
                               })},
        {"attribute-name", in(name, of(kAttrFileName, {}, [](std::span<u8> a) { a[9] = 5; }))},
        {"attribute-name", in(name, with(kAttrIndexRoot, {}, Bytes(32)))},
        {"attribute-name", in(big, data([](std::span<u8> a) { a[9] = 5; }))},
        {"attribute-name", in(name,
                              [](std::span<u8> r) {
                                  with(kAttrData, u"stream", Bytes(8))(r);
                                  of(kAttrData, u"stream", [](std::span<u8> a) { a[9] = 200; })(r);
                              })},
        {"attribute-duplicate", in(name, with(kAttrData, {}, Bytes(8)))},
        {"attribute-value", in(name, data([](std::span<u8> a) { put_le32(a.data() + 16, 5000); })),
         "Many/file number 2.dat"},
        {"attribute-alignment", in(name, data([](std::span<u8> a) {
                                       const usize n = le32(a.data() + 16);
                                       std::memmove(a.data() + 0x1C, a.data() + 0x18, n);
                                       a[20] = 0x1C;
                                   }))},
        {"attribute-end", in(name,
                             [](std::span<u8> r) {
                                 const usize used = le32(r.data() + 0x18);
                                 put_le32(r.data() + 0x18, static_cast<u32>(used - 8));
                             })},
        {"runs-invalid", in(big, data([](std::span<u8> a) { a[le16(a.data() + 32)] = 0xFF; })), "Data/second.bin"},
        {"runs-vcn", in(big, data([](std::span<u8> a) { a[24] ^= 0x40; }))},
        {"runs-vcn", in(big, data([](std::span<u8> a) { a[24] = 3; }))},
        {"attribute-sizes", in(big, data([](std::span<u8> a) { put_le64(a.data() + 48, u64{1} << 40U); })),
         "Data/second.bin"},
        {"attribute-initialized", in(big, data([](std::span<u8> a) { a[59] = 1; }))},
        {"attribute-allocated", in(big, data([](std::span<u8> a) { a[42] ^= 1; }))},
        {"standard-information",
         in(name, of(kAttrStandardInformation, {}, [](std::span<u8> a) { put_le32(a.data() + 16, 20); }))},
        {"standard-information-missing", in(name, without(kAttrStandardInformation))},
        {"file-name-invalid", in(name, value_of(kAttrFileName, {}, [](std::span<u8> v) { v[0x40] = 200; }))},
        {"file-name-character", in(name, value_of(kAttrFileName, {}, [](std::span<u8> v) { v[0x44] = '/'; })),
         "Many/file number 2.dat"},
        {"file-name-namespace", in(name, value_of(kAttrFileName, {}, [](std::span<u8> v) { v[0x41] = 9; }))},
        {"data-missing", in(name, without(kAttrData)), "Many/file number 2.dat"},
        {"si-flags", in(name, value_of(kAttrStandardInformation, {}, [](std::span<u8> v) { v[0x21] |= 0x40; }))},
        {"folder-flag", in("Empty", of(kAttrIndexRoot, u"$I30", [](std::span<u8> a) { a[27] = 0xDF; }))},
        {"attribute-order", in(name,
                               [](std::span<u8> r) {
                                   with(kAttrData, u"a", {1, 2})(r);
                                   with(kAttrData, u"C", {3})(r);
                                   with(kAttrData, u"B", {4})(r);
                               })},
        {"si-flags", in(name, value_of(kAttrStandardInformation, {}, [](std::span<u8> v) { v[0x21] |= 0x08; }))},
        {"reparse-flag", in(name, value_of(kAttrStandardInformation, {}, [](std::span<u8> v) { v[0x21] |= 0x04; }))},
        {"reparse-invalid", in(name, with(kAttrReparsePoint, {}, Bytes(4)))},
        {"data-flags", in(big, data([](std::span<u8> a) { put_le16(a.data() + 12, 0x4001); }))},
        {"data-flags", in(name, data([](std::span<u8> a) { put_le16(a.data() + 12, 0x4000); }))},
        {"ea-chain", in(name, with(kAttrEaInformation, {}, Bytes(8)))},
        {"object-id-invalid", in(name, with(kAttrObjectId, {}, Bytes(8)))},
        {"attribute-list-invalid", in(name, with(kAttrAttributeList, {}, Bytes(8)))},
        {"security-id-dangling",
         in(name, value_of(kAttrStandardInformation, {}, [](std::span<u8> v) { v[0x35] = 9; }))},
        {"usn-journal",
         [](Bytes& b) {
             // $Quota becomes a $UsnJrnl without the stream $J, in its record and in the folder $Extend.
             const auto value = build::file_name(build::reference(kRecordExtend, 11), 0, 0, 0, 0, u"$UsnJrnl", 3);
             const u64 n = record(b, "$Quota");
             edit(b, n, [&](std::span<u8> r) {
                 without(kAttrFileName)(r);
                 with(kAttrFileName, {}, value)(r);
             });
             edit(b, kRecordExtend, [&](std::span<u8> r) {
                 build::IndexNode node;
                 node.entries.push_back(build::name_entry(build::reference(n, 1), value));
                 without(kAttrIndexRoot, u"$I30")(r);
                 with(kAttrIndexRoot, u"$I30", build::index_root(kAttrFileName, 1, node, false, 1, 4096))(r);
             });
         }},
    };
}

/// The damage of the names, the folders and their indexes.
std::vector<Damage> folder_damage() {
    const std::string file = "file number 123.dat";
    const auto names = [](Edit change) { return value_of(kAttrFileName, {}, std::move(change)); };
    return {
        {"file-name-namespace", in(file, names([](std::span<u8> v) { v[0x41] = 9; }))},
        {"link-count", in(file, [](std::span<u8> r) { r[0x12] = 9; })},
        {"parent-sequence", in(file, names([](std::span<u8> v) { v[6] ^= 5; }))},
        {"orphan-parent", in(file, names([](std::span<u8> v) { put_le32(v.data(), 0xFFFFF); }))},
        {"orphan-parent", [](Bytes& b) { std::memset(b.data() + at_record(b, record(b, "Many")), 0, kRecord); }},
        {"orphan-parent",
         [](Bytes& b) {
             // The entry of the folder is damaged too: its files go to found.000.
             const u64 many = record(b, "Many");
             edit(b, kRecordRoot, [](std::span<u8> r) {
                 const usize at = NtfsMft::find(r, kAttrIndexRoot, u"$I30");
                 r[at + le16(r.data() + at + 20) + 4] = 9;
             });
             for (usize at = find_utf16(b, "Many"); at != std::string::npos; at = find_utf16(b, "Many", at + 2)) {
                 put_le16(b.data() + at - 0x42 - 10, 7);
             }
             std::memset(b.data() + at_record(b, many), 0, kRecord);
         },
         "all"},
        {"index-entry-stale", in(file, without(kAttrFileName))},
        {"record-no-name", in(file,
                              [](std::span<u8> r) {
                                  without(kAttrFileName)(r);
                                  without(kAttrFileName)(r);
                              })},
        {"record-no-name",
         [file](Bytes& b) {
             // No folder has the file any more: the names in the index are of another record.
             const u64 n = record(b, file);
             edit(b, n, [](std::span<u8> r) {
                 without(kAttrFileName)(r);
                 without(kAttrFileName)(r);
                 put_le16(r.data() + 0x10, 9);
             });
         }},
        {"record-no-name",
         [](Bytes& b) {
             edit(b, record(b, "file number 0.dat"), [](std::span<u8> r) {
                 without(kAttrFileName)(r);
                 without(kAttrFileName)(r);
                 put_le16(r.data() + 0x10, 9);
             });
         }},
        {"folder-flag", in("Many", [](std::span<u8> r) { r[0x16] ^= 2; })},
        {"folder-flag", in(file, [](std::span<u8> r) { r[0x16] ^= 2; })},
        {"folder-flag", in("Many", without(kAttrIndexRoot, u"$I30"))},
        {"folder-has-data", in("Empty", with(kAttrData, {}, Bytes(8)))},
        {"file-name-directory-flag", in(file, names([](std::span<u8> v) { v[0x3B] ^= 0x10; }))},
        {"file-name-directory-flag", in("Many", names([](std::span<u8> v) { v[0x3B] ^= 0x10; }))},
        {"index-root", in("Many", value_of(kAttrIndexRoot, u"$I30", [](std::span<u8> v) { v[4] = 9; }))},
        {"index-root", in(kRecordRoot, value_of(kAttrIndexRoot, u"$I30", [](std::span<u8> v) { v[16] = 0xF0; }))},
        {"index-node-size", in("Many", value_of(kAttrIndexRoot, u"$I30", [](std::span<u8> v) { v[0x1B] = 9; }))},
        {"index-bitmap-lost", in("Many", value_of(kAttrBitmap, u"$I30", [](std::span<u8> v) { v[7] = 1; }))},
        {"index-node-size", in_block(3, [](std::span<u8> r) { r[0x21] ^= 1; })},
        {"index-block-size", in("Many", value_of(kAttrIndexRoot, u"$I30", [](std::span<u8> v) { v[12] = 7; }))},
        {"index-node", in("Many", value_of(kAttrIndexRoot, u"$I30", [](std::span<u8> v) { v[0x28] = 3; }))},
        {"index-subnode", in("Many", value_of(kAttrIndexRoot, u"$I30", [](std::span<u8> v) { v[v.size() - 7] = 9; }))},
        {"index-loop",
         [](Bytes& b) {
             // In the block above the leaves, the end entry gets the sub-node of the first entry.
             const u64 many = record(b, "Many");
             const usize blocks = data_of(b, many, kAttrIndexAllocation, u"$I30");
             u64 n = 0;
             while ((b[blocks + static_cast<usize>(n) * build::kIndexBlock + 0x24] & 1U) == 0) {
                 ++n;
             }
             in_block(n, [](std::span<u8> r) {
                 const usize first = 0x18 + le32(r.data() + 0x18);
                 const usize end = 0x18 + le32(r.data() + 0x1C);
                 std::copy_n(r.begin() + static_cast<std::ptrdiff_t>(first + le16(r.data() + first + 8) - 8), 8,
                             r.begin() + static_cast<std::ptrdiff_t>(end - 8));
             })(b);
         }},
        {"index-block-torn",
         [](Bytes& b) { b[data_of(b, record(b, "Many"), kAttrIndexAllocation, u"$I30") + 511] ^= 0x55; }},
        {"index-block-signature",
         [](Bytes& b) { b[data_of(b, record(b, "Many"), kAttrIndexAllocation, u"$I30")] ^= 0x55; }},
        {"index-block-vcn", in_block(1, [](std::span<u8> r) { r[0x10] ^= 0x55; })},
        {"index-order", in_block(1,
                                 [](std::span<u8> r) {
                                     const usize first = 0x18 + le32(r.data() + 0x18);
                                     r[first + 16 + 0x42] = 'z';
                                 })},
        {"index-entry-dangling", in_block(1, [](std::span<u8> r) { r[0x18 + le32(r.data() + 0x18) + 2] ^= 0x20; })},
        {"index-key-parent", in_block(1, [](std::span<u8> r) { r[0x18 + le32(r.data() + 0x18) + 16] ^= 0x01; })},
        {"index-node-flag", in_block(1, [](std::span<u8> r) { r[0x24] ^= 1; })},
        {"index-bitmap-free-in-use", in("Many", value_of(kAttrBitmap, u"$I30", [](std::span<u8> v) { v[0] = 0; }))},
        {"index-bitmap-missing", in("Many", without(kAttrBitmap, u"$I30"))},
        {"index-duplicate-name",
         [](Bytes& b) {
             // The two files change in their records; the repair of the index then finds two files with one name.
             for (usize at = find_utf16(b, "file number 124.dat"); at != std::string::npos;
                  at = find_utf16(b, "file number 124.dat", at + 2)) {
                 put_le16(b.data() + at + 28, u'3');
             }
         }},
        {"unreachable",
         [](Bytes& b) {
             // "Data" and "Many" become the parent of each other.
             const u64 data = record(b, "Data");
             const u64 many = record(b, "Many");
             const auto parent = [](u64 n) {
                 return value_of(kAttrFileName, {},
                                 [n](std::span<u8> v) { put_le64(v.data(), build::reference(n, 1)); });
             };
             edit(b, data, parent(many));
             edit(b, many, parent(data));
             // The indexes agree with the names: only the loop is the damage.
             for (const auto& [folder, child, name] :
                  {std::tuple{data, many, u"Many"}, std::tuple{many, data, u"Data"}}) {
                 edit(b, folder, [&](std::span<u8> r) {
                     for (const u32 type : {kAttrIndexRoot, kAttrIndexAllocation, kAttrBitmap}) {
                         if (const usize at = NtfsMft::find(r, type, u"$I30"); at != 0) {
                             NtfsMft::remove_attribute(r, at);
                         }
                     }
                     const auto value = build::file_name(build::reference(folder, 1), 0, 0, 0, kFileDirectory, name, 3);
                     build::IndexNode node;
                     node.entries.push_back(build::name_entry(build::reference(child, 1), value));
                     with(kAttrIndexRoot, u"$I30", build::index_root(0x30, 1, node, false, 1, 4096))(r);
                 });
             }
         },
         "all"},
    };
}

/// The damage of the system files.
std::vector<Damage> system_damage() {
    std::vector<Damage> out{
        {"boot-backup-differs", [](Bytes& b) { b[static_cast<usize>(places_of(b).volume_bytes) + 0x48] ^= 0xFF; }},
        {"boot-mirror-place", [](Bytes& b) { b[0x38] ^= 0x07; }},
        {"boot-mft-place", [](Bytes& b) { b[0x30] ^= 0x07; }},
        {"mirror-differs", [](Bytes& b) { b[static_cast<usize>(places_of(b).mirror + 3 * kRecord) + 300] ^= 1; }},
        {"mirror-record", [](Bytes& b) { b[static_cast<usize>(places_of(b).mirror + kRecord)] ^= 1; }},
        {"mirror-size", in(kRecordMirror, of(kAttrData, {}, [](std::span<u8> a) { put_le64(a.data() + 48, 1024); }))},
        {"mirror-missing", in(kRecordMirror, without(kAttrData))},
        {"mft-bitmap-missing", in(kRecordMft, without(kAttrBitmap))},
        {"mft-bitmap-size", in(kRecordMft, of(kAttrBitmap, {}, [](std::span<u8> a) { put_le64(a.data() + 48, 8); }))},
        {"mft-bitmap-free-in-use", [](Bytes& b) { b[data_of(b, kRecordMft, kAttrBitmap) + 5] = 0; }},
        {"mft-bitmap-lost", [](Bytes& b) { b[data_of(b, kRecordMft, kAttrBitmap) + 54] |= 0x80; }},
        {"mft-size-allocation",
         in(kRecordMft, of(kAttrData, {}, [](std::span<u8> a) { put_le64(a.data() + 48, u64{64} << 20U); }))},
        {"mft-size-hides-records", in(kRecordMft, of(kAttrData, {},
                                                     [](std::span<u8> a) {
                                                         put_le64(a.data() + 48, 300 * kRecord);
                                                         put_le64(a.data() + 56, 300 * kRecord);
                                                     }))},
        {"bitmap-free-in-use", [](Bytes& b) { b[data_of(b, kRecordBitmap)] = 0; }},
        {"bitmap-lost", [](Bytes& b) { b[data_of(b, kRecordBitmap) + 1000] |= 0x80; }},
        {"bitmap-size", in(kRecordBitmap, without(kAttrData))},
        {"compression-unit", in(kRecordBitmap, of(kAttrData, {}, [](std::span<u8> a) { a[34] = 4; }))},
        {"attribute-initialized", in(kRecordMft, of(kAttrData, {}, [](std::span<u8> a) { a[57] ^= 0x40; }))},
        {"attribute-initialized",
         in(kRecordBitmap, of(kAttrData, {}, [](std::span<u8> a) { put_le64(a.data() + 56, 8); }))},
        {"bitmap-tail",
         in(kRecordBitmap, of(kAttrData, {}, [](std::span<u8> a) { put_le64(a.data() + 48, le64(a.data() + 40)); }))},
        {"attrdef-invalid", [](Bytes& b) { b[data_of(b, kRecordAttrDef) + 0x80 + 160] = 1; }},
        {"upcase-invalid", [](Bytes& b) { b[data_of(b, kRecordUpcase) + 2 * 'q'] ^= 1; }},
        {"upcase-size", in(kRecordUpcase, without(kAttrData))},
        {"volume-information", in(kRecordVolume, without(kAttrVolumeInformation))},
        {"boot-file", in(kRecordBoot, without(kAttrData))},
        {"badclus-missing", in(kRecordBadClus, without(kAttrData, u"$Bad"))},
        {"log-missing", in(kRecordLog, without(kAttrData))},
        {"log-not-clean", [](Bytes& b) { b[data_of(b, kRecordLog) + 5] ^= 0x55; }},
        {"volume-dirty", in(kRecordVolume, value_of(kAttrVolumeInformation, {}, [](std::span<u8> v) { v[10] |= 1; }))},
        {"system-name", in(kRecordAttrDef, value_of(kAttrFileName, {}, [](std::span<u8> v) { v[0x44] ^= 1; }))},
        {"secure-sds-hash", [](Bytes& b) { b[data_of(b, kRecordSecure, kAttrData, u"$SDS") + 30] ^= 1; }},
        {"secure-sds-mirror", [](Bytes& b) { b[data_of(b, kRecordSecure, kAttrData, u"$SDS") + kSdsBlock + 30] ^= 1; }},
        {"secure-sds-mirror",
         in(kRecordSecure, of(kAttrData, u"$SDS", [](std::span<u8> a) { put_le32(a.data() + 56, 0x40007); }))},
        {"secure-sds-missing", in(kRecordSecure, without(kAttrData, u"$SDS"))},
        {"secure-sds-hash",
         [](Bytes& b) {
             const usize at = data_of(b, kRecordSecure, kAttrData, u"$SDS");
             b[at + 30] ^= 1;
             b[at + kSdsBlock + 30] ^= 1;
         }},
        {"secure-sii",
         in(kRecordSecure, value_of(kAttrIndexRoot, u"$SII", [](std::span<u8> v) { v[0x20 + 0x10] ^= 1; }))},
        {"secure-sdh",
         in(kRecordSecure, value_of(kAttrIndexRoot, u"$SDH", [](std::span<u8> v) { v[0x20 + 0x10] ^= 1; }))},
        {"index-root", in(kRecordSecure, without(kAttrIndexRoot, u"$SDH"))},
    };
    for (const u64 n : {kRecordMft, kRecordMirror, kRecordLog, kRecordVolume}) {
        out.push_back(
            {"mft-record-damaged", [n](Bytes& b) { std::memset(b.data() + at_record(b, n) + 40, 0x5A, 200); }});
        out.push_back({"mft-record-damaged", [n](Bytes& b) { std::memset(b.data() + at_record(b, n), 0, kRecord); }});
    }
    for (const u64 n : {kRecordAttrDef, kRecordRoot, kRecordBitmap, kRecordBoot, kRecordBadClus, kRecordSecure,
                        kRecordUpcase, kRecordExtend}) {
        out.push_back({"system-record", [n](Bytes& b) { std::memset(b.data() + at_record(b, n), 0, kRecord); }});
    }
    for (const u64 n : {kRecordMirror, kRecordLog, kRecordVolume}) {
        out.push_back({"system-record", [n](Bytes& b) {
                           std::memset(b.data() + at_record(b, n), 0, kRecord);
                           std::memset(b.data() + places_of(b).mirror + n * kRecord, 0, kRecord);
                       }});
    }
    return out;
}

/// Gives the first data run of a file the clusters of another attribute.
Change share(std::string file, u64 owner, u32 type = kAttrData, std::u16string name = {}) {
    return [=](Bytes& b) {
        const u64 n = record(b, file);
        auto runs = runs_of(b, n, kAttrData, {});
        const u64 lcn = runs_of(b, owner, type, name).front().lcn;
        const u64 split = std::min<u64>(2, runs.front().length);
        std::vector<NtfsRun> changed{{0, lcn, split, false}};
        if (split < runs.front().length) {
            changed.push_back({split, runs.front().lcn + split, runs.front().length - split, false});
        }
        edit(b, n, [&](std::span<u8> r) {
            ASSERT_TRUE(NtfsMft::replace_runs(r, NtfsMft::find(r, kAttrData, {}), changed).ok());
        });
    };
}

/// The volume with a file that has its $DATA in an extension record, a file with a reparse point and an object ID, and
/// a file with extended attributes.
Bytes rich_volume() {
    auto b = written_volume();
    const u64 n = record(b, "file number 300.dat");
    // The last record of $MFT is free: it becomes the extension record of "second.bin".
    const auto report = check(b);
    const u64 last = report.stats.records - 1;
    const u64 owner = record(b, "second.bin");
    Bytes data;
    edit(b, owner, [&](std::span<u8> r) {
        const usize at = NtfsMft::find(r, kAttrData, {});
        data.assign(r.begin() + static_cast<std::ptrdiff_t>(at),
                    r.begin() + static_cast<std::ptrdiff_t>(at + le32(r.data() + at + 4)));
        NtfsMft::remove_attribute(r, at);
    });
    build::Record fresh(kRecord, last, build::kInUse);
    auto bytes = fresh.finish();
    std::copy(bytes.begin(), bytes.end(), b.begin() + static_cast<std::ptrdiff_t>(at_record(b, last)));
    edit(b, last, [&](std::span<u8> r) {
        put_le64(r.data() + 0x20, build::reference(owner, 1));
        put_le16(r.data() + 0x12, 0);
        ASSERT_TRUE(NtfsMft::insert_attribute(r, data).ok());
    });
    Bytes reparse(12);
    put_le32(reparse.data(), 0x80000017);
    put_le16(reparse.data() + 4, 4);
    edit(b, n, with(kAttrReparsePoint, {}, reparse));
    edit(b, n, with(kAttrObjectId, {}, Bytes(16, 0x77)));
    Bytes ea(16);
    ea[5] = 2;
    put_le16(ea.data() + 6, 3);
    ea[8] = 'A';
    ea[9] = 'B';
    Bytes info(8);
    put_le32(info.data() + 4, 16);
    const u64 with_ea = record(b, "file number 301.dat");
    edit(b, with_ea, with(kAttrEaInformation, {}, info));
    edit(b, with_ea, with(kAttrEa, {}, ea));
    const auto repair = repaired(b);
    EXPECT_TRUE(repair.repaired()) << repair_report_text(repair);
    const auto after = check(b);
    EXPECT_TRUE(after.clean() && after.count(FindingLevel::warning) == 0) << codes_of(after);
    return b;
}

/// The volumes of the writer need no repair: the repair writes nothing.
TEST(NtfsRepair, CleanVolumesStayTheSame) {
    for (const u32 cluster : {512U, 4096U}) {
        auto b = written_volume(cluster);
        const auto before = b;
        const auto report = repaired(b);
        EXPECT_TRUE(report.actions.empty()) << repair_report_text(report);
        EXPECT_EQ(report.sectors_written, 0U);
        EXPECT_TRUE(b == before);
    }
}

/// Damage of a record or an attribute of one file.
TEST(NtfsRepair, RepairsRecords) {
    expect_repairs(written_volume(), record_damage());
}

/// Damage of names, folders and folder indexes.
TEST(NtfsRepair, RepairsFolders) {
    expect_repairs(written_volume(), folder_damage());
}

/// Damage of the boot sectors, $MFT, the bitmaps and the other system files.
TEST(NtfsRepair, RepairsSystemFiles) {
    expect_repairs(written_volume(), system_damage());
}

/// Clusters that two files use, or one file two times: each file gets its own clusters.
TEST(NtfsRepair, RepairsSharedClusters) {
    const auto good = written_volume();
    const u64 big = record(good, "big.bin");
    const std::string lost = "Data/second.bin";
    expect_repairs(good,
                   {
                       {"cross-link", share("second.bin", big), lost},
                       {"cross-link", share("second.bin", kRecordUpcase), lost},
                       {"cross-link", share("second.bin", kRecordBitmap), lost},
                       {"cross-link", share("second.bin", kRecordMft), lost},
                       {"cross-link", share("second.bin", kRecordLog), lost},
                       {"cross-link", share("second.bin", kRecordSecure, kAttrData, u"$SDS"), lost},
                       {"cross-link", share("second.bin", record(good, "Many"), kAttrIndexAllocation, u"$I30"), lost},
                   });
}

/// Damage of a file with an attribute list, of a reparse point, of an object ID and of extended attributes.
TEST(NtfsRepair, RepairsListsAndViews) {
    const auto good = rich_volume();
    const std::string owner = "second.bin";
    const u64 last = last_listed(good, record(good, owner));
    const std::string marked = "file number 300.dat";
    const auto extend = [](const std::string& name, const std::u16string& index, Edit change) {
        return in(name, value_of(kAttrIndexRoot, index, std::move(change)));
    };
    const auto list = [&](Edit change) { return in(owner, value_of(kAttrAttributeList, {}, std::move(change))); };
    expect_repairs(
        good, {
                  {"extension-orphan", in(owner, without(kAttrAttributeList))},
                  {"extension-orphan", in(last, [](std::span<u8> r) { r[0x26] ^= 9; })},
                  {"attribute-list-record", list([](std::span<u8> v) { v[v.size() - 32 + 16] ^= 3; })},
                  {"attribute-list-entry", list([](std::span<u8> v) { v[v.size() - 32 + 24] ^= 3; })},
                  {"attribute-list-invalid", list([](std::span<u8> v) { v[4] = 3; })},
                  {"runs-gap",
                   in(last, of(kAttrData, {},
                               [](std::span<u8> a) {
                                   a[16] = 1;
                                   a[24]++;
                               })),
                   "Data/second.bin"},
                  {"reparse-invalid", in(marked, value_of(kAttrReparsePoint, {}, [](std::span<u8> v) { v[4] = 9; }))},
                  {"reparse-flag", in(marked, without(kAttrReparsePoint))},
                  {"reparse-entry-stale", extend("$Reparse", u"$R", [](std::span<u8> v) { v[0x20 + 16] ^= 1; })},
                  {"index-root", in("$Reparse", without(kAttrIndexRoot, u"$R"))},
                  {"object-id-stale", in(marked, value_of(kAttrObjectId, {}, [](std::span<u8> v) { v[3] ^= 1; }))},
                  {"object-id-missing", extend("$ObjId", u"$O", [](std::span<u8> v) { v[0x20 + 16] ^= 1; })},
                  {"index-root", in("$Quota", value_of(kAttrIndexRoot, u"$Q", [](std::span<u8> v) { v[4] = 0x77; }))},
                  {"ea-chain", in("file number 301.dat", value_of(kAttrEa, {}, [](std::span<u8> v) { v[6] = 200; }))},
                  {"ea-chain",
                   in("file number 301.dat", value_of(kAttrEaInformation, {}, [](std::span<u8> v) { v[2] = 4; }))},
              });
}

/// Two system files that use the same clusters: the one that can have another place moves.
TEST(NtfsRepair, RepairsSharedSystemClusters) {
    const auto good = written_volume();
    const auto both = [](u64 n, u64 owner) {
        return [n, owner](Bytes& b) {
            auto runs = runs_of(b, n, kAttrData, {});
            runs.front().lcn = runs_of(b, owner, kAttrData, {}).front().lcn;
            edit(b, n, [&](std::span<u8> r) {
                ASSERT_TRUE(NtfsMft::replace_runs(r, NtfsMft::find(r, kAttrData, {}), runs).ok());
            });
        };
    };
    expect_repairs(good, {
                             {"cross-link", both(kRecordBitmap, kRecordLog)},
                             {"cross-link", both(kRecordBitmap, kRecordMft)},
                             {"cross-link", both(kRecordLog, kRecordMft), "all"},
                             {"cross-link", both(kRecordMirror, kRecordMft)},
                             {"cross-link", both(kRecordUpcase, kRecordMft)},
                         });
}

/// Two files with the same bytes of damage on a volume with small clusters, where an index block has 8 clusters and an
/// MFT record 2.
TEST(NtfsRepair, RepairsSmallClusters) {
    const auto good = written_volume(512);
    std::vector<Damage> some;
    for (auto& d : folder_damage()) {
        some.push_back(std::move(d));
    }
    for (auto& d : system_damage()) {
        if (d.code == "system-record" || d.code == "bitmap-size" || d.code.starts_with("mirror") ||
            d.code.starts_with("mft")) {
            some.push_back(std::move(d));
        }
    }
    expect_repairs(good, some);
}

/// A repair refuses a volume with the memory image of a hibernated Windows, and writes nothing.
TEST(NtfsRepair, RefusesAHibernatedWindows) {
    MemoryDrive drive(u64{16} << 20U);
    auto image = file("hiberfil.sys", 4096, 0);
    image.read = [](u64, std::span<u8> out) -> Result<void> {
        std::copy_n("HIBR", 4, out.begin());
        return {};
    };
    ASSERT_TRUE(write_ntfs(drive, 0, drive.size(), {image}, NtfsOptions{}).ok());
    auto& b = drive.bytes();
    b[static_cast<usize>(places_of(b).volume_bytes) + 0x48] ^= 0xFF;
    const auto before = b;
    const auto report = repair_volume(drive, 0, drive.size());
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::unsupported);
    EXPECT_TRUE(drive.bytes() == before);
}

/// Random damage to the metadata does not crash the repair, and most volumes are clean after it. A second repair of a
/// clean volume changes nothing.
TEST(NtfsRepair, SurvivesDamagedVolumes) {
    const Bytes volumes[] = {written_volume(), rich_volume(), written_volume(512)};
    u32 clean = 0;
    // Other rounds, for a long search by hand: each round has its own seed, thus one round can run alone.
    const int first = std::stoi(setting("DC_NTFS_REPAIR_FIRST", "0"));
    const int rounds = std::stoi(setting("DC_NTFS_REPAIR_ROUNDS", "45"));
    for (int round = first; round < first + rounds; ++round) {
        std::mt19937 random(static_cast<u32>(round));
        SCOPED_TRACE(round);
        auto b = volumes[round % 3];
        const auto p = places_of(b);
        const bool all = round % 4 == 0;
        for (int i = 0; i < (all ? 400 : 40); ++i) {
            b[static_cast<usize>(all ? random() % b.size() : p.mft + random() % (440 * kRecord))] =
                static_cast<u8>(random());
        }
        MemoryDrive drive(b.size());
        drive.bytes() = b;
        const auto report = repair_volume(drive, 0, drive.size());
        if (!report.ok() || !report.value().repaired()) {
            std::cout << "round " << round << ": "
                      << (report.ok() ? codes_of(report.value().after) : report.error().message + "\n");
            save(b, "damaged-" + std::to_string(round));
            continue;
        }
        ++clean;
        auto again = drive.bytes();
        EXPECT_TRUE(repaired(again).actions.empty());
        save(drive.bytes(), "random-" + std::to_string(round));
    }
    EXPECT_GE(clean, static_cast<u32>(rounds) * 3 / 4);
}

}  // namespace
}  // namespace dc::fs
