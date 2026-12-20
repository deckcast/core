// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/mmc.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <vector>

namespace dc::cd {
namespace {

/// Gives the used bytes of a CDB as a vector, for comparisons.
std::vector<u8> bytes(const Cdb& cdb) {
    const auto view = cdb.view();
    return {view.begin(), view.end()};
}

/// The simple commands have their operation codes and lengths.
TEST(Mmc, SimpleCommands) {
    EXPECT_EQ(bytes(test_unit_ready_cdb()), (std::vector<u8>{0, 0, 0, 0, 0, 0}));
    EXPECT_EQ(bytes(inquiry_cdb()), (std::vector<u8>{0x12, 0, 0, 0, 96, 0}));
    EXPECT_EQ(bytes(request_sense_cdb()), (std::vector<u8>{0x03, 0, 0, 0, 18, 0}));
    EXPECT_EQ(bytes(eject_cdb(true)), (std::vector<u8>{0x1B, 0, 0, 0, 0x02, 0}));
    EXPECT_EQ(bytes(eject_cdb(false)), (std::vector<u8>{0x1B, 0, 0, 0, 0x03, 0}));
    EXPECT_EQ(bytes(set_cd_speed_cdb(0x0B10)), (std::vector<u8>{0xBB, 0, 0x0B, 0x10, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0}));
    EXPECT_EQ(bytes(set_cd_speed_cdb(0x02C1, 0xFFFF, Rotation::cav)),
              (std::vector<u8>{0xBB, 1, 0x02, 0xC1, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0}));
}

/// READ TOC puts the format, the MSF bit, the track and the length in their fields.
TEST(Mmc, ReadToc) {
    EXPECT_EQ(bytes(read_toc_cdb(TocFormat::toc, false, 1, 804)),
              (std::vector<u8>{0x43, 0, 0, 0, 0, 0, 1, 0x03, 0x24, 0}));
    EXPECT_EQ(bytes(read_toc_cdb(TocFormat::full_toc, true, 1, 0xFFFF)),
              (std::vector<u8>{0x43, 0x02, 0x02, 0, 0, 0, 1, 0xFF, 0xFF, 0}));
    EXPECT_EQ(read_toc_cdb(TocFormat::cd_text, false, 0, 4).bytes[2], 0x05);
}

/// READ CD asks for CD-DA user data, with the C2 and sub-channel options.
TEST(Mmc, ReadCd) {
    EXPECT_EQ(bytes(read_cd_cdb(0x12345, 26)),
              (std::vector<u8>{0xBE, 0x04, 0, 0x01, 0x23, 0x45, 0, 0, 26, 0x10, 0, 0}));
    const Cdb c2 = read_cd_cdb(0, 1, C2Mode::pointers, SubchannelMode::q);
    EXPECT_EQ(c2.bytes[9], 0x12);
    EXPECT_EQ(c2.bytes[10], 0x02);
    const Cdb block = read_cd_cdb(-150, 1, C2Mode::pointers_and_block, SubchannelMode::raw);
    EXPECT_EQ(block.bytes[2], 0xFF);  // A negative LBA is sent in two's complement.
    EXPECT_EQ(block.bytes[5], 0x6A);
    EXPECT_EQ(block.bytes[9], 0x14);
    EXPECT_EQ(block.bytes[10], 0x01);
    EXPECT_EQ(read_cd_cdb(0, 1, C2Mode::none, SubchannelMode::rw).bytes[10], 0x04);
}

/// Checks the raw read: all sector types, all fields of the sector, and the sub-channel selection.
TEST(Mmc, BuildsRawReadCd) {
    EXPECT_EQ(bytes(read_cd_raw_cdb(16, 2, SubchannelMode::raw)),
              (std::vector<u8>{0xBE, 0x00, 0, 0, 0, 16, 0, 0, 2, 0xF8, 0x01, 0}));
    EXPECT_EQ(read_cd_raw_cdb(0, 1).bytes[10], 0x00);
}

/// The sector size adds the C2 and sub-channel bytes.
TEST(Mmc, SectorSizes) {
    EXPECT_EQ(read_cd_sector_size(C2Mode::none, SubchannelMode::none), 2352U);
    EXPECT_EQ(read_cd_sector_size(C2Mode::pointers, SubchannelMode::none), 2646U);
    EXPECT_EQ(read_cd_sector_size(C2Mode::pointers_and_block, SubchannelMode::q), 2664U);
    EXPECT_EQ(read_cd_sector_size(C2Mode::none, SubchannelMode::raw), 2448U);
    EXPECT_EQ(read_cd_sector_size(C2Mode::none, SubchannelMode::rw), 2448U);
}

/// INQUIRY gives the vendor, product and revision without the spaces at the end.
TEST(Mmc, ParsesInquiry) {
    std::vector<u8> data(36, ' ');
    data[0] = 0x05;
    std::memcpy(&data[8], "VENDOR  ", 8);
    std::memcpy(&data[16], "CD-RW DRIVE X   ", 16);
    std::memcpy(&data[32], "1.0 ", 4);
    const auto id = parse_inquiry(data);
    ASSERT_TRUE(id.ok());
    EXPECT_EQ(id.value().device_type, 5);
    EXPECT_EQ(id.value().vendor, "VENDOR");
    EXPECT_EQ(id.value().product, "CD-RW DRIVE X");
    EXPECT_EQ(id.value().revision, "1.0");
    EXPECT_FALSE(parse_inquiry(std::vector<u8>(20)).ok());
}

/// Fixed and descriptor sense data give the key, ASC and ASCQ.
TEST(Mmc, ParsesSense) {
    std::vector<u8> fixed(18);
    fixed[0] = 0x70;
    fixed[2] = 0x03;  // Medium error.
    fixed[12] = 0x11;
    fixed[13] = 0x05;
    const auto sense = parse_sense(fixed);
    ASSERT_TRUE(sense.ok());
    EXPECT_EQ(sense.value().key, 3);
    EXPECT_EQ(sense.value().asc, 0x11);
    EXPECT_EQ(sense.value().ascq, 0x05);
    EXPECT_TRUE(sense.value().is_error());
    EXPECT_STREQ(sense_key_name(3), "medium error");

    const std::vector<u8> descriptor{0x72, 0x01, 0x17, 0x01};
    ASSERT_TRUE(parse_sense(descriptor).ok());
    EXPECT_FALSE(parse_sense(descriptor).value().is_error());  // Recovered error.
    EXPECT_FALSE(parse_sense(std::vector<u8>{0x10, 0, 0}).ok());
    EXPECT_STREQ(sense_key_name(99), "unknown");
}

/// MSF 00:02:00 is LBA 0.
TEST(Mmc, MsfToLba) {
    static_assert(msf_to_lba(0, 2, 0) == 0);
    EXPECT_EQ(msf_to_lba(0, 0, 0), -150);
    EXPECT_EQ(msf_to_lba(1, 0, 0), 4350);
    EXPECT_EQ(msf_to_lba(21, 12, 62), 95312);
}

}  // namespace
}  // namespace dc::cd
