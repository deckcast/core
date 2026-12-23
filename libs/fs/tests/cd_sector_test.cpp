// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_order.hpp>
#include <deckcast/fs/cd_sector.hpp>

#include <deckcast/fs/iso_builder.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <vector>

#ifdef DC_PHOTO_CD_VECTORS
#include <zlib.h>
#include <filesystem>
#endif

using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;
using dc::fs::kRawSectorBytes;
using dc::fs::kUserSectorBytes;

namespace {

/// Gives user data with a pattern that depends on a seed.
std::array<u8, kUserSectorBytes> pattern(u32 seed) {
    std::array<u8, kUserSectorBytes> user{};
    u32 x = seed * 2654435761U + 1;
    for (auto& b : user) {
        x = x * 1103515245U + 12345;
        b = static_cast<u8>(x >> 16);
    }
    return user;
}

/// The EDC of known data: zero bytes give zero, and a one-byte change gives another EDC.
TEST(CdSector, Edc) {
    const std::array<u8, 16> zeros{};
    EXPECT_EQ(dc::fs::cd_edc(zeros), 0U);
    std::array<u8, 16> one{};
    one[0] = 1;
    // A single 1 bit at the start gives the table value of 1 shifted through the other 15 bytes; it must not be 0.
    EXPECT_NE(dc::fs::cd_edc(one), 0U);
    // The CRC of the data followed by its own EDC (little-endian) is 0.
    const auto user = pattern(7);
    std::vector<u8> with(user.begin(), user.end());
    const u32 edc = dc::fs::cd_edc(with);
    for (u32 i = 0; i < 4; ++i) {
        with.push_back(static_cast<u8>(edc >> (8 * i)));
    }
    EXPECT_EQ(dc::fs::cd_edc(with), 0U);
}

/// A Mode 1 sector has the sync, the BCD address, the EDC and the parity; a changed byte fails the check.
TEST(CdSector, ModeOne) {
    const auto user = pattern(1);
    std::array<u8, kRawSectorBytes> raw{};
    dc::fs::encode_mode1_sector(16, user, raw);
    EXPECT_EQ(raw[0], 0);
    EXPECT_EQ(raw[1], 0xFF);
    EXPECT_EQ(raw[11], 0);
    EXPECT_EQ(raw[12], 0x00);  // 166 = 00:02:16
    EXPECT_EQ(raw[13], 0x02);
    EXPECT_EQ(raw[14], 0x16);
    EXPECT_EQ(raw[15], 1);
    EXPECT_TRUE(std::equal(user.begin(), user.end(), raw.begin() + 16));
    EXPECT_TRUE(dc::fs::check_cd_sector(raw));
    for (const usize at : {usize{12}, usize{100}, usize{2070}, usize{2100}, usize{2351}}) {
        auto bad = raw;
        bad[at] ^= 0x40;
        EXPECT_FALSE(dc::fs::check_cd_sector(bad)) << at;
    }
    // The last address of a 99-minute disc.
    dc::fs::encode_mode1_sector(99 * 60 * 75 - 151, user, raw);
    EXPECT_EQ(raw[12], 0x98);
    EXPECT_EQ(raw[13], 0x59);
    EXPECT_EQ(raw[14], 0x74);
    EXPECT_TRUE(dc::fs::check_cd_sector(raw));
}

/// A Mode 2 Form 1 sector: the subheader two times, and the parity does not depend on the header.
TEST(CdSector, ModeTwoFormOne) {
    const auto user = pattern(2);
    std::array<u8, kRawSectorBytes> raw{};
    dc::fs::encode_mode2_form1_sector(0, {1, 2, 0x89, 0}, user, raw);
    EXPECT_EQ(raw[14], 0x00);
    EXPECT_EQ(raw[13], 0x02);
    EXPECT_EQ(raw[15], 2);
    const std::array<u8, 8> sub{1, 2, 0x89, 0, 1, 2, 0x89, 0};
    EXPECT_TRUE(std::equal(sub.begin(), sub.end(), raw.begin() + 16));
    EXPECT_TRUE(dc::fs::check_cd_sector(raw));
    std::array<u8, kRawSectorBytes> other{};
    dc::fs::encode_mode2_form1_sector(1000, {1, 2, 0x89, 0}, user, other);
    EXPECT_TRUE(std::equal(raw.begin() + 16, raw.end(), other.begin() + 16));
    auto bad = raw;
    bad[500] ^= 1;
    EXPECT_FALSE(dc::fs::check_cd_sector(bad));
    auto form2 = raw;
    form2[18] = 0x20;
    form2[22] = 0x20;
    EXPECT_FALSE(dc::fs::check_cd_sector(form2));
    auto nosync = raw;
    nosync[5] = 0;
    EXPECT_FALSE(dc::fs::check_cd_sector(nosync));
}

/// A Mode 2 Form 2 sector: 2324 user bytes and an EDC, or an EDC of 0. The writer adds the Form 2 bit.
TEST(CdSector, ModeTwoFormTwo) {
    std::array<u8, dc::fs::kForm2SectorBytes> user{};
    for (usize i = 0; i < user.size(); ++i) {
        user[i] = static_cast<u8>(i * 7);
    }
    std::array<u8, kRawSectorBytes> raw{};
    dc::fs::encode_mode2_form2_sector(150, {1, 1, 0x42, 0x0F}, user, raw);
    EXPECT_EQ(raw[13], 0x04);
    EXPECT_EQ(raw[15], 2);
    EXPECT_EQ(raw[18], 0x62);
    EXPECT_EQ(raw[22], 0x62);
    EXPECT_EQ(raw[19], 0x0F);
    EXPECT_TRUE(std::equal(user.begin(), user.end(), raw.begin() + 24));
    EXPECT_TRUE(dc::fs::check_cd_sector(raw));
    auto bad = raw;
    bad[2347] ^= 1;
    EXPECT_FALSE(dc::fs::check_cd_sector(bad));
    std::fill(bad.end() - 4, bad.end(), u8{0});
    EXPECT_TRUE(dc::fs::check_cd_sector(bad));
}

/// A BCD address and its number of frames.
TEST(CdSector, BcdAddress) {
    EXPECT_EQ(dc::fs::bcd_address(150 + 16), (dc::fs::BcdAddress{0, 0x02, 0x16}));
    EXPECT_EQ(dc::fs::bcd_address(99 * 4500 + 59 * 75 + 74), (dc::fs::BcdAddress{0x99, 0x59, 0x74}));
    for (const u32 frames : {0U, 74U, 75U, 4499U, 4500U, 123456U}) {
        EXPECT_EQ(dc::fs::frames_of(dc::fs::bcd_address(frames)), frames);
    }
}

/// The sink marks the record ends and writes whole raw sectors at the same block numbers.
TEST(CdSector, ModeTwoSink) {
    dc::fs::MemorySink raw(kRawSectorBytes);
    dc::fs::Mode2Form1Sink sink(raw, 100, {1, 3});
    EXPECT_EQ(sink.block_size(), kUserSectorBytes);
    std::vector<u8> data(4 * kUserSectorBytes, 0x5A);
    ASSERT_TRUE(sink.write(0, data).ok());
    ASSERT_EQ(raw.bytes().size(), 4U * kRawSectorBytes);
    for (usize s = 0; s < 4; ++s) {
        const std::span<const u8, kRawSectorBytes> sector(raw.bytes().data() + s * kRawSectorBytes, kRawSectorBytes);
        EXPECT_TRUE(dc::fs::check_cd_sector(sector));
        EXPECT_EQ(sector[18], s == 1 || s == 3 ? 0x89 : 0x08);
        EXPECT_EQ(sector[14], static_cast<u8>(0x25 + s));  // 250 + s = 00:03:25 + s
    }
    EXPECT_FALSE(sink.write(0, std::vector<u8>(100)).ok());
    dc::fs::MemorySink cooked(2048);
    dc::fs::Mode2Form1Sink wrong(cooked, 0, {});
    EXPECT_FALSE(wrong.write(0, data).ok());
}

/// An XA volume has "CD-XA001" and the XA field in each record, and plan gives the same places as build.
TEST(CdSector, XaVolume) {
    dc::fs::IsoBuilder builder;
    const dc::fs::DateTime date{2026, 12, 12, 10, 0, 0, 0};
    ASSERT_TRUE(builder.add_file("/A/B.TXT", 3000, date, dc::fs::bytes_reader(std::vector<u8>(3000, 1))).ok());
    ASSERT_TRUE(builder.add_file("/C.TXT", 10, date, dc::fs::bytes_reader(std::vector<u8>(10, 2))).ok());
    dc::fs::IsoBuildOptions options;
    options.level = 1;
    options.joliet = false;
    options.xa = true;
    auto plan = builder.plan(options);
    ASSERT_TRUE(plan.ok());
    dc::fs::MemorySink sink(2048);
    auto built = builder.build(sink, options);
    ASSERT_TRUE(built.ok());
    EXPECT_EQ(plan.value().blocks, built.value().blocks);
    EXPECT_EQ(plan.value().record_ends, built.value().record_ends);
    ASSERT_EQ(built.value().file_blocks.size(), 2U);
    EXPECT_EQ(built.value().file_blocks[0].path, "/A/B.TXT");
    EXPECT_EQ(built.value().file_blocks[1].path, "/C.TXT");
    const auto& bytes = sink.bytes();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(bytes.data()) + 16 * 2048 + 1024, 8), "CD-XA001");
    // Record ends: the terminator (17), the folders, and the last block of each file.
    const auto& ends = built.value().record_ends;
    EXPECT_EQ(ends.front(), 17U);
    const u64 b = built.value().file_blocks[0].block;
    EXPECT_NE(std::find(ends.begin(), ends.end(), b + 1), ends.end());
    EXPECT_EQ(std::find(ends.begin(), ends.end(), b), ends.end());
    // The root folder: "." has the folder attributes 0x8D55 and "XA" at the end of the record.
    const u32 root =
        static_cast<u32>(bytes[16 * 2048 + 156 + 2]) | (static_cast<u32>(bytes[16 * 2048 + 156 + 3]) << 8U);
    const u8* dot = bytes.data() + static_cast<usize>(root) * 2048;
    ASSERT_EQ(dot[0], 48);
    EXPECT_EQ(dot[34 + 4], 0x8D);
    EXPECT_EQ(dot[34 + 5], 0x55);
    EXPECT_EQ(dot[34 + 6], 'X');
    EXPECT_EQ(dot[34 + 7], 'A');
    // The XA volume reads back.
    dc::fs::IsoBuildOptions plain = options;
    plain.xa = false;
    auto plain_plan = builder.plan(plain);
    ASSERT_TRUE(plain_plan.ok());
    EXPECT_EQ(plain_plan.value().blocks, built.value().blocks);
}

/// Placed files get their directory records with the XA attributes, and the builder writes no data for them.
TEST(CdSector, PlacedFiles) {
    dc::fs::IsoBuilder builder;
    const dc::fs::DateTime date{2026, 12, 12, 10, 0, 0, 0};
    ASSERT_TRUE(builder.add_placed_file("/INFO.VCD", date, {150, 2048, false, 0}).ok());
    ASSERT_TRUE(builder.add_placed_file("/AVSEQ01.DAT", date, {450, 2048 * 500, true, 1}).ok());
    EXPECT_FALSE(builder.add_placed_file("/INFO.VCD", date, {150, 2048, false, 0}).ok());
    dc::fs::IsoBuildOptions options;
    options.level = 1;
    options.joliet = false;
    options.xa = true;
    options.volume_blocks = 300;
    dc::fs::MemorySink sink(2048);
    auto built = builder.build(sink, options);
    ASSERT_TRUE(built.ok()) << built.error().message;
    const auto& bytes = sink.bytes();
    EXPECT_LT(bytes.size() / 2048, 30U);
    EXPECT_EQ(dc::endian::le32(bytes.data() + 16 * 2048 + 80), 300U);
    // The third record of the root folder is AVSEQ01.DAT.
    const u8* root = bytes.data() + static_cast<usize>(dc::endian::le32(bytes.data() + 16 * 2048 + 158)) * 2048;
    const u8* video = root + root[0] + root[root[0]];
    EXPECT_EQ(dc::endian::le32(video + 2), 450U);
    EXPECT_EQ(dc::endian::le32(video + 10), 2048U * 500U);
    const u8* xa = video + video[0] - 14;
    EXPECT_EQ(dc::endian::be16(xa + 4), 0x1555);
    EXPECT_EQ(xa[8], 1);
    const u8* info = video + video[0];
    EXPECT_EQ(dc::endian::le32(info + 2), 150U);
    EXPECT_EQ(dc::endian::be16(info + info[0] - 14 + 4), 0x0D55);
    // A place on the folders is an error.
    dc::fs::IsoBuilder wrong;
    ASSERT_TRUE(wrong.add_placed_file("/A.BIN", date, {17, 2048, false, 0}).ok());
    EXPECT_FALSE(wrong.build(sink, options).ok());
}

#ifdef DC_PHOTO_CD_VECTORS

/// Each sector of the clean-room disc image is made again byte for byte from its user data and subheader.
TEST(CdSector, RebuildsEachSectorOfTheVectorDisc) {
    const auto path = std::filesystem::path(DC_PHOTO_CD_VECTORS) / "DISC.BIN.gz";
    gzFile file = gzopen(path.string().c_str(), "rb");
    ASSERT_NE(file, nullptr);
    std::array<u8, kRawSectorBytes> in{};
    std::array<u8, kRawSectorBytes> out{};
    u32 sector = 0;
    while (gzread(file, in.data(), kRawSectorBytes) == static_cast<int>(kRawSectorBytes)) {
        ASSERT_TRUE(dc::fs::check_cd_sector(in)) << sector;
        const dc::fs::XaSubheader sub{in[16], in[17], in[18], in[19]};
        dc::fs::encode_mode2_form1_sector(sector, sub, std::span<const u8, kUserSectorBytes>(in.data() + 24, 2048),
                                          out);
        ASSERT_EQ(in, out) << sector;
        ++sector;
    }
    gzclose(file);
    EXPECT_EQ(sector, 2210U);
}

#endif

}  // namespace
