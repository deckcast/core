// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/ntfs.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Reads a 16-bit little-endian value.
u64 get16(const u8* p) {
    return u64{p[0]} | (u64{p[1]} << 8U);
}

/// Reads a 32-bit little-endian value.
u64 get32(const u8* p) {
    return get16(p) | (get16(p + 2) << 16U);
}

/// Reads a 64-bit little-endian value.
u64 get64(const u8* p) {
    return get32(p) | (get32(p + 4) << 32U);
}

/// Makes a file node whose byte i is (i * 31 + seed) mod 256.
FatNode file(std::string path, u64 size, u8 seed) {
    FatNode node;
    node.path = std::move(path);
    node.size = size;
    node.modified = DateTime{2026, 12, 13, 10, 30, 42, 0};
    node.read = [seed](u64 offset, std::span<u8> out) -> Result<void> {
        for (usize i = 0; i < out.size(); ++i) {
            out[i] = static_cast<u8>((offset + i) * 31 + seed);
        }
        return {};
    };
    return node;
}

/// A small reader of the written volume, to check the records, the data and the indexes.
class Volume {
public:
    /// Reads the boot sector of the volume at the start of the drive.
    explicit Volume(const MemoryDrive& drive) : bytes_(drive.bytes()) {
        cluster_ = get16(&bytes_[0x0B]) * bytes_[0x0D];
        mft_ = get64(&bytes_[0x30]) * cluster_;
        record_ = 1024;
    }

    /// Gives a file record with the update sequence array undone.
    [[nodiscard]] std::vector<u8> record(u64 number) const {
        std::vector<u8> r(bytes_.begin() + static_cast<std::ptrdiff_t>(mft_ + number * record_),
                          bytes_.begin() + static_cast<std::ptrdiff_t>(mft_ + (number + 1) * record_));
        return unprotect(std::move(r));
    }

    /// Undoes the update sequence array of a record or an INDX block, or gives an empty vector when a stride
    /// does not end with the update sequence number.
    static std::vector<u8> unprotect(std::vector<u8> block) {
        const auto usa = static_cast<usize>(get16(&block[0x04]));
        const u64 usn = get16(&block[usa]);
        for (usize i = 1; i * 512 <= block.size(); ++i) {
            u8* end = &block[i * 512 - 2];
            if (get16(end) != usn) {
                return {};
            }
            end[0] = block[usa + 2 * i];
            end[1] = block[usa + 2 * i + 1];
        }
        return block;
    }

    /// Gives the offset of an attribute of a type and a name in a record, or 0.
    static usize find(const std::vector<u8>& r, u32 type, std::u16string_view name = {}) {
        auto at = static_cast<usize>(get16(&r[0x14]));
        while (at + 8 <= r.size() && get32(&r[at]) != 0xFFFFFFFF) {
            const u8* a = &r[at];
            std::u16string got;
            for (usize i = 0; i < a[0x09]; ++i) {
                got.push_back(static_cast<char16_t>(get16(a + get16(a + 0x0A) + 2 * i)));
            }
            if (get32(a) == type && got == name) {
                return at;
            }
            at += static_cast<usize>(get32(a + 0x04));
        }
        return 0;
    }

    /// Reads the data of a non-resident attribute.
    [[nodiscard]] std::vector<u8> non_resident(const std::vector<u8>& r, usize at) const {
        const u8* a = &r[at];
        const u64 size = get64(a + 0x30);
        std::vector<u8> out;
        const u8* run = a + get16(a + 0x20);
        s64 lcn = 0;
        while (*run != 0) {
            const usize lb = *run & 0x0FU;
            const usize ob = *run >> 4U;
            u64 length = 0;
            for (usize i = 0; i < lb; ++i) {
                length |= u64{run[1 + i]} << (8 * i);
            }
            s64 delta = 0;
            for (usize i = 0; i < ob; ++i) {
                delta |= static_cast<s64>(u64{run[1 + lb + i]} << (8 * i));
            }
            if (ob > 0 && (run[lb + ob] & 0x80U) != 0) {
                delta |= static_cast<s64>(~u64{0} << (8 * ob));
            }
            lcn += delta;
            const auto first = static_cast<std::ptrdiff_t>(static_cast<u64>(lcn) * cluster_);
            out.insert(out.end(), bytes_.begin() + first,
                       bytes_.begin() + first + static_cast<std::ptrdiff_t>(length * cluster_));
            run += 1 + lb + ob;
        }
        out.resize(static_cast<usize>(size));
        return out;
    }

    /// Reads the unnamed $DATA of a record, resident or not.
    [[nodiscard]] std::vector<u8> data(u64 number) const {
        const auto r = record(number);
        const usize at = find(r, 0x80);
        if (at == 0) {
            return {};
        }
        if (r[at + 0x08] == 0) {
            const u8* v = &r[at] + get16(&r[at + 0x14]);
            return {v, v + get32(&r[at + 0x10])};
        }
        return non_resident(r, at);
    }

    /// Lists the names of a folder index in order, walking the B+ tree from the root.
    [[nodiscard]] std::vector<std::u16string> list(u64 number) const {
        const auto r = record(number);
        const usize root = find(r, 0x90, u"$I30");
        std::vector<u8> blocks;
        if (const usize alloc = find(r, 0xA0, u"$I30"); alloc != 0) {
            blocks = non_resident(r, alloc);
        }
        std::vector<std::u16string> names;
        const u8* value = &r[root] + get16(&r[root + 0x14]);
        walk(value + 0x10, blocks, names);
        return names;
    }

    /// Gives the cluster size.
    [[nodiscard]] u64 cluster() const noexcept { return cluster_; }

private:
    /// Walks the entries of a node header in order, with their sub-nodes first.
    void walk(const u8* node, const std::vector<u8>& blocks, std::vector<std::u16string>& names) const {
        const u8* e = node + get32(node);
        for (;;) {
            const u64 length = get16(e + 0x08);
            const u64 flags = get16(e + 0x0C);
            if ((flags & 1U) != 0) {
                const u64 vcn = get64(e + length - 8);
                std::vector<u8> block(blocks.begin() + static_cast<std::ptrdiff_t>(vcn * cluster_),
                                      blocks.begin() + static_cast<std::ptrdiff_t>(vcn * cluster_ + 4096));
                block = unprotect(std::move(block));
                EXPECT_EQ(std::string(block.begin(), block.begin() + 4), "INDX");
                EXPECT_EQ(get64(&block[0x10]), vcn);
                walk(&block[0x18], blocks, names);
            }
            if ((flags & 2U) != 0) {
                break;
            }
            const u8* key = e + 0x10;
            std::u16string name;
            for (usize i = 0; i < key[0x40]; ++i) {
                name.push_back(static_cast<char16_t>(get16(key + 0x42 + 2 * i)));
            }
            names.push_back(name);
            e += length;
        }
    }

    const std::vector<u8>& bytes_;  ///< The drive.
    u64 cluster_{0};                ///< The bytes of a cluster.
    u64 mft_{0};                    ///< The byte offset of $MFT.
    u64 record_{1024};              ///< The bytes of a record.
};

/// Writes a volume and checks the boot sector, its copy, the system files, the folders and the data.
TEST(Ntfs, WritesVolume) {
    MemoryDrive drive(u64{40} << 20, 512, 0xEE);
    std::vector<FatNode> nodes{file("EFI/BOOT/BOOTX64.EFI", 100000, 1), file("readme.txt", 100, 2), file("empty", 0, 4),
                               file("Tr\xC3\xA8s long nom.txt", 10, 7)};
    NtfsOptions options;
    options.label = "DeckCast";
    options.serial = 0x0102030405060708ULL;
    options.formatted = DateTime{2026, 12, 13, 9, 0, 0, 0};
    std::vector<f64> steps;
    auto written = write_ntfs(drive, 0, drive.size(), nodes, options, [&steps](f64 f) { steps.push_back(f); });
    ASSERT_TRUE(written.ok()) << written.error().message;
    const auto& b = drive.bytes();
    EXPECT_EQ(std::string(b.begin() + 3, b.begin() + 11), "NTFS    ");
    EXPECT_EQ(get16(&b[0x0B]), 512U);
    EXPECT_EQ(b[0x0D], 8);
    EXPECT_EQ(get64(&b[0x28]), drive.size() / 512 - 1);
    EXPECT_EQ(b[0x40], 0xF6);
    EXPECT_EQ(b[0x44], 1);
    EXPECT_EQ(get64(&b[0x48]), options.serial);
    EXPECT_EQ(b[510], 0x55);
    EXPECT_EQ(b[511], 0xAA);
    // The copy of the boot sector is in the last sector.
    EXPECT_TRUE(std::equal(b.begin(), b.begin() + 512, b.end() - 512));

    const Volume v(drive);
    for (u64 n = 0; n < 27; ++n) {
        const auto r = v.record(n);
        ASSERT_FALSE(r.empty()) << n;
        EXPECT_EQ(std::string(r.begin(), r.begin() + 4), "FILE") << n;
        EXPECT_EQ(get32(&r[0x2C]), n);
    }
    // $MFTMirr is the first four records.
    const auto mirror = v.data(1);
    ASSERT_EQ(mirror.size(), 4096U);
    for (u64 n = 0; n < 4; ++n) {
        EXPECT_EQ(Volume::unprotect({mirror.begin() + static_cast<std::ptrdiff_t>(n * 1024),
                                     mirror.begin() + static_cast<std::ptrdiff_t>((n + 1) * 1024)}),
                  v.record(n));
    }
    // $Volume: the label and version 3.1.
    const auto volume = v.record(3);
    const usize name = Volume::find(volume, 0x60);
    ASSERT_NE(name, 0U);
    EXPECT_EQ(get32(&volume[name + 0x10]), 16U);
    const usize info = Volume::find(volume, 0x70);
    ASSERT_NE(info, 0U);
    EXPECT_EQ(volume[info + static_cast<usize>(get16(&volume[info + 0x14])) + 8], 3);
    EXPECT_EQ(volume[info + static_cast<usize>(get16(&volume[info + 0x14])) + 9], 1);
    // $UpCase and $AttrDef.
    const auto upcase = v.data(10);
    ASSERT_EQ(upcase.size(), 131072U);
    EXPECT_EQ(get16(&upcase[u'a' * 2]), u'A');
    EXPECT_EQ(get16(&upcase[u'è' * 2]), u'È');
    const auto attrdef = v.data(4);
    ASSERT_EQ(attrdef.size(), 2560U);
    EXPECT_EQ(get32(&attrdef[2 * 160 + 128]), 0x30U);  // $FILE_NAME,
    EXPECT_EQ(get32(&attrdef[2 * 160 + 132]), 0U);     // with the binary collation, as Windows has it.
    // $Bitmap: the bits after the last cluster are set.
    const auto bitmap = v.data(6);
    const u64 clusters = (get64(&b[0x28]) * 512) / v.cluster();
    ASSERT_EQ(bitmap.size() % 8, 0U);
    for (u64 c = clusters; c < bitmap.size() * 8; ++c) {
        EXPECT_TRUE(bitmap[static_cast<usize>(c / 8)] & (1U << (c % 8))) << c;
    }
    // The records 12 to 15 are in use, with no links; $Quota is a view index in $Extend.
    EXPECT_EQ(get16(&v.record(12)[0x16]), 1U);
    EXPECT_EQ(get16(&v.record(12)[0x12]), 0U);
    EXPECT_EQ(get16(&v.record(24)[0x16]), 0x0DU);

    // The root lists the system files, itself and the files, in upper case order.
    const auto root = v.list(5);
    const std::vector<std::u16string> expected{
        u"$AttrDef", u"$BadClus", u"$Bitmap",    u"$Boot",        u"$Extend",          u"$LogFile",
        u"$MFT",     u"$MFTMirr", u"$Secure",    u"$UpCase",      u"$Volume",          u".",
        u"EFI",      u"empty",    u"readme.txt", u"TR_SLO~1.TXT", u"Très long nom.txt"};
    EXPECT_EQ(root, expected);
    EXPECT_EQ(v.list(11), (std::vector<std::u16string>{u"$ObjId", u"$Quota", u"$Reparse"}));

    // The data of each file.
    ASSERT_EQ(written.value().files.size(), 4U);
    for (usize i = 0; i < nodes.size(); ++i) {
        const auto& place = written.value().files[i];
        EXPECT_EQ(place.path, nodes[i].path);
        const auto data = v.data(place.record);
        ASSERT_EQ(data.size(), nodes[i].size) << place.path;
        std::vector<u8> want(static_cast<usize>(nodes[i].size));
        if (!want.empty()) {
            ASSERT_TRUE(nodes[i].read(0, want).ok());
        }
        EXPECT_EQ(data, want) << place.path;
    }
    EXPECT_EQ(written.value().files[1].offset, 0U);  // readme.txt is in its record.
    EXPECT_NE(written.value().files[0].offset, 0U);  // BOOTX64.EFI has clusters.
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
}

/// Gives clusters to small files when small_files_in_records is false; an empty file stays without clusters.
TEST(Ntfs, SmallFilesWithClusters) {
    MemoryDrive drive(u64{16} << 20);
    NtfsOptions options;
    options.small_files_in_records = false;
    auto written = write_ntfs(drive, 0, drive.size(), {file("small.txt", 20, 3), file("empty", 0, 4)}, options);
    ASSERT_TRUE(written.ok()) << written.error().message;
    const auto& small = written.value().files[0];
    ASSERT_NE(small.offset, 0U);
    EXPECT_EQ(drive.bytes()[static_cast<usize>(small.offset + 1)], static_cast<u8>(31 + 3));
    EXPECT_EQ(written.value().files[1].offset, 0U);
    EXPECT_EQ(Volume(drive).data(small.record).size(), 20U);
}

/// Writes a folder of 3,000 files, whose index has more than one level of INDX blocks, and lists it in order.
TEST(Ntfs, LargeFolder) {
    MemoryDrive drive(u64{48} << 20);
    std::vector<FatNode> nodes;
    for (int i = 0; i < 3000; ++i) {
        nodes.push_back(file("many/file number " + std::to_string(i) + ".dat", 300, static_cast<u8>(i)));
    }
    auto written = write_ntfs(drive, 0, drive.size(), nodes);
    ASSERT_TRUE(written.ok()) << written.error().message;
    const Volume v(drive);
    const u64 folder = written.value().files.front().record - 1;
    const auto names = v.list(folder);
    // Each file has a long name and a DOS 8.3 name.
    ASSERT_EQ(names.size(), 6000U);
    EXPECT_EQ(std::count_if(names.begin(), names.end(),
                            [](const std::u16string& n) { return n.starts_with(u"file number "); }),
              3000);
    std::vector<std::u16string> upper;
    for (const auto& n : names) {
        std::u16string u;
        for (const char16_t ch : n) {
            u += ch >= u'a' && ch <= u'z' ? static_cast<char16_t>(ch - 32) : ch;
        }
        upper.push_back(u);
    }
    EXPECT_TRUE(std::is_sorted(upper.begin(), upper.end()));
    EXPECT_TRUE(std::adjacent_find(names.begin(), names.end()) == names.end());
    const auto data = v.data(written.value().files[2999].record);
    ASSERT_EQ(data.size(), 300U);
    EXPECT_EQ(data[1], static_cast<u8>(31 + 2999));
}

/// Refuses bad volumes and names, and stops on cancel.
TEST(Ntfs, Refusals) {
    MemoryDrive drive(u64{16} << 20);
    EXPECT_FALSE(write_ntfs(drive, 0, u64{4} << 20, {}).ok());
    EXPECT_FALSE(write_ntfs(drive, 100, u64{9} << 20, {}).ok());
    EXPECT_FALSE(write_ntfs(drive, 0, drive.size() + 512, {}).ok());
    NtfsOptions big_clusters;
    big_clusters.cluster_bytes = 8192;
    EXPECT_FALSE(write_ntfs(drive, 0, drive.size(), {}, big_clusters).ok());
    NtfsOptions long_label;
    long_label.label = std::string(33, 'x');
    EXPECT_FALSE(write_ntfs(drive, 0, drive.size(), {}, long_label).ok());
    EXPECT_FALSE(write_ntfs(drive, 0, drive.size(), {file("a:b", 1, 1)}).ok());
    EXPECT_FALSE(write_ntfs(drive, 0, drive.size(), {file("$MFT", 1, 1)}).ok());
    EXPECT_FALSE(write_ntfs(drive, 0, drive.size(), {file("Read.txt", 1, 1), file("READ.TXT", 1, 1)}).ok());
    EXPECT_FALSE(write_ntfs(drive, 0, drive.size(), {file("a", 1, 1), file("a/b", 1, 1)}).ok());
    EXPECT_FALSE(write_ntfs(drive, 0, drive.size(), {file("big", u64{20} << 20, 1)}).ok());
    std::atomic<bool> cancel{true};
    auto stopped = write_ntfs(drive, 0, drive.size(), {file("data", u64{1} << 20, 1)}, {}, {}, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

/// Checks the upper case table and the security hash.
TEST(Ntfs, UpcaseAndHash) {
    const auto& t = ntfs_upcase_table();
    ASSERT_EQ(t.size(), 65536U);
    EXPECT_EQ(t[u'z'], u'Z');
    EXPECT_EQ(t[u'Z'], u'Z');
    EXPECT_EQ(t[u'1'], u'1');
    EXPECT_EQ(t[0x03C9], 0x03A9);  // Greek omega.
    EXPECT_EQ(t[0x0451], 0x0401);  // Cyrillic io.
    EXPECT_EQ(t[0xFF41], 0xFF21);  // Fullwidth a.
    // Values where Windows is different from the simple upper case mappings of Unicode.
    EXPECT_EQ(t[0x00B5], 0x00B5);  // Micro sign.
    EXPECT_EQ(t[0x0131], 0x0131);  // Dotless i.
    EXPECT_EQ(t[0x1F80], 0x1F88);  // Greek alpha with psili and ypogegrammeni.
    EXPECT_EQ(t[0xAB70], 0xAB70);  // Cherokee small a.
    const std::vector<u8> words{1, 0, 0, 0, 2, 0, 0, 0};
    EXPECT_EQ(ntfs_security_hash(words), (1U << 3U) + 2U);
}

}  // namespace
}  // namespace dc::fs
