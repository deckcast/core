// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/cdi.hpp>

#include <gtest/gtest.h>

#include <array>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives a date for the tests.
DateTime test_date() {
    return DateTime{2026, 12, 12, 12, 0, 0, 0};
}

/// Gives bytes with the pattern (i × mul + add) mod 256.
std::vector<u8> pattern(usize n, u32 mul, u32 add) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(i * mul + add);
    }
    return v;
}

/// Formats bytes as lower-case hexadecimal.
std::string hex(const u8* p, usize n) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    for (usize i = 0; i < n; ++i) {
        s += digits[p[i] >> 4];
        s += digits[p[i] & 15];
    }
    return s;
}

// The expected bytes come from the reference script cdi-vectors/cdi_sector.py, whose EDC and ECC
// agree with every sector of a real 1995 CD-i disc image.

/// Checks a Form 1 sector against the reference bytes.
TEST(CdiSector, Form1MatchesReference) {
    std::array<u8, kCdiRawSector> s{};
    const auto data = pattern(2048, 7, 3);
    cdi_encode_sector(100, CdiSubheader{1, 2, cdi_submode::data, 0}, data, s);
    EXPECT_EQ(hex(&s[12], 12), "000325020102080001020800");
    EXPECT_EQ(hex(&s[2072], 4), "c9a8ff6b");
    EXPECT_EQ(hex(&s[2076], 8), "7e5cc75ed2536581");
    EXPECT_EQ(hex(&s[2344], 8), "09f13a2bdbb421a9");
    EXPECT_EQ(cdi_check_sector(100, s), CdiSectorState::ok);
}

/// Checks a Form 2 sector at one minute against the reference bytes.
TEST(CdiSector, Form2MatchesReference) {
    std::array<u8, kCdiRawSector> s{};
    const auto data = pattern(2324, 5, 1);
    cdi_encode_sector(4500, CdiSubheader{3, 1, 0x64, 0x05}, data, s);
    EXPECT_EQ(hex(&s[12], 4), "01020002");
    EXPECT_EQ(hex(&s[2348], 4), "ad223adc");
    EXPECT_EQ(cdi_check_sector(4500, s), CdiSectorState::ok);
    EXPECT_TRUE(cdi_subheader(s).form2());
}

/// Checks that the sector check finds each kind of damage.
TEST(CdiSector, CheckFindsDamage) {
    std::array<u8, kCdiRawSector> s{};
    cdi_encode_sector(20, CdiSubheader{0, 0, cdi_submode::data, 0}, pattern(2048, 3, 9), s);
    EXPECT_EQ(cdi_check_sector(21, s), CdiSectorState::bad_address);
    auto t = s;
    t[3] = 0;
    EXPECT_EQ(cdi_check_sector(20, t), CdiSectorState::bad_sync);
    t = s;
    t[22] ^= 1;
    EXPECT_EQ(cdi_check_sector(20, t), CdiSectorState::bad_subheader);
    t = s;
    t[500] ^= 0x40;
    EXPECT_EQ(cdi_check_sector(20, t), CdiSectorState::bad_edc);
    t = s;
    t[2300] ^= 1;
    EXPECT_EQ(cdi_check_sector(20, t), CdiSectorState::bad_ecc);
    // The ECC treats the header as zero, so a sector moved to another address keeps its parity.
    std::array<u8, kCdiRawSector> a{};
    std::array<u8, kCdiRawSector> b{};
    cdi_encode_sector(1, CdiSubheader{0, 0, cdi_submode::data, 0}, pattern(2048, 1, 0), a);
    cdi_encode_sector(99999, CdiSubheader{0, 0, cdi_submode::data, 0}, pattern(2048, 1, 0), b);
    EXPECT_EQ(hex(&a[2076], 276), hex(&b[2076], 276));
}

/// Checks the file name rules.
TEST(CdiBuilder, NameRules) {
    EXPECT_TRUE(CdiBuilder::valid_name("cdi_app"));
    EXPECT_TRUE(CdiBuilder::valid_name("$Ship.Dir"));
    EXPECT_TRUE(CdiBuilder::valid_name(".login"));
    EXPECT_FALSE(CdiBuilder::valid_name("Max*min"));
    EXPECT_FALSE(CdiBuilder::valid_name("open orders"));
    EXPECT_FALSE(CdiBuilder::valid_name("this.name.obviously.has.more.than.28"));
    EXPECT_FALSE(CdiBuilder::valid_name("..."));
    EXPECT_FALSE(CdiBuilder::valid_name(""));
}

/// The test title: two folders, a program, a text file and a real-time file of 40 sectors.
struct TestTitle {
    std::vector<u8> image;    ///< The BIN image.
    CdiBuildResult result;    ///< The build result.
    std::vector<u8> text;     ///< The text file.
    std::vector<u8> program;  ///< The program file (3 blocks and a part).
};

/// Builds the test title.
TestTitle build_title(u32 tail_messages = 0) {
    TestTitle t;
    t.text = std::vector<u8>{'h', 'e', 'l', 'l', 'o', '\n'};
    t.program = pattern(3 * 2048 + 100, 11, 5);
    CdiBuilder b;
    EXPECT_TRUE(b.add_file("/author", t.text.size(), test_date(), bytes_reader(t.text)).ok());
    EXPECT_TRUE(b.add_file("/CMDS/cdi_demo", t.program.size(), test_date(), bytes_reader(t.program),
                           cdi_attr::read_all | cdi_attr::exec_all)
                    .ok());
    EXPECT_TRUE(b.add_folder("/DATA/PICS", test_date()).ok());
    CdiRealtimeFile rt;
    for (u32 i = 0; i < 40; ++i) {
        if (i % 16 == 1) {
            rt.subheaders.push_back(
                CdiSubheader{0, 0, cdi_submode::realtime | cdi_submode::form2 | cdi_submode::audio, 0x04});
            rt.data.push_back(pattern(2304, i + 1, 0));
        } else if (i == 0) {
            rt.subheaders.push_back(CdiSubheader{0, 0, cdi_submode::realtime | cdi_submode::data, 0});
            rt.data.push_back(pattern(2048, 1, 1));
        } else {
            rt.subheaders.push_back(
                CdiSubheader{0, 0, cdi_submode::realtime | cdi_submode::form2 | cdi_submode::video, 0x05});
            rt.data.push_back(pattern(2324, i, 2));
        }
    }
    EXPECT_TRUE(b.add_realtime_file("/DATA/demo.rtf", rt, 1, test_date()).ok());
    CdiBuildOptions o;
    o.header = default_header("DeckCast Dub test", "DUB_CDI_TEST", test_date());
    o.application = "CMDS/cdi_demo";
    o.tail_message_blocks = tail_messages;
    MemorySink sink(kCdiRawSector);
    auto r = b.build(sink, o);
    EXPECT_TRUE(r.ok());
    t.result = r.value();
    t.image = sink.take();
    return t;
}

/// Checks the layout and every sector of a built title.
TEST(CdiBuilder, BuildsValidTrack) {
    const auto t = build_title();
    ASSERT_EQ(t.image.size(), static_cast<usize>(t.result.blocks) * kCdiRawSector);
    EXPECT_EQ(t.result.files, 3U);
    EXPECT_EQ(t.result.folders, 3U);
    for (u32 i = 0; i < t.result.blocks; ++i) {
        std::span<const u8, kCdiRawSector> s(t.image.data() + static_cast<usize>(i) * kCdiRawSector, kCdiRawSector);
        ASSERT_EQ(cdi_check_sector(i, s), CdiSectorState::ok) << "block " << i;
        if (i < 16 || (i >= 18 && i < 18 + kCdiMessageSectors)) {
            ASSERT_EQ(cdi_subheader(s), kCdiMessage) << "block " << i;
        }
    }
    MemorySource source(t.image, kCdiRawSector);
    EXPECT_TRUE(has_cdi(source));
}

/// Checks that the reader gives back the label, the folders and the files.
TEST(CdiReader, ReadsBuiltTitle) {
    const auto t = build_title();
    MemorySource source(t.image, kCdiRawSector);
    auto v = open_cdi(source);
    ASSERT_TRUE(v.ok()) << v.error().message;
    auto& vol = v.value();
    const auto& l = vol.label();
    EXPECT_EQ(l.system, "CD-RTOS");
    EXPECT_EQ(l.volume, "DUB_CDI_TEST");
    EXPECT_EQ(l.application, "CMDS/cdi_demo");
    EXPECT_EQ(l.preparer, "DeckCast Dub test");
    EXPECT_EQ(l.created.year, 2026);
    EXPECT_EQ(l.created.day, 12);
    EXPECT_FALSE(l.expires.valid());
    EXPECT_EQ(l.label_blocks, 2U);
    EXPECT_EQ(l.path_table_block, kCdiLabelBlock + 2 + kCdiMessageSectors);
    EXPECT_EQ(l.volume_blocks, t.result.volume_blocks);
    const std::vector<std::string> folders{"/", "/CMDS", "/DATA", "/DATA/PICS"};
    EXPECT_EQ(vol.folders(), folders);

    auto author = vol.find("/author");
    ASSERT_TRUE(author.ok());
    EXPECT_EQ(vol.read(author.value()).value(), t.text);
    auto prog = vol.find("/CMDS/cdi_demo");
    ASSERT_TRUE(prog.ok());
    EXPECT_EQ(prog.value().attributes, cdi_attr::read_all | cdi_attr::exec_all);
    EXPECT_EQ(prog.value().modified, test_date());
    EXPECT_EQ(vol.read(prog.value()).value(), t.program);

    auto rtf = vol.find("/DATA/demo.rtf");
    ASSERT_TRUE(rtf.ok());
    EXPECT_EQ(rtf.value().file_number, 1);
    EXPECT_EQ(rtf.value().size, 40U * 2048U);
    auto sectors = vol.read_sectors(rtf.value());
    ASSERT_TRUE(sectors.ok());
    ASSERT_EQ(sectors.value().size(), 40U);
    EXPECT_EQ(sectors.value()[1].sub.coding, 0x04);
    EXPECT_EQ(sectors.value()[1].sub.file, 1);
    EXPECT_EQ(std::vector<u8>(sectors.value()[1].data.begin(), sectors.value()[1].data.begin() + 2304),
              pattern(2304, 2, 0));
    EXPECT_EQ(sectors.value().back().sub.submode & 0x81, 0x81);
    EXPECT_EQ(sectors.value()[5].data, pattern(2324, 5, 2));

    std::vector<std::string> seen;
    ASSERT_TRUE(vol.walk([&](const std::string& p, const CdiEntry&) {
                       seen.push_back(p);
                       return true;
                   })
                    .ok());
    EXPECT_EQ(seen.size(), 6U);
    EXPECT_FALSE(vol.damaged());
    EXPECT_FALSE(vol.find("/nothing").ok());
}

/// Checks that the message sectors come right before the end when CD-DA tracks follow.
TEST(CdiBuilder, TailMessagesEndTheTrack) {
    const auto t = build_title(2250);
    const u32 n = t.result.blocks;
    ASSERT_GE(n, 2250U + t.result.volume_blocks);
    for (u32 i = n - 2250; i < n; ++i) {
        std::span<const u8, kCdiRawSector> s(t.image.data() + static_cast<usize>(i) * kCdiRawSector, kCdiRawSector);
        ASSERT_EQ(cdi_subheader(s), kCdiMessage);
    }
}

/// Changes random bytes of the label, path table and folders: the reader must not crash or loop.
TEST(CdiReader, SurvivesDamage) {
    const auto t = build_title();
    std::mt19937 rng(1234);
    const usize first = 16 * kCdiRawSector;
    const usize last = static_cast<usize>(t.result.volume_blocks) * kCdiRawSector;
    for (int round = 0; round < 400; ++round) {
        auto img = t.image;
        for (int k = 0; k < 8; ++k) {
            usize at = first + rng() % (last - first);
            if (round % 2 == 0) {
                at = (16 + rng() % 2) * kCdiRawSector + 24 + rng() % 200;  // the label fields
            }
            img[at] = static_cast<u8>(rng());
        }
        MemorySource source(img, kCdiRawSector);
        auto v = open_cdi(source);
        if (!v.ok()) {
            continue;
        }
        (void)v.value().walk([&](const std::string&, const CdiEntry& e) {
            (void)v.value().read_sectors(e);
            return true;
        });
    }
}

}  // namespace
}  // namespace dc::fs
