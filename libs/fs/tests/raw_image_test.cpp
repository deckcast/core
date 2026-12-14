// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/raw_image.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs {
namespace {

/// A folder for the files of one test, removed at the end.
class Folder {
public:
    /// Makes an empty folder with a name.
    explicit Folder(const std::string& name) : path_(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    /// Removes the folder.
    ~Folder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    /// Gives the path of a file in the folder.
    [[nodiscard]] std::filesystem::path operator/(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Writes text to a file.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

/// Gives the user data of a data sector of an LBA: a pattern of the LBA.
std::array<u8, kUserSectorBytes> user_data(s32 lba) {
    std::array<u8, kUserSectorBytes> user{};
    for (usize i = 0; i < user.size(); ++i) {
        user[i] = static_cast<u8>(i * 7 + static_cast<usize>(lba));
    }
    return user;
}

/// Gives a raw data sector of an LBA: Mode 1, or Mode 2 Form 1.
std::vector<u8> data_sector(s32 lba, bool mode2 = false) {
    const auto user = user_data(lba);
    std::vector<u8> raw(kRawSectorBytes);
    const auto out = std::span<u8, kRawSectorBytes>(raw.data(), kRawSectorBytes);
    if (mode2) {
        encode_mode2_form1_sector(static_cast<u32>(lba), XaSubheader{}, user, out);
    } else {
        encode_mode1_sector(static_cast<u32>(lba), user, out);
    }
    return raw;
}

/// Gives an audio sector of an LBA with a pattern.
std::vector<u8> audio_sector(s32 lba) {
    std::vector<u8> raw(kRawSectorBytes);
    for (usize i = 0; i < raw.size(); ++i) {
        raw[i] = static_cast<u8>(i * 13 + static_cast<usize>(lba) * 3);
    }
    return raw;
}

/// Appends bytes to a vector.
void append(std::vector<u8>& out, const std::vector<u8>& bytes) {
    out.insert(out.end(), bytes.begin(), bytes.end());
}

/// Gives a value in binary-coded decimal.
u8 bcd(int v) {
    return static_cast<u8>(((v / 10) << 4) | (v % 10));
}

/// Gives the packed sub-channel of a sector with a Q channel of ADR 1: the control, the track, the index and the
/// absolute time.
std::array<u8, kSubchannelBytes> packed_sub(s32 lba, int track, int index, u8 control) {
    std::array<u8, kSubchannelBytes> sub{};
    u8* q = sub.data() + 12;
    q[0] = static_cast<u8>((u32{control} << 4U) | 1U);
    q[1] = bcd(track);
    q[2] = bcd(index);
    const auto msf = lba_to_msf(lba);
    q[7] = bcd(msf[0]);
    q[8] = bcd(msf[1]);
    q[9] = bcd(msf[2]);
    const u16 crc = cd_crc16(std::span<const u8>(q, 10));
    q[10] = static_cast<u8>(crc >> 8U);
    q[11] = static_cast<u8>(crc & 0xFFU);
    return sub;
}

/// Reads one raw sector of an image.
std::vector<u8> read_sector(DiscImage& image, s32 lba) {
    std::vector<u8> raw(kRawSectorBytes);
    const auto r = image.read_raw(lba, 1, raw);
    EXPECT_TRUE(r) << (r ? "" : r.error().message);
    return raw;
}

/// A sync with a bad header is skipped; the next good sector is found.
TEST(RawImage, FindsTheSyncOfADataSector) {
    std::vector<u8> bytes(100, 0x55);
    // A sync with a header that is not valid (mode 7) is not a sector.
    const auto bad = data_sector(10);
    bytes.insert(bytes.end(), bad.begin(), bad.begin() + 16);
    bytes.back() = 7;
    bytes.insert(bytes.end(), 33, 0xFF);
    const usize good_at = bytes.size();
    append(bytes, data_sector(20));
    const auto found = find_cd_sync(bytes);
    ASSERT_TRUE(found);
    EXPECT_EQ(*found, good_at);
    EXPECT_FALSE(find_cd_sync(std::span<const u8>(bytes.data(), good_at)));
}

/// Data sectors give the LBA and mode of their header; audio gives kNoHeader.
TEST(RawImage, ClassifiesSectors) {
    std::vector<u8> bytes;
    append(bytes, data_sector(5));
    append(bytes, audio_sector(6));
    append(bytes, data_sector(7, true));
    std::vector<s32> lbas(3);
    std::vector<u8> modes(3);
    classify_raw_sectors(bytes, kRawSectorBytes, lbas, modes);
    EXPECT_EQ(lbas[0], 5);
    EXPECT_EQ(modes[0], 1);
    EXPECT_EQ(lbas[1], kNoHeader);
    EXPECT_EQ(modes[1], 0);
    EXPECT_EQ(lbas[2], 7);
    EXPECT_EQ(modes[2], 2);
}

/// A GDI image gives the single-density area as session 1 and the high-density area as session 2.
TEST(RawImage, OpensAGdiImageInTwoAreas) {
    Folder folder("dc_raw_gdi");
    std::vector<u8> t1;
    for (s32 lba = 0; lba < 300; ++lba) {
        append(t1, data_sector(lba));
    }
    std::vector<u8> t2;
    for (s32 lba = 450; lba < 750; ++lba) {
        append(t2, audio_sector(lba));
    }
    std::vector<u8> t3;
    for (s32 lba = kGdromHighDensityLba; lba < kGdromHighDensityLba + 400; ++lba) {
        append(t3, data_sector(lba));
    }
    write_file(folder / "track01.bin", t1);
    write_file(folder / "track 02.raw", t2);
    write_file(folder / "track03.bin", t3);
    write_text(folder / "disc.gdi",
               "3\r\n"
               "1 0 4 2352 track01.bin 0\r\n"
               "2 450 0 2352 \"track 02.raw\" 0\r\n"
               "3 45000 4 2352 track03.bin 0\r\n");
    EXPECT_EQ(detect_image_format(folder / "disc.gdi"), ImageFormat::gdi);
    auto image = open_disc_image(folder / "disc.gdi");
    ASSERT_TRUE(image) << image.error().message;
    auto& img = *image.value();
    const auto& l = img.layout();
    EXPECT_FALSE(l.estimated);
    ASSERT_EQ(l.sessions.size(), 2U);
    EXPECT_EQ(l.sessions[0].leadout, 750);
    EXPECT_EQ(l.sessions[1].leadout, kGdromHighDensityLba + 400);
    ASSERT_EQ(l.tracks.size(), 3U);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode1);
    EXPECT_EQ(l.tracks[1].mode, TrackMode::audio);
    EXPECT_EQ(l.tracks[1].pregap, 300);
    EXPECT_EQ(l.tracks[1].start, 450);
    EXPECT_EQ(l.tracks[2].session, 2);
    EXPECT_EQ(l.tracks[2].start, kGdromHighDensityLba);
    EXPECT_EQ(read_sector(img, 460), audio_sector(460));
    EXPECT_EQ(read_sector(img, kGdromHighDensityLba + 7), data_sector(kGdromHighDensityLba + 7));
    auto source = img.track_source(2);
    ASSERT_TRUE(source);
    std::vector<u8> block(kUserSectorBytes);
    ASSERT_TRUE(source.value()->read(3, 1, block));
    const auto user = user_data(kGdromHighDensityLba + 3);
    EXPECT_TRUE(std::equal(block.begin(), block.end(), user.begin()));
}

/// A GDI line with a sector size that is not 2352 or 2048 fails with parse.
TEST(RawImage, RejectsABadGdiLine) {
    Folder folder("dc_raw_gdi_bad");
    write_text(folder / "disc.gdi", "1\n1 0 4 2000 track01.bin 0\n");
    auto image = open_gdi_image(folder / "disc.gdi");
    ASSERT_FALSE(image);
    EXPECT_EQ(image.error().code, ErrorCode::parse);
}

/// A .tao file of Mode 2 sectors opens as one Mode 2 track.
TEST(RawImage, OpensATaoFileOfDataSectors) {
    Folder folder("dc_raw_tao");
    std::vector<u8> bytes;
    for (s32 lba = 0; lba < 200; ++lba) {
        append(bytes, data_sector(lba, true));
    }
    write_file(folder / "disc.tao", bytes);
    EXPECT_EQ(detect_image_format(folder / "disc.tao"), ImageFormat::raw);
    auto image = open_disc_image(folder / "disc.tao");
    ASSERT_TRUE(image) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.tracks.size(), 1U);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode2);
    EXPECT_EQ(l.tracks[0].end, 200);
    EXPECT_FALSE(image.value()->has_subchannel());
}

/// A .bin file without a CUE sheet gives a data track and an audio track.
TEST(RawImage, OpensAMixedModeBinWithoutCue) {
    Folder folder("dc_raw_bin");
    std::vector<u8> bytes;
    for (s32 lba = 0; lba < 300; ++lba) {
        append(bytes, data_sector(lba));
    }
    for (s32 lba = 300; lba < 1000; ++lba) {
        append(bytes, audio_sector(lba));
    }
    write_file(folder / "disc.bin", bytes);
    EXPECT_EQ(detect_image_format(folder / "disc.bin"), ImageFormat::raw);
    auto image = open_disc_image(folder / "disc.bin");
    ASSERT_TRUE(image) << image.error().message;
    auto& img = *image.value();
    const auto& l = img.layout();
    ASSERT_EQ(l.tracks.size(), 2U);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode1);
    EXPECT_EQ(l.tracks[0].end, 300);
    EXPECT_EQ(l.tracks[1].mode, TrackMode::audio);
    EXPECT_EQ(l.tracks[1].start, 300);
    EXPECT_EQ(l.tracks[1].end, 1000);
    EXPECT_EQ(read_sector(img, 777), audio_sector(777));
}

/// Writes a 2448-byte raw image with a Q channel: track 1 data (LBA 0 to 299), track 2 audio with a pregap of 150
/// sectors (index 0 from 300), index 1 at 450 and index 2 at 600, to 900. raw selects the raw sub-channel format.
std::vector<u8> sub_image(bool raw) {
    std::vector<u8> bytes;
    for (s32 lba = 0; lba < 900; ++lba) {
        const bool data = lba < 300;
        append(bytes, data ? data_sector(lba) : audio_sector(lba));
        const int index = data ? 1 : (lba < 450 ? 0 : (lba < 600 ? 1 : 2));
        auto sub = packed_sub(lba, data ? 1 : 2, index, data ? kControlData : 0);
        if (raw) {
            std::array<u8, kSubchannelBytes> unpacked{};
            unpack_subchannel(sub, unpacked);
            sub = unpacked;
        }
        bytes.insert(bytes.end(), sub.begin(), sub.end());
    }
    return bytes;
}

/// The packed Q channel of a 2448-byte image gives the tracks, the pregap and the indexes.
TEST(RawImage, ReadsTheTracksFromThePackedQChannel) {
    Folder folder("dc_raw_2448");
    write_file(folder / "disc.2448", sub_image(false));
    auto image = open_disc_image(folder / "disc.2448");
    ASSERT_TRUE(image) << image.error().message;
    auto& img = *image.value();
    const auto& l = img.layout();
    ASSERT_EQ(l.tracks.size(), 2U);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode1);
    EXPECT_EQ(l.tracks[1].pregap, 300);
    EXPECT_EQ(l.tracks[1].start, 450);
    ASSERT_EQ(l.tracks[1].indexes.size(), 1U);
    EXPECT_EQ(l.tracks[1].indexes[0], 600);
    EXPECT_EQ(l.tracks[1].end, 900);
    EXPECT_TRUE(img.has_subchannel());
    std::vector<u8> sub(kSubchannelBytes);
    ASSERT_TRUE(img.read_subchannel(500, 1, sub));
    const auto expected = packed_sub(500, 2, 1, 0);
    EXPECT_TRUE(std::equal(sub.begin(), sub.end(), expected.begin()));
    EXPECT_EQ(read_sector(img, 899), audio_sector(899));
}

/// The raw (interleaved) Q channel of a 2448-byte image gives the same tracks.
TEST(RawImage, ReadsTheTracksFromTheRawQChannel) {
    Folder folder("dc_raw_2448i");
    write_file(folder / "disc.raw", sub_image(true));
    auto image = open_disc_image(folder / "disc.raw");
    ASSERT_TRUE(image) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.tracks.size(), 2U);
    EXPECT_EQ(l.tracks[1].start, 450);
    EXPECT_EQ(image.value()->extents().front().sub_format, SubFormat::raw);
}

/// The scan skips the descriptor before the sectors and the short descriptor after them.
TEST(RawImage, FindsTheSectorsAfterTheDescriptorOfAContainer) {
    Folder folder("dc_raw_pdi");
    std::vector<u8> bytes(5000, 0x11);
    for (s32 lba = 0; lba < 400; ++lba) {
        append(bytes, data_sector(lba, true));
    }
    bytes.insert(bytes.end(), 700, 0x22);
    write_file(folder / "disc.pdi", bytes);
    EXPECT_EQ(detect_image_format(folder / "disc.pdi"), ImageFormat::pinnacle);
    auto image = open_disc_image(folder / "disc.pdi");
    ASSERT_TRUE(image) << image.error().message;
    auto& img = *image.value();
    const auto& l = img.layout();
    EXPECT_TRUE(l.estimated);
    ASSERT_EQ(l.tracks.size(), 1U);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode2);
    EXPECT_EQ(l.tracks[0].end, 400);
    EXPECT_EQ(img.extents().front().offset, 5000U);
    EXPECT_EQ(read_sector(img, 123), data_sector(123, true));
}

/// The .fcd, .gcd and .rmg containers also open from their sectors.
TEST(RawImage, ScansTheOtherContainers) {
    Folder folder("dc_raw_more");
    std::vector<u8> bytes(3000, 0x33);
    for (s32 lba = 0; lba < 200; ++lba) {
        append(bytes, data_sector(lba));
    }
    const std::pair<const char*, ImageFormat> kinds[] = {
        {"disc.fcd", ImageFormat::virtual_cd}, {"disc.gcd", ImageFormat::prassi}, {"disc.rmg", ImageFormat::rimage}};
    for (const auto& [name, format] : kinds) {
        write_file(folder / name, bytes);
        EXPECT_EQ(detect_image_format(folder / name), format) << name;
        auto image = open_disc_image(folder / name);
        ASSERT_TRUE(image) << name << ": " << image.error().message;
        EXPECT_TRUE(image.value()->layout().estimated);
        EXPECT_EQ(image.value()->layout().tracks.at(0).end, 200);
        EXPECT_EQ(read_sector(*image.value(), 77), data_sector(77)) << name;
    }
    EXPECT_STREQ(to_string(ImageFormat::prassi), "Prassi");
    EXPECT_STREQ(to_string(ImageFormat::rimage), "Rimage");
}

/// A jump of the header times between two data runs starts session 2.
TEST(RawImage, FindsTwoSessionsInAContainer) {
    Folder folder("dc_raw_gi");
    std::vector<u8> bytes(4096, 0x00);
    for (s32 lba = 0; lba < 300; ++lba) {
        append(bytes, data_sector(lba));
    }
    const s32 second = 300 + 11400;
    for (s32 lba = second; lba < second + 300; ++lba) {
        append(bytes, data_sector(lba));
    }
    write_file(folder / "disc.gi", bytes);
    auto image = open_disc_image(folder / "disc.gi");
    ASSERT_TRUE(image) << image.error().message;
    auto& img = *image.value();
    const auto& l = img.layout();
    ASSERT_EQ(l.sessions.size(), 2U);
    EXPECT_EQ(l.sessions[0].leadout, 300);
    ASSERT_EQ(l.tracks.size(), 2U);
    EXPECT_EQ(l.tracks[1].session, 2);
    EXPECT_EQ(l.tracks[1].start, second);
    EXPECT_EQ(read_sector(img, second + 5), data_sector(second + 5));
}

/// A .b6t file opens the .b6i data file of the same name.
TEST(RawImage, ReadsTheBlindWriteDataFile) {
    Folder folder("dc_raw_b6t");
    write_text(folder / "disc.b6t", "BWT5 STREAM SIGN");
    std::vector<u8> bytes;
    for (s32 lba = 0; lba < 100; ++lba) {
        append(bytes, data_sector(lba));
    }
    write_file(folder / "disc.b6i", bytes);
    EXPECT_EQ(detect_image_format(folder / "disc.b6t"), ImageFormat::blindwrite);
    auto image = open_disc_image(folder / "disc.b6t");
    ASSERT_TRUE(image) << image.error().message;
    EXPECT_EQ(image.value()->files().front(), folder / "disc.b6i");
    EXPECT_EQ(image.value()->layout().tracks.front().end, 100);
}

/// A container of 2048-byte sectors is found from its ISO 9660 volume descriptor.
TEST(RawImage, FindsAVolumeOf2048ByteSectorsInAContainer) {
    Folder folder("dc_raw_c2d");
    std::vector<u8> bytes(1234, 0x33);
    std::vector<u8> volume(usize{40} * kUserSectorBytes, 0);
    u8* pvd = volume.data() + 16 * kUserSectorBytes;
    std::memcpy(pvd, "\1CD001\1", 7);
    pvd[80] = 40;
    bytes.insert(bytes.end(), volume.begin(), volume.end());
    bytes.insert(bytes.end(), 5000, 0x44);
    write_file(folder / "disc.c2d", bytes);
    auto image = open_disc_image(folder / "disc.c2d");
    ASSERT_TRUE(image) << image.error().message;
    const auto& l = image.value()->layout();
    EXPECT_TRUE(l.estimated);
    ASSERT_EQ(l.tracks.size(), 1U);
    EXPECT_EQ(l.tracks[0].end, 40);
    EXPECT_EQ(image.value()->extents().front().offset, 1234U);
    EXPECT_EQ(image.value()->extents().front().sector_bytes, kUserSectorBytes);
}

/// A container without a sector that the scan can find fails with parse.
TEST(RawImage, FailsForAContainerWithoutSectors) {
    Folder folder("dc_raw_pxi");
    write_file(folder / "disc.pxi", std::vector<u8>(100000, 0x5A));
    auto image = open_disc_image(folder / "disc.pxi");
    ASSERT_FALSE(image);
    EXPECT_EQ(image.error().code, ErrorCode::parse);
}

}  // namespace
}  // namespace dc::fs
