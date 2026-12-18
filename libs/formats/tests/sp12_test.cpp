// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/sp12.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "sp12_writer.hpp"

namespace dc::formats {
namespace {

/// Writes a 16-bit little-endian value.
void put16(std::vector<u8>& b, usize at, u32 v) {
    b[at] = static_cast<u8>(v);
    b[at + 1] = static_cast<u8>(v >> 8U);
}

/// Writes the 12-bit value of sample i of the data.
void put_sample(std::vector<u8>& stream, u64 i, u16 v) {
    const usize at = 1280 + static_cast<usize>(i / 2) * 3;
    if (i % 2 == 0) {
        stream[at] = static_cast<u8>(v >> 4U);
        stream[at + 2] = static_cast<u8>((stream[at + 2] & 0xF0U) | (v & 0x0FU));
    } else {
        stream[at + 1] = static_cast<u8>(v >> 4U);
        stream[at + 2] = static_cast<u8>((stream[at + 2] & 0x0FU) | ((v & 0x0FU) << 4U));
    }
}

/// Gives a test value for sample i of a sound.
u16 value(usize sound, usize i) {
    return static_cast<u16>((sound * 977 + i * 31) % 4096);
}

/// The stream of a test disk: sounds 1 and 3 in bank 0, sounds 2 and 4 in bank 1, sounds 5 to 8 empty.
struct TestDisk {
    std::vector<u8> stream;       ///< The stream.
    std::array<u64, 8> offset{};  ///< The first data sample of each sound.
    std::array<u32, 8> length{};  ///< The length of each sound.
};

/// Makes the test disk. Bank 1 ends at 1000 and has old data after its last sound; bank 0 ends at 900.
TestDisk test_disk() {
    TestDisk d;
    d.stream.assign((683 - 19) * 256, 0x11);  // The sectors of all tracks but track 18.
    const std::array<u8, 8> bank{0, 1, 0, 1, 0, 0, 0, 0};
    const std::array<u32, 8> start{0, 0, 400, 300, 0, 0, 0, 0};
    d.length = {400, 300, 500, 600, 0, 0, 0, 0};
    put16(d.stream, 0x189, 900);
    put16(d.stream, 0x18B, 1000);
    const u64 bank0 = 6 + (1000 / 256 + 2) * 256;
    for (usize k = 0; k < 8; ++k) {
        put16(d.stream, 0x161 + k * 4, start[k]);
        put16(d.stream, 0x163 + k * 4, d.length[k]);
        const usize r = 0x27F + k * 10;
        d.stream[r] = 0x1A;
        d.stream[r + 1] = static_cast<u8>(d.length[k] == 0 ? 0x80 : 0x86 | bank[k]);
        d.stream[r + 8] = 0xFD;
        d.stream[r + 9] = 0xFF;
        d.offset[k] = (bank[k] == 1 ? 6 : bank0) + start[k];
        for (usize i = 0; i < d.length[k]; ++i) {
            put_sample(d.stream, d.offset[k] + i, value(k, i));
        }
    }
    return d;
}

/// Puts the sectors of a disk in the SP-12 order and back: the stream skips track 18 and keeps the bytes.
TEST(Sp12, OrdersTheSectors) {
    std::vector<u8> stream(683 * 256 - 19 * 256);
    for (usize i = 0; i < stream.size(); ++i) {
        stream[i] = static_cast<u8>(i / 256 * 7 + i);
    }
    const auto image = make_sp12_image(stream);
    auto back = sp12_stream(image);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), stream);
    // Track 1: sector 0, then 12, then 3 (24 - 21), then 15.
    EXPECT_EQ(image[12 * 256], stream[256]);
    EXPECT_EQ(image[3 * 256], stream[512]);
    EXPECT_FALSE(sp12_stream(std::vector<u8>(1000)).ok());
}

/// Reads the sounds of both banks with their places and their 12-bit values as stored.
TEST(Sp12, ReadsTheSoundsOfBothBanks) {
    const TestDisk d = test_disk();
    const auto image = make_sp12_image(d.stream);
    ASSERT_TRUE(has_sp12_disk(image));
    auto disk = open_sp12_disk(image);
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    const SampleBank& bank = disk.value();
    EXPECT_EQ(bank.format_name(), "E-mu SP-12 disk");
    ASSERT_EQ(bank.samples().size(), 4U);
    EXPECT_EQ(bank.samples()[2].name, "Sound 3");
    EXPECT_EQ(bank.samples()[2].number, 3U);
    EXPECT_EQ(bank.samples()[2].info.frames, 500U);
    EXPECT_EQ(bank.samples()[2].info.sample_rate, kSp12SampleRate);
    for (usize n = 0; n < 4; ++n) {
        EXPECT_EQ(disk.value().sounds()[n].offset, d.offset[n]);
        auto raw = disk.value().raw(n);
        ASSERT_TRUE(raw.ok());
        ASSERT_EQ(raw.value().size(), d.length[n]);
        for (usize i = 0; i < d.length[n]; ++i) {
            ASSERT_EQ(raw.value()[i], value(n, i)) << "sound " << n << " sample " << i;
        }
    }
    auto pcm = bank.decode(1);
    ASSERT_TRUE(pcm.ok());
    EXPECT_EQ(pcm.value().channels, 1U);
    EXPECT_EQ(pcm.value().frames(), 300U);
    EXPECT_EQ(float_to_int(pcm.value().samples[5], 12), static_cast<s32>(value(1, 5)) - 2048);
    EXPECT_FALSE(bank.decode(4).ok());
}

/// Refuses a table that goes past its bank, a bad record and a disk that is not from an SP-12.
TEST(Sp12, RefusesOtherDisks) {
    TestDisk d = test_disk();
    put16(d.stream, 0x163 + 2 * 4, 501);  // Sound 3 ends at 901: past the end of bank 0.
    EXPECT_FALSE(open_sp12_disk(make_sp12_image(d.stream)).ok());
    d = test_disk();
    d.stream[0x27F + 3 * 10 + 9] = 0;
    EXPECT_FALSE(open_sp12_disk(make_sp12_image(d.stream)).ok());
    EXPECT_FALSE(has_sp12_disk(std::vector<u8>(kSp12DiskBytes, 0)));
}

/// Reads the SP-12 disks in the folder of DC_SP12_DIR when it is set. The disks are not in the repository; the
/// requester supplied them for the black-box study.
TEST(Sp12, ReadsRealDisksWhenGiven) {
    const char* dir = std::getenv("DC_SP12_DIR");
    if (dir == nullptr) {
        GTEST_SKIP() << "DC_SP12_DIR is not set";
    }
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        std::ifstream f(e.path(), std::ios::binary);
        const std::vector<u8> image((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        auto disk = open_sp12_disk(image);
        ASSERT_TRUE(disk.ok()) << e.path() << ": " << disk.error().message;
        EXPECT_FALSE(disk.value().samples().empty()) << e.path();
    }
}

}  // namespace
}  // namespace dc::formats
