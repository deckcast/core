// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/msa.hpp>

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/fat_reader.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

namespace dc::fs {
namespace {

/// Makes a 720 KB image (80 tracks, 2 sides, 9 sectors) with a file, then gives it an Atari ST boot sector: a
/// 68000 branch, no 0x55AA signature and a serial number.
std::vector<u8> atari_image() {
    auto bytes = make_floppy_image(*find_floppy_format("720 KB"), {"ATARI"});
    EXPECT_TRUE(bytes.ok());
    auto image = FatImage::open(std::move(bytes).value());
    EXPECT_TRUE(image.ok());
    std::vector<u8> data(3000);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i % 7 == 0 ? 0xE5 : i / 100);
    }
    EXPECT_TRUE(image.value().add_file("/DEGAS.PI1", data).ok());
    auto out = image.value().take();
    out[0] = 0x60;
    out[1] = 0x1C;
    for (usize i = 2; i < 11; ++i) {
        out[i] = static_cast<u8>(i == 8 ? 0x12 : i == 9 ? 0x34 : i == 10 ? 0x56 : 'L');
    }
    std::fill(out.begin() + 0x1E, out.begin() + 512, u8{0});
    return out;
}

/// Encodes the runs as ST-to-MSA describes them: a run of six 0xAA bytes is E5 AA 00 06, and one 0xE5 byte is
/// E5 E5 00 01.
TEST(Msa, EncodesRunsAsDescribed) {
    std::vector<u8> track(512, 0x00);
    track[0] = 0x11;
    track[1] = 0xE5;
    std::fill(track.begin() + 2, track.begin() + 8, u8{0xAA});
    auto msa = encode_msa(track, 1, 1);
    ASSERT_TRUE(msa.ok()) << msa.error().message;
    const std::vector<u8> expected{0x0E, 0x0F, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // header
                                   0x00, 0x0D,                                                  // block length
                                   0x11, 0xE5, 0xE5, 0x00, 0x01, 0xE5, 0xAA, 0x00, 0x06,        // data
                                   0xE5, 0x00, 0x01, 0xF8};
    EXPECT_EQ(msa.value(), expected);
    auto back = decode_msa(msa.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().image, track);
}

/// Keeps a track that does not get smaller as it is, and decodes it.
TEST(Msa, StoresATrackThatDoesNotShrink) {
    std::vector<u8> track(1024);
    for (usize i = 0; i < track.size(); ++i) {
        track[i] = static_cast<u8>((i * 37 + 11) % 229);
    }
    auto msa = encode_msa(track, 2, 1);
    ASSERT_TRUE(msa.ok());
    ASSERT_EQ(msa.value().size(), 10u + 2u + 1024u);
    EXPECT_EQ(msa.value()[10], 0x04);
    EXPECT_EQ(msa.value()[11], 0x00);
    auto back = decode_msa(msa.value());
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(back.value().image, track);
}

/// Encodes a whole Atari ST image, decodes it, and opens its FAT volume with the Atari boot sector.
TEST(Msa, RoundTripsAnAtariImageAndOpensItsFiles) {
    const auto image = atari_image();
    EXPECT_TRUE(is_atari_boot_sector(image));
    EXPECT_FALSE(atari_boot_executable(image));
    auto geometry = floppy_geometry(image);
    ASSERT_TRUE(geometry.ok()) << geometry.error().message;
    EXPECT_EQ(geometry.value().first, 9u);
    EXPECT_EQ(geometry.value().second, 2u);
    auto msa = encode_msa(image, 9, 2);
    ASSERT_TRUE(msa.ok());
    EXPECT_LT(msa.value().size(), image.size() / 10);
    EXPECT_TRUE(is_msa(msa.value()));
    auto disk = decode_msa(msa.value());
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_EQ(disk.value().sectors_per_track, 9u);
    EXPECT_EQ(disk.value().heads, 2u);
    EXPECT_EQ(disk.value().last_track, 79u);
    ASSERT_EQ(disk.value().image, image);

    MemorySource source(disk.value().image, 512);
    auto volume = open_fat(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto file = volume.value().find("/DEGAS.PI1");
    ASSERT_TRUE(file.ok()) << file.error().message;
    std::vector<u8> data(3000);
    auto read = volume.value().read(file.value(), 0, data);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value(), 3000u);
    EXPECT_EQ(data[7], 0xE5);
    EXPECT_EQ(data[2999], 29);
}

/// Writes bytes to a file.
void write_bytes(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Finds an MSA file by its header and opens it as blocks, and takes a plain .st file as a file of sectors.
TEST(Msa, OpensFiles) {
    const auto folder = std::filesystem::temp_directory_path() / "dc_msa_test";
    std::filesystem::create_directories(folder);
    const auto image = atari_image();
    write_bytes(folder / "disk.msa", encode_msa(image, 9, 2).value());
    write_bytes(folder / "disk.st", image);
    EXPECT_TRUE(is_msa_file(folder / "disk.msa"));
    EXPECT_FALSE(is_msa_file(folder / "disk.st"));
    EXPECT_FALSE(is_msa_file(folder / "none.msa"));
    auto source = open_msa_source(folder / "disk.msa");
    ASSERT_TRUE(source.ok()) << source.error().message;
    EXPECT_EQ(source.value()->block_count(), 1440u);
    EXPECT_EQ(detect_image_format(folder / "disk.st"), ImageFormat::iso);
    std::filesystem::remove_all(folder);
}

/// Tells a boot sector whose words add up to 0x1234 from another one.
TEST(Msa, ChecksTheAtariBootChecksum) {
    std::vector<u8> sector(512, 0);
    sector[0] = 0x60;
    sector[11] = 0x00;
    sector[12] = 0x02;
    sector[21] = 0xF9;
    EXPECT_TRUE(is_atari_boot_sector(sector));
    EXPECT_FALSE(atari_boot_executable(sector));
    u32 sum = 0;
    for (usize i = 0; i < 510; i += 2) {
        sum += static_cast<u32>((sector[i] << 8) | sector[i + 1]);
    }
    const u32 fix = (0x1234 - sum) & 0xFFFF;
    sector[510] = static_cast<u8>(fix >> 8);
    sector[511] = static_cast<u8>(fix);
    EXPECT_TRUE(atari_boot_executable(sector));
    sector[21] = 0x12;
    EXPECT_FALSE(is_atari_boot_sector(sector));
}

/// Refuses a bad mark, a bad geometry, a block past the end and a track that decodes to the wrong size.
TEST(Msa, RefusesDamagedFiles) {
    std::vector<u8> track(512, 0x00);
    auto msa = encode_msa(track, 1, 1).value();
    auto bad = msa;
    bad[1] = 0x0E;
    EXPECT_FALSE(decode_msa(bad).ok());
    EXPECT_FALSE(is_msa(bad));
    bad = msa;
    bad[5] = 2;  // three sides
    EXPECT_FALSE(decode_msa(bad).ok());
    bad = msa;
    bad.resize(bad.size() - 1);
    EXPECT_FALSE(decode_msa(bad).ok());
    bad = msa;
    bad[bad.size() - 1] = 0x01;  // the run gives 257 bytes, not 512
    bad[bad.size() - 2] = 0x01;
    auto short_track = decode_msa(bad);
    ASSERT_FALSE(short_track.ok());
    EXPECT_EQ(short_track.error().code, ErrorCode::parse);
    EXPECT_FALSE(encode_msa(std::vector<u8>(700), 1, 1).ok());
    EXPECT_FALSE(encode_msa(track, 1, 3).ok());
}

/// Decodes a file whose first track is not 0: the tracks before it are zeros.
TEST(Msa, ZerosTheTracksBeforeTheFirst) {
    std::vector<u8> msa{0x0E, 0x0F, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x04, 0xE5, 0x77, 0x02, 0x00};
    auto disk = decode_msa(msa);
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    ASSERT_EQ(disk.value().image.size(), 1024u);
    EXPECT_EQ(disk.value().image[0], 0x00);
    EXPECT_EQ(disk.value().image[511], 0x00);
    EXPECT_EQ(disk.value().image[512], 0x77);
    EXPECT_EQ(disk.value().first_track, 1u);
}

}  // namespace
}  // namespace dc::fs
