// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/apple2.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// The physical sector of each DOS 3.3 logical sector (the DOS 3.3 manual).
constexpr std::array<u8, 16> kDos{0, 13, 11, 9, 7, 5, 3, 1, 14, 12, 10, 8, 6, 4, 2, 15};
/// The physical sector of each ProDOS logical sector (the ProDOS manual).
constexpr std::array<u8, 16> kProdos{0, 2, 4, 6, 8, 10, 12, 14, 1, 3, 5, 7, 9, 11, 13, 15};

/// Gives bytes of a pattern.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 5 + seed);
    }
    return out;
}

/// Converts a 5.25-inch image from one sector order to the other. to_dos is true for ProDOS order to DOS order.
std::vector<u8> reorder(const std::vector<u8>& img, bool to_dos) {
    std::vector<u8> out(img.size());
    for (usize t = 0; t < 35; ++t) {
        for (usize p = 0; p < 16; ++p) {
            usize d = 0;
            while ((to_dos ? kDos[d] : kProdos[d]) != (to_dos ? kProdos[p] : kDos[p])) {
                ++d;
            }
            std::copy_n(img.begin() + static_cast<std::ptrdiff_t>((t * 16 + p) * 256), 256,
                        out.begin() + static_cast<std::ptrdiff_t>((t * 16 + d) * 256));
        }
    }
    return out;
}

/// Writes a little-endian 16-bit value.
void put16(u8* p, u32 v) {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Writes a ProDOS directory entry: the storage type, the name, the file type, the key block, the end of file and
/// the date 15 December 2026 12:34.
void prodos_entry(u8* e, u8 storage, const std::string& name, u8 type, u32 key, u32 eof) {
    e[0] = static_cast<u8>((usize{storage} << 4U) | name.size());
    std::copy(name.begin(), name.end(), e + 1);
    e[0x10] = type;
    put16(e + 0x11, key);
    e[0x15] = static_cast<u8>(eof);
    e[0x16] = static_cast<u8>(eof >> 8U);
    e[0x17] = static_cast<u8>(eof >> 16U);
    put16(e + 0x21, (26U << 9U) | (12U << 5U) | 15U);
    e[0x23] = 34;
    e[0x24] = 12;
    e[0x1E] = 0xC3;
    put16(e + 0x1F, 0x2000);
}

/// Makes a ProDOS 5.25-inch disk in ProDOS order: HELLO (seedling), BIG (sapling with a hole), and the folder SUB with
/// INNER.
std::vector<u8> prodos_disk(const std::vector<u8>& hello, const std::vector<u8>& big, const std::vector<u8>& inner) {
    std::vector<u8> img(kApple2DiskBytes, 0);
    /// Gives a block of the image.
    const auto blk = [&img](usize b) { return img.data() + b * 512; };
    u8* h = blk(2) + 4;
    h[0] = 0xF0 | 4;
    std::copy_n("WORK", 4, h + 1);
    put16(h + 0x18, (26U << 9U) | (12U << 5U) | 1U);
    h[0x1E] = 0xC3;
    h[0x1F] = 0x27;
    h[0x20] = 0x0D;
    put16(h + 0x21, 3);
    put16(h + 0x23, 6);
    put16(h + 0x25, 280);
    prodos_entry(blk(2) + 4 + 39, 1, "HELLO", 0x04, 7, static_cast<u32>(hello.size()));
    std::copy(hello.begin(), hello.end(), blk(7));
    prodos_entry(blk(2) + 4 + 78, 2, "BIG", 0x06, 8, static_cast<u32>(big.size()));
    // Index block 8: data blocks 9, 0 (a hole), 10 and 11.
    const std::array<u32, 4> data{9, 0, 10, 11};
    for (usize i = 0; i < data.size(); ++i) {
        blk(8)[i] = static_cast<u8>(data[i]);
        if (data[i] != 0) {
            std::copy_n(big.begin() + static_cast<std::ptrdiff_t>(i * 512), std::min<usize>(512, big.size() - i * 512),
                        blk(data[i]));
        }
    }
    prodos_entry(blk(2) + 4 + 117, 0xD, "SUB", 0x0F, 13, 512);
    u8* sh = blk(13) + 4;
    sh[0] = 0xE0 | 3;
    std::copy_n("SUB", 3, sh + 1);
    sh[0x1F] = 0x27;
    sh[0x20] = 0x0D;
    put16(sh + 0x21, 1);
    prodos_entry(blk(13) + 4 + 39, 1, "INNER", 0xFF, 14, static_cast<u32>(inner.size()));
    std::copy(inner.begin(), inner.end(), blk(14));
    for (usize b = 15; b < 280; ++b) {
        blk(6)[b / 8] = static_cast<u8>(blk(6)[b / 8] | (0x80U >> (b % 8)));
    }
    return img;
}

/// Makes a DOS 3.3 disk in DOS order with the binary file PROG and the text file NOTES (locked).
std::vector<u8> dos_disk(const std::vector<u8>& prog, const std::string& notes) {
    std::vector<u8> img(kApple2DiskBytes, 0);
    /// Gives a sector of the image.
    const auto sec = [&img](usize t, usize s) { return img.data() + (t * 16 + s) * 256; };
    u8* v = sec(17, 0);
    v[1] = 17;
    v[2] = 15;
    v[3] = 3;
    v[6] = 254;
    v[0x27] = 122;
    v[0x34] = 35;
    v[0x35] = 16;
    v[0x37] = 1;
    for (usize t = 20; t < 35; ++t) {
        v[0x38 + t * 4] = 0xFF;
        v[0x38 + t * 4 + 1] = 0xFF;
    }
    for (usize s = 15; s > 1; --s) {
        sec(17, s)[1] = 17;
        sec(17, s)[2] = static_cast<u8>(s - 1);
    }
    /// Writes a catalog entry of catalog sector 15.
    const auto entry = [&](usize i, u8 t, u8 s, u8 type, const std::string& name, u32 sectors) {
        u8* e = sec(17, 15) + 0x0B + i * 35;
        e[0] = t;
        e[1] = s;
        e[2] = type;
        for (usize k = 0; k < 30; ++k) {
            e[3 + k] = static_cast<u8>((k < name.size() ? name[k] : ' ') | 0x80);
        }
        put16(e + 33, sectors);
    };
    // PROG: 4-byte header (address 0800h, length) and the bytes, in sectors 18/1 and 18/2 (list in 18/0).
    std::vector<u8> bin{0x00, 0x08, static_cast<u8>(prog.size()), static_cast<u8>(prog.size() >> 8U)};
    bin.insert(bin.end(), prog.begin(), prog.end());
    sec(18, 0)[0x0C] = 18;
    sec(18, 0)[0x0D] = 1;
    sec(18, 0)[0x0E] = 18;
    sec(18, 0)[0x0F] = 2;
    std::copy_n(bin.begin(), 256, sec(18, 1));
    std::copy(bin.begin() + 256, bin.end(), sec(18, 2));
    entry(0, 18, 0, 0x04, "PROG", 3);
    // A deleted entry.
    entry(1, 0xFF, 0, 0x04, "GONE", 2);
    // NOTES: text that ends with 00h, in 19/1 (list in 19/0).
    sec(19, 0)[0x0C] = 19;
    sec(19, 0)[0x0D] = 1;
    std::copy(notes.begin(), notes.end(), sec(19, 1));
    entry(2, 19, 0, 0x80, "NOTES", 2);
    return img;
}

/// Reads all bytes of a file of a volume.
std::vector<u8> read_all(Apple2Volume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    EXPECT_EQ(v.read(e, 0, out).value(), out.size());
    return out;
}

/// Reads a ProDOS disk in ProDOS order, in DOS order and in a 2MG file.
TEST(Apple2, ReadsProdosDisks) {
    const auto hello = pattern(300, 1);
    const auto big = pattern(1900, 2);
    const auto inner = pattern(77, 3);
    const auto po = prodos_disk(hello, big, inner);
    std::vector<u8> two(64, 0);
    std::copy_n("2IMGTEST", 8, two.begin());
    two[8] = 64;
    two[12] = 1;
    two[20] = static_cast<u8>(280 & 0xFF);
    two[21] = static_cast<u8>(280 >> 8);
    two[24] = 64;
    two[29] = static_cast<u8>(kApple2DiskBytes >> 8U);
    two[30] = static_cast<u8>(kApple2DiskBytes >> 16U);
    two.insert(two.end(), po.begin(), po.end());
    const std::vector<std::pair<std::vector<u8>, Apple2Order>> images{
        {po, Apple2Order::prodos}, {reorder(po, true), Apple2Order::dos}, {two, Apple2Order::prodos}};
    for (const auto& [img, order] : images) {
        MemorySource source(img, 1);
        ASSERT_TRUE(has_apple2(source));
        auto v = open_apple2(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        const auto& info = v.value().info();
        EXPECT_TRUE(info.prodos);
        EXPECT_EQ(info.order, order);
        EXPECT_EQ(info.label, "WORK");
        EXPECT_EQ(info.blocks, 280U);
        EXPECT_EQ(info.free_blocks, 265U);
        EXPECT_EQ(info.created.year, 2026);
        auto top = v.value().list(v.value().root());
        ASSERT_TRUE(top.ok());
        ASSERT_EQ(top.value().size(), 3U);
        EXPECT_EQ(top.value()[0].name, "HELLO");
        EXPECT_TRUE(top.value()[2].folder);
        auto h = v.value().find("/hello");
        ASSERT_TRUE(h.ok()) << h.error().message;
        EXPECT_EQ(read_all(v.value(), h.value()), hello);
        EXPECT_EQ(h.value().modified.month, 12);
        EXPECT_EQ(h.value().modified.day, 15);
        EXPECT_EQ(h.value().modified.hour, 12);
        EXPECT_EQ(h.value().modified.minute, 34);
        auto b = v.value().find("BIG");
        ASSERT_TRUE(b.ok());
        auto want = big;
        std::fill(want.begin() + 512, want.begin() + 1024, u8{0});  // The hole.
        EXPECT_EQ(read_all(v.value(), b.value()), want);
        auto facts = v.value().file_info(b.value());
        ASSERT_TRUE(facts.ok());
        EXPECT_EQ(facts.value().type_name, "BIN");
        EXPECT_EQ(facts.value().aux_type, 0x2000);
        EXPECT_EQ(facts.value().storage, 2);
        auto in = v.value().find("/SUB/INNER");
        ASSERT_TRUE(in.ok()) << in.error().message;
        EXPECT_EQ(read_all(v.value(), in.value()), inner);
        EXPECT_EQ(v.value().file_info(in.value()).value().type_name, "SYS");
        std::vector<std::string> paths;
        ASSERT_TRUE(v.value()
                        .walk(  /// Keeps each path.
                            [&paths](const std::string& path, const Entry&) {
                                paths.push_back(path);
                                return true;
                            })
                        .ok());
        const std::vector<std::string> all{"/HELLO", "/BIG", "/SUB", "/SUB/INNER"};
        EXPECT_EQ(paths, all);
    }
}

/// Reads a DOS 3.3 disk in DOS order and in ProDOS order.
TEST(Apple2, ReadsDos33Disks) {
    const auto prog = pattern(300, 9);
    const std::string notes = "HELLO APPLE\r";
    const auto dos = dos_disk(prog, notes + std::string(1, '\0'));
    for (const auto& [img, order] : std::vector<std::pair<std::vector<u8>, Apple2Order>>{
             {dos, Apple2Order::dos}, {reorder(dos, false), Apple2Order::prodos}}) {
        MemorySource source(img, 256);
        ASSERT_TRUE(has_apple2(source));
        auto v = open_apple2(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        EXPECT_FALSE(v.value().info().prodos);
        EXPECT_EQ(v.value().info().order, order);
        EXPECT_EQ(v.value().info().volume, 254U);
        EXPECT_EQ(v.value().info().label, "DOS 3.3 VOLUME 254");
        EXPECT_EQ(v.value().info().free_blocks, 15U * 16 / 2);
        auto top = v.value().list(v.value().root());
        ASSERT_TRUE(top.ok());
        ASSERT_EQ(top.value().size(), 2U);
        auto p = v.value().find("PROG");
        ASSERT_TRUE(p.ok()) << p.error().message;
        const auto bytes = read_all(v.value(), p.value());
        ASSERT_EQ(bytes.size(), 304U);
        EXPECT_TRUE(std::equal(prog.begin(), prog.end(), bytes.begin() + 4));
        EXPECT_EQ(v.value().file_info(p.value()).value().type_name, "B");
        auto n = v.value().find("/notes");
        ASSERT_TRUE(n.ok());
        const auto text = read_all(v.value(), n.value());
        EXPECT_EQ(std::string(text.begin(), text.end()), notes);
        EXPECT_TRUE(v.value().file_info(n.value()).value().locked);
        EXPECT_EQ(v.value().file_info(n.value()).value().type_name, "T");
    }
}

/// Makes DOS 3.3 images in both orders and reads them back: a locked file and a file with two track/sector lists.
TEST(Apple2, MakesDos33Images) {
    // A B file starts with its load address and length, an A file with its length.
    auto big = pattern(130 * 256, 4);
    put16(big.data(), 0x2000);
    put16(big.data() + 2, static_cast<u32>(big.size() - 4));
    auto basic = pattern(300, 5);
    put16(basic.data(), static_cast<u32>(basic.size() - 2));
    std::vector<Apple2NewFile> files(3);
    files[0].path = "HELLO";
    files[0].type = 2;
    files[0].data = basic;
    files[1].path = "READ ME";
    files[1].type = 0;
    files[1].locked = true;
    files[1].data = {'H', 'I', '\r'};
    files[2].path = "BIGFILE";
    files[2].type = 4;
    files[2].data = big;
    for (const auto order : {Apple2Order::dos, Apple2Order::prodos}) {
        auto img = make_dos33_image(200, files, order);
        ASSERT_TRUE(img.ok()) << img.error().message;
        ASSERT_EQ(img.value().size(), kApple2DiskBytes);
        MemorySource source(img.value(), 256);
        auto v = open_apple2(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        EXPECT_FALSE(v.value().info().prodos);
        EXPECT_EQ(v.value().info().order, order);
        EXPECT_EQ(v.value().info().volume, 200U);
        // 35 tracks less tracks 0 to 2 and 17: 496 sectors. The files take 2 + 1 + 130 data sectors and 1 + 1 + 2
        // track/sector lists.
        EXPECT_EQ(v.value().info().free_blocks, (496U - 137U) / 2);
        auto top = v.value().list(v.value().root());
        ASSERT_TRUE(top.ok());
        ASSERT_EQ(top.value().size(), 3U);
        EXPECT_EQ(top.value()[1].name, "READ ME");
        for (const auto& f : files) {
            auto e = v.value().find(f.path);
            ASSERT_TRUE(e.ok()) << f.path;
            const auto bytes = read_all(v.value(), e.value());
            if (f.type == 0) {
                ASSERT_GE(bytes.size(), f.data.size());
                EXPECT_TRUE(std::equal(f.data.begin(), f.data.end(), bytes.begin())) << f.path;
            } else {
                EXPECT_EQ(bytes, f.data) << f.path;
            }
            const auto facts = v.value().file_info(e.value()).value();
            EXPECT_EQ(facts.type, f.type);
            EXPECT_EQ(facts.locked, f.locked);
        }
    }
}

/// Makes ProDOS images of 280 blocks in both orders and of 1600 blocks, with folders and seedling, sapling and tree
/// files, and reads them back.
TEST(Apple2, MakesProdosImages) {
    std::vector<Apple2NewFile> files(6);
    files[0].path = "HELLO";
    files[0].type = 0xFC;
    files[0].aux_type = 0x0801;
    files[0].data = pattern(200, 6);
    files[1].path = "GAMES";
    files[1].folder = true;
    files[2].path = "GAMES/DEEP";
    files[2].folder = true;
    files[3].path = "GAMES/DEEP/SAPLING";
    files[3].data = pattern(5000, 7);
    files[3].locked = true;
    files[4].path = "GAMES/EMPTY";
    files[5].path = "TREE.FILE";
    files[5].data = pattern(70000, 8);
    DateTime when;
    when.year = 2026;
    when.month = 12;
    when.day = 20;
    when.hour = 9;
    when.minute = 30;
    const std::vector<std::pair<u32, Apple2Order>> kinds{
        {280, Apple2Order::prodos}, {280, Apple2Order::dos}, {1600, Apple2Order::prodos}};
    for (const auto& [blocks, order] : kinds) {
        // A tree file needs more than 256 data blocks, so only the 3.5-inch disk has one.
        files[5].data = pattern(blocks == 280 ? 70000 : 140000, 8);
        auto img = make_prodos_image("TEST.DISK", blocks, files, when, order);
        ASSERT_TRUE(img.ok()) << img.error().message;
        ASSERT_EQ(img.value().size(), usize{blocks} * 512);
        MemorySource source(img.value(), 512);
        auto v = open_apple2(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        const auto& info = v.value().info();
        EXPECT_TRUE(info.prodos);
        EXPECT_EQ(info.order, order);
        EXPECT_EQ(info.label, "TEST.DISK");
        EXPECT_EQ(info.blocks, blocks);
        EXPECT_EQ(info.created.day, 20);
        // Used: 2 boot, 4 volume directory, 1 bitmap, 2 folders, 1 seedling, 1 + 10 sapling, 1 empty seedling, and
        // 1 index + 137 data (sapling) or 1 master + 2 index + 274 data (tree).
        EXPECT_EQ(info.free_blocks, blocks - (blocks == 280 ? 160U : 299U));
        std::vector<std::string> paths;
        ASSERT_TRUE(v.value()
                        .walk(  /// Keeps each path.
                            [&paths](const std::string& path, const Entry&) {
                                paths.push_back(path);
                                return true;
                            })
                        .ok());
        const std::vector<std::string> all{"/HELLO",       "/GAMES",    "/GAMES/DEEP", "/GAMES/DEEP/SAPLING",
                                           "/GAMES/EMPTY", "/TREE.FILE"};
        EXPECT_EQ(paths, all);
        for (const auto& f : files) {
            auto e = v.value().find(f.path);
            ASSERT_TRUE(e.ok()) << f.path;
            if (f.folder) {
                EXPECT_TRUE(e.value().folder);
                continue;
            }
            EXPECT_EQ(read_all(v.value(), e.value()), f.data) << f.path;
            EXPECT_EQ(e.value().modified.minute, 30);
            const auto facts = v.value().file_info(e.value()).value();
            EXPECT_EQ(facts.type, f.type);
            EXPECT_EQ(facts.aux_type, f.aux_type);
            EXPECT_EQ(facts.locked, f.locked);
        }
        EXPECT_EQ(v.value().file_info(v.value().find("TREE.FILE").value()).value().storage, blocks == 280 ? 2 : 3);
        EXPECT_EQ(v.value().file_info(v.value().find("GAMES/DEEP/SAPLING").value()).value().storage, 2);
    }
}

/// Refuses bad new images.
TEST(Apple2, RefusesBadNewImages) {
    std::vector<Apple2NewFile> one(1);
    one[0].path = "A,B";
    EXPECT_EQ(make_dos33_image(254, one).error().code, ErrorCode::invalid_argument);
    one[0].path = "OK";
    EXPECT_EQ(make_dos33_image(0, one).error().code, ErrorCode::invalid_argument);
    one[0].data = std::vector<u8>(140000, 1);
    EXPECT_EQ(make_dos33_image(254, one).error().code, ErrorCode::invalid_argument);
    std::vector<Apple2NewFile> two(2);
    two[0].path = two[1].path = "SAME";
    EXPECT_EQ(make_dos33_image(254, two).error().code, ErrorCode::invalid_argument);
    const DateTime when;
    EXPECT_EQ(make_prodos_image("9BAD", 280, {}, when).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(make_prodos_image("OK", 1600, {}, when, Apple2Order::dos).error().code, ErrorCode::invalid_argument);
    std::vector<Apple2NewFile> orphan(1);
    orphan[0].path = "NOWHERE/FILE";
    EXPECT_EQ(make_prodos_image("OK", 280, orphan, when).error().code, ErrorCode::invalid_argument);
    std::vector<Apple2NewFile> many(52);
    for (usize i = 0; i < many.size(); ++i) {
        many[i].path = "F" + std::to_string(i);
    }
    EXPECT_EQ(make_prodos_image("OK", 280, many, when).error().code, ErrorCode::invalid_argument);
    many.resize(51);
    EXPECT_TRUE(make_prodos_image("OK", 280, many, when).ok());
    one[0].data = std::vector<u8>(140000, 1);
    EXPECT_EQ(make_prodos_image("OK", 280, one, when).error().code, ErrorCode::invalid_argument);
}

/// Refuses sources without an Apple II volume.
TEST(Apple2, Refuses) {
    std::vector<u8> zeros(kApple2DiskBytes, 0);
    MemorySource none(zeros, 256);
    EXPECT_FALSE(has_apple2(none));
    EXPECT_EQ(open_apple2(none).error().code, ErrorCode::parse);
    std::vector<u8> small(1000, 0);
    MemorySource tiny(small, 1);
    EXPECT_FALSE(has_apple2(tiny));
}

}  // namespace
}  // namespace dc::fs
