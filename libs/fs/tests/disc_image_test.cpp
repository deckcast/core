// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/alcohol.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/discjuggler.hpp>
#include <deckcast/fs/nero.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <fstream>
#include <string>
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

/// Gives a Mode 1 sector of an LBA whose user data is a pattern of the LBA.
std::vector<u8> data_sector(s32 lba) {
    std::array<u8, kUserSectorBytes> user{};
    for (usize i = 0; i < user.size(); ++i) {
        user[i] = static_cast<u8>(i * 7 + static_cast<usize>(lba));
    }
    std::vector<u8> raw(kRawSectorBytes);
    encode_mode1_sector(static_cast<u32>(lba), user, std::span<u8, kRawSectorBytes>(raw.data(), kRawSectorBytes));
    return raw;
}

/// Gives an audio sector of an LBA with a pattern.
std::vector<u8> audio_sector(s32 lba, u8 seed) {
    std::vector<u8> raw(kRawSectorBytes);
    for (usize i = 0; i < raw.size(); ++i) {
        raw[i] = static_cast<u8>(i * 13 + static_cast<usize>(lba) * 3 + seed);
    }
    return raw;
}

/// Writes a BIN file and a CUE sheet: a Mode 1 track of 300 sectors, an audio track with a stored pregap of 150
/// sectors and an index 2, and an audio track with a PREGAP that the file does not hold. Gives the CUE path.
std::filesystem::path make_cue(const Folder& folder) {
    std::vector<u8> bin;
    for (s32 lba = 0; lba < 300; ++lba) {
        const auto s = data_sector(lba);
        bin.insert(bin.end(), s.begin(), s.end());
    }
    for (s32 lba = 300; lba < 300 + 150 + 400; ++lba) {
        const auto s = audio_sector(lba, 1);
        bin.insert(bin.end(), s.begin(), s.end());
    }
    // Track 3 starts after the 150 sectors of its PREGAP: LBA 1000.
    for (s32 lba = 1000; lba < 1200; ++lba) {
        const auto s = audio_sector(lba, 2);
        bin.insert(bin.end(), s.begin(), s.end());
    }
    write_file(folder / "disc.bin", bin);
    write_text(folder / "disc.cue",
               "CATALOG 0123456789012\r\n"
               "FILE \"disc.bin\" BINARY\r\n"
               "  TRACK 01 MODE1/2352\r\n"
               "    INDEX 01 00:00:00\r\n"
               "  TRACK 02 AUDIO\r\n"
               "    FLAGS DCP PRE\r\n"
               "    ISRC USABC2600001\r\n"
               "    INDEX 00 00:04:00\r\n"
               "    INDEX 01 00:06:00\r\n"
               "    INDEX 02 00:08:00\r\n"
               "  TRACK 03 AUDIO\r\n"
               "    PREGAP 00:02:00\r\n"
               "    INDEX 01 00:11:25\r\n");
    return folder / "disc.cue";
}

/// Checks the layout of the disc of make_cue().
void expect_cue_layout(const DiscLayout& l) {
    ASSERT_EQ(l.tracks.size(), 3U);
    ASSERT_EQ(l.sessions.size(), 1U);
    EXPECT_EQ(l.catalog, "0123456789012");
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode1);
    EXPECT_EQ(l.tracks[0].control, kControlData);
    EXPECT_EQ(l.tracks[0].start, 0);
    EXPECT_EQ(l.tracks[0].end, 300);
    EXPECT_EQ(l.tracks[1].mode, TrackMode::audio);
    EXPECT_EQ(l.tracks[1].control, kControlCopy | kControlPreEmphasis);
    EXPECT_EQ(l.tracks[1].isrc, "USABC2600001");
    EXPECT_EQ(l.tracks[1].pregap, 300);
    EXPECT_EQ(l.tracks[1].start, 450);
    EXPECT_EQ(l.tracks[1].indexes, std::vector<s32>{600});
    EXPECT_EQ(l.tracks[1].end, 850);
    EXPECT_EQ(l.tracks[2].pregap, 850);
    EXPECT_EQ(l.tracks[2].start, 1000);
    EXPECT_EQ(l.tracks[2].end, 1200);
    EXPECT_EQ(l.sessions[0].leadout, 1200);
}

/// Reads all sectors of an image and compares them with the sectors that make_cue() wrote.
void expect_cue_sectors(DiscImage& image) {
    std::vector<u8> raw(kRawSectorBytes);
    for (s32 lba = 0; lba < 1200; ++lba) {
        ASSERT_TRUE(image.read_raw(lba, 1, raw).ok()) << lba;
        if (lba < 300) {
            ASSERT_EQ(raw, data_sector(lba)) << lba;
        } else if (lba < 850) {
            ASSERT_EQ(raw, audio_sector(lba, 1)) << lba;
        } else if (lba < 1000) {
            ASSERT_EQ(raw, std::vector<u8>(kRawSectorBytes, 0)) << lba;  // The PREGAP that the file does not hold.
        } else {
            ASSERT_EQ(raw, audio_sector(lba, 2)) << lba;
        }
    }
}

/// The CRC of the Q sub-channel: CRC-16/XMODEM, inverted. The check value of "123456789" is 31C3h.
TEST(DiscImage, Crc16AndTimes) {
    const std::string check = "123456789";
    EXPECT_EQ(cd_crc16(std::span<const u8>(reinterpret_cast<const u8*>(check.data()), check.size())), 0xCE3C);
    EXPECT_EQ(lba_to_msf(0), (std::array<u8, 3>{0, 2, 0}));
    EXPECT_EQ(lba_to_msf(6750), (std::array<u8, 3>{1, 32, 0}));
    EXPECT_EQ(lba_to_msf(-1), (std::array<u8, 3>{0, 1, 74}));
    EXPECT_EQ(lba_to_msf(-11250), (std::array<u8, 3>{97, 32, 0}));
    EXPECT_EQ(msf_to_lba(1, 32, 0), 6750);
    EXPECT_EQ(msf_to_lba(0, 0, 0), -150);
    EXPECT_EQ(msf_to_lba(97, 30, 0), -11400);
}

/// Packs and unpacks the sub-channel.
TEST(DiscImage, PacksSubchannel) {
    std::array<u8, kSubchannelBytes> raw{};
    for (usize i = 0; i < raw.size(); ++i) {
        raw[i] = static_cast<u8>(i * 37 + 11);
    }
    std::array<u8, kSubchannelBytes> packed{};
    std::array<u8, kSubchannelBytes> back{};
    pack_subchannel(raw, packed);
    unpack_subchannel(packed, back);
    EXPECT_EQ(raw, back);
    // Only P set in each raw byte gives FFh in the 12 bytes of P.
    raw.fill(0x80);
    pack_subchannel(raw, packed);
    for (usize i = 0; i < kSubchannelBytes; ++i) {
        EXPECT_EQ(packed[i], i < 12 ? 0xFF : 0x00) << i;
    }
}

/// Makes the Q sub-channel of a track, a pregap and the lead-out.
TEST(DiscImage, MakesQSubchannel) {
    DiscLayout l;
    l.sessions.push_back({1, 1000, 0});
    ImageTrack t1;
    t1.mode = TrackMode::mode1;
    t1.control = kControlData;
    t1.end = 500;
    ImageTrack t2;
    t2.number = 2;
    t2.pregap = 500;
    t2.start = 650;
    t2.end = 1000;
    t2.indexes = {800};
    l.tracks = {t1, t2};
    ASSERT_TRUE(l.valid());
    auto q = make_q_subchannel(l, 0);
    EXPECT_EQ(q[0], 0x41);
    EXPECT_EQ(q[1], 0x01);
    EXPECT_EQ(q[2], 0x01);
    EXPECT_EQ(q[7], 0x00);
    EXPECT_EQ(q[8], 0x02);
    EXPECT_EQ(q[9], 0x00);
    const u16 crc = cd_crc16(std::span<const u8>(q.data(), 10));
    EXPECT_EQ(q[10], crc >> 8U);
    EXPECT_EQ(q[11], crc & 0xFFU);
    q = make_q_subchannel(l, 600);  // In the pregap of track 2: index 0 and 50 frames to index 1.
    EXPECT_EQ(q[0], 0x01);
    EXPECT_EQ(q[1], 0x02);
    EXPECT_EQ(q[2], 0x00);
    EXPECT_EQ(q[5], 0x50);
    q = make_q_subchannel(l, 900);
    EXPECT_EQ(q[2], 0x02);
    q = make_q_subchannel(l, 1010);
    EXPECT_EQ(q[1], 0xAA);
    EXPECT_EQ(q[5], 0x10);
}

/// Opens a CUE sheet with a stored pregap, an index 2 and a PREGAP, and reads its sectors and the sub-channel.
TEST(DiscImage, OpensCueSheet) {
    const Folder folder("dc_disc_image_cue");
    const auto cue = make_cue(folder);
    EXPECT_EQ(detect_image_format(cue), ImageFormat::cue);
    auto image = open_disc_image(cue);
    ASSERT_TRUE(image.ok()) << image.error().message;
    expect_cue_layout(image.value()->layout());
    expect_cue_sectors(*image.value());
    EXPECT_FALSE(image.value()->has_subchannel());
    std::vector<u8> sub(kSubchannelBytes * 2);
    ASSERT_TRUE(image.value()->read_subchannel(899, 2, sub).ok());
    EXPECT_EQ(sub[0], 0xFF);  // P in the pregap of track 3.
    EXPECT_EQ(sub[13], 0x03);
    std::vector<u8> raw(kRawSectorBytes);
    EXPECT_EQ(image.value()->read_raw(1200, 1, raw).error().code, ErrorCode::not_found);

    // The user data of track 1.
    auto source = image.value()->track_source(0);
    ASSERT_TRUE(source.ok());
    EXPECT_EQ(source.value()->block_count(), 300U);
    std::vector<u8> user(kUserSectorBytes);
    ASSERT_TRUE(source.value()->read(5, 1, user).ok());
    EXPECT_EQ(std::memcmp(user.data(), data_sector(5).data() + 16, kUserSectorBytes), 0);
    EXPECT_FALSE(image.value()->track_source(1).ok());
}

/// Writes the CUE image as a CloneCD image and opens it again: the same layout, sectors and sub-channel.
TEST(DiscImage, WritesAndOpensCloneCd) {
    const Folder folder("dc_disc_image_ccd");
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok());
    std::vector<f64> steps;
    const auto ccd = folder / "copy.ccd";
    ASSERT_TRUE(write_clonecd(ccd, *cue.value(), [&steps](f64 f) { steps.push_back(f); }).ok());
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_EQ(std::filesystem::file_size(folder / "copy.img"), u64{1200} * kRawSectorBytes);
    EXPECT_EQ(std::filesystem::file_size(folder / "copy.sub"), u64{1200} * kSubchannelBytes);
    EXPECT_FALSE(std::filesystem::exists(folder / "copy.img.part"));

    EXPECT_EQ(detect_image_format(folder / "copy.img"), ImageFormat::clonecd);
    auto image = open_disc_image(folder / "copy.img");
    ASSERT_TRUE(image.ok()) << image.error().message;
    expect_cue_layout(image.value()->layout());
    expect_cue_sectors(*image.value());
    EXPECT_TRUE(image.value()->has_subchannel());
    std::vector<u8> sub(kSubchannelBytes);
    for (const s32 lba : {0, 400, 700, 900, 1199}) {
        ASSERT_TRUE(image.value()->read_subchannel(lba, 1, sub).ok());
        const auto q = make_q_subchannel(image.value()->layout(), lba);
        EXPECT_EQ(std::memcmp(sub.data() + 12, q.data(), 12), 0) << lba;
    }
    // The CCD text has the TOC entries.
    std::ifstream in(ccd);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("[CloneCD]"), std::string::npos);
    EXPECT_NE(text.find("TocEntries=6"), std::string::npos);
    EXPECT_NE(text.find("Point=0xa2"), std::string::npos);
    EXPECT_NE(text.find("INDEX 0=300"), std::string::npos);
    EXPECT_NE(text.find("CATALOG=0123456789012"), std::string::npos);
}

/// Opens a CUE sheet with two sessions, and keeps the sessions through a CloneCD image.
TEST(DiscImage, KeepsSessions) {
    const Folder folder("dc_disc_image_sessions");
    std::vector<u8> audio;
    for (s32 lba = 0; lba < 400; ++lba) {
        const auto s = audio_sector(lba, 3);
        audio.insert(audio.end(), s.begin(), s.end());
    }
    write_file(folder / "audio.bin", audio);
    std::vector<u8> data;
    const s32 data_start = 400 + 11250 + 150;
    for (s32 lba = data_start; lba < data_start + 100; ++lba) {
        const auto s = data_sector(lba);
        data.insert(data.end(), s.begin(), s.end());
    }
    write_file(folder / "data.bin", data);
    write_text(folder / "plus.cue",
               "REM SESSION 01\n"
               "FILE \"audio.bin\" BINARY\n"
               "  TRACK 01 AUDIO\n"
               "    INDEX 01 00:00:00\n"
               "REM SESSION 02\n"
               "FILE \"data.bin\" BINARY\n"
               "  TRACK 02 MODE1/2352\n"
               "    INDEX 01 00:00:00\n");
    auto image = open_cue_image(folder / "plus.cue");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.sessions.size(), 2U);
    EXPECT_EQ(l.sessions[0].leadout, 400);
    EXPECT_EQ(l.tracks[1].session, 2);
    EXPECT_EQ(l.tracks[1].pregap, 400 + 11250);
    EXPECT_EQ(l.tracks[1].start, data_start);
    EXPECT_EQ(l.sessions[1].leadout, data_start + 100);

    ASSERT_TRUE(write_clonecd(folder / "plus.ccd", *image.value()).ok());
    // The IMG file holds the sessions one after the other, without the lead-out, the lead-in and the first 150
    // sectors of the pregap of track 2 (as libmirage reads CloneCD images).
    EXPECT_EQ(std::filesystem::file_size(folder / "plus.img"), u64{400 + 100} * kRawSectorBytes);
    EXPECT_EQ(std::filesystem::file_size(folder / "plus.sub"), u64{400 + 100} * kSubchannelBytes);
    auto copy = open_clonecd(folder / "plus.ccd");
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    const auto& c = copy.value()->layout();
    ASSERT_EQ(c.sessions.size(), 2U);
    EXPECT_EQ(c.sessions[0].leadout, 400);
    EXPECT_EQ(c.sessions[1].leadout, data_start + 100);
    ASSERT_EQ(c.tracks.size(), 2U);
    EXPECT_EQ(c.tracks[1].session, 2);
    EXPECT_EQ(c.tracks[1].start, data_start);
    EXPECT_EQ(c.tracks[1].pregap, 400 + 11250);
    EXPECT_EQ(c.tracks[0].end, 400);
    std::vector<u8> raw(kRawSectorBytes);
    ASSERT_TRUE(copy.value()->read_raw(data_start + 7, 1, raw).ok());
    EXPECT_EQ(raw, data_sector(data_start + 7));
    ASSERT_TRUE(copy.value()->read_raw(399, 1, raw).ok());
    EXPECT_EQ(raw, audio_sector(399, 3));
}

/// Opens a CCD file as other programs write it: hexadecimal fields, a pregap, CD-TEXT and no SUB file.
TEST(DiscImage, OpensCloneCdText) {
    const Folder folder("dc_disc_image_ccd_text");
    write_text(folder / "game.ccd",
               "[CloneCD]\nVersion=3\n[Disc]\nTocEntries=5\nSessions=1\nDataTracksScrambled=0\nCDTextLength=36\n"
               "[CDText]\nEntries=2\n"
               "Entry 0=80 00 00 00 47 61 6d 65 00 00 00 00 00 00 00 00\n"
               "Entry 1=80 01 00 00 54 77 6f 00 00 00 00 00 00 00 00 00\n"
               "[Session 1]\nPreGapMode=1\nPreGapSubC=0\n"
               "[Entry 0]\nSession=1\nPoint=0xa0\nADR=0x01\nControl=0x04\nPMin=1\nPSec=32\nPFrame=0\nPLBA=6750\n"
               "[Entry 1]\nSession=1\nPoint=0xa1\nADR=0x01\nControl=0x00\nPMin=2\nPSec=0\nPFrame=0\nPLBA=8850\n"
               "[Entry 2]\nSession=1\nPoint=0xa2\nADR=0x01\nControl=0x00\nPMin=0\nPSec=10\nPFrame=0\nPLBA=600\n"
               "[Entry 3]\nSession=1\nPoint=0x01\nADR=0x01\nControl=0x04\nPMin=0\nPSec=2\nPFrame=0\nPLBA=0\n"
               "[Entry 4]\nSession=1\nPoint=0x02\nADR=0x01\nControl=0x00\nPMin=0\nPSec=6\nPFrame=0\nPLBA=300\n"
               "[TRACK 1]\nMODE=2\nINDEX 1=0\n"
               "[TRACK 2]\nMODE=0\nINDEX 0=150\nINDEX 1=300\n");
    std::vector<u8> img(usize{600} * kRawSectorBytes, 0x5A);
    write_file(folder / "game.img", img);
    auto image = open_clonecd(folder / "game.ccd");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.tracks.size(), 2U);
    EXPECT_EQ(l.sessions[0].disc_type, 0x20);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode2);
    EXPECT_EQ(l.tracks[0].end, 150);
    EXPECT_EQ(l.tracks[1].pregap, 150);
    EXPECT_EQ(l.tracks[1].start, 300);
    EXPECT_EQ(l.tracks[1].end, 600);
    ASSERT_EQ(l.cd_text.size(), 36U);
    EXPECT_EQ(l.cd_text[4], 'G');
    EXPECT_FALSE(image.value()->has_subchannel());
    // The CD-TEXT packs and the disc type go to a new CCD file.
    const std::string text = format_ccd(l);
    EXPECT_NE(text.find("Entry 1=80 01 00 00 54 77 6f 00"), std::string::npos);
    EXPECT_NE(text.find("PSec=32"), std::string::npos);
}

/// Opens an ISO file as one Mode 1 track.
TEST(DiscImage, OpensIso) {
    const Folder folder("dc_disc_image_iso");
    std::vector<u8> iso(usize{20} * kUserSectorBytes);
    for (usize i = 0; i < iso.size(); ++i) {
        iso[i] = static_cast<u8>(i / kUserSectorBytes + i);
    }
    std::memcpy(iso.data() + 32769, "CD001", 5);
    write_file(folder / "data.bin", iso);
    EXPECT_EQ(detect_image_format(folder / "data.bin"), ImageFormat::iso);
    auto image = open_disc_image(folder / "data.bin");
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_EQ(image.value()->layout().end(), 20);
    std::vector<u8> raw(kRawSectorBytes);
    ASSERT_TRUE(image.value()->read_raw(3, 1, raw).ok());
    EXPECT_TRUE(check_cd_sector(std::span<const u8, kRawSectorBytes>(raw.data(), kRawSectorBytes)));
    EXPECT_EQ(std::memcmp(raw.data() + 16, iso.data() + 3 * kUserSectorBytes, kUserSectorBytes), 0);
}

/// Opens a floppy disk image (.img, .ima, .vfd, .flp, .dsk) as a plain file of sectors, and leaves out a file that
/// is not whole 512-byte sectors.
TEST(DiscImage, OpensFloppyImages) {
    const Folder folder("dc_disc_image_floppy");
    const std::vector<u8> floppy(usize{1440} * 1024, 0xF6);
    for (const char* name : {"disk.img", "disk.IMA", "disk.vfd", "disk.flp", "disk.dsk"}) {
        write_file(folder / name, floppy);
        EXPECT_EQ(detect_image_format(folder / name), ImageFormat::iso) << name;
        auto image = open_disc_image(folder / name);
        ASSERT_TRUE(image.ok()) << name;
        EXPECT_EQ(image.value()->layout().end(), 720) << name;
    }
    write_file(folder / "odd.img", std::vector<u8>(5000, 1));
    EXPECT_EQ(detect_image_format(folder / "odd.img"), ImageFormat::unknown);
}

/// Refuses missing files, an unknown format, a WAVE file in a CUE sheet and a CCD file without a TOC.
TEST(DiscImage, Refusals) {
    const Folder folder("dc_disc_image_refusals");
    write_text(folder / "x.txt", "hello");
    EXPECT_EQ(detect_image_format(folder / "x.txt"), ImageFormat::unknown);
    EXPECT_FALSE(open_disc_image(folder / "x.txt").ok());
    write_text(folder / "wave.cue", "FILE \"a.wav\" WAVE\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n");
    auto wave = open_cue_image(folder / "wave.cue");
    ASSERT_FALSE(wave.ok());
    EXPECT_EQ(wave.error().code, ErrorCode::unsupported);
    write_text(folder / "missing.cue", "FILE \"none.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n");
    EXPECT_EQ(open_cue_image(folder / "missing.cue").error().code, ErrorCode::not_found);
    write_text(folder / "empty.ccd", "[CloneCD]\nVersion=3\n[Disc]\nTocEntries=0\n");
    EXPECT_EQ(open_clonecd(folder / "empty.ccd").error().code, ErrorCode::parse);
    EXPECT_EQ(open_clonecd(folder / "none.ccd").error().code, ErrorCode::not_found);
}

/// Writes the disc of make_cue() as an Alcohol image and opens it again: the MDF file holds the stored sectors, and
/// the MDS file gives the same tracks.
TEST(Alcohol, WritesAndOpens) {
    const Folder folder("dc_alcohol_write");
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok());
    std::vector<f64> steps;
    const auto mds = folder / "copy.mds";
    ASSERT_TRUE(write_alcohol(mds, *cue.value(), [&steps](f64 f) { steps.push_back(f); }).ok());
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_EQ(std::filesystem::file_size(folder / "copy.mdf"), u64{1200} * kRawSectorBytes);
    EXPECT_FALSE(std::filesystem::exists(folder / "copy.mdf.part"));
    EXPECT_FALSE(std::filesystem::exists(folder / "copy.mds.part"));

    EXPECT_EQ(detect_image_format(mds), ImageFormat::alcohol);
    EXPECT_EQ(detect_image_format(folder / "copy.mdf"), ImageFormat::alcohol);
    auto image = open_disc_image(folder / "copy.mdf");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.tracks.size(), 3U);
    ASSERT_EQ(l.sessions.size(), 1U);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode1);
    EXPECT_EQ(l.tracks[0].control, kControlData);
    EXPECT_EQ(l.tracks[0].pregap, 0);
    EXPECT_EQ(l.tracks[0].start, 0);
    EXPECT_EQ(l.tracks[0].end, 300);
    EXPECT_EQ(l.tracks[1].mode, TrackMode::audio);
    EXPECT_EQ(l.tracks[1].control, kControlCopy | kControlPreEmphasis);
    EXPECT_EQ(l.tracks[1].pregap, 300);
    EXPECT_EQ(l.tracks[1].start, 450);
    EXPECT_EQ(l.tracks[1].end, 850);
    EXPECT_EQ(l.tracks[2].pregap, 850);
    EXPECT_EQ(l.tracks[2].start, 1000);
    EXPECT_EQ(l.tracks[2].end, 1200);
    EXPECT_EQ(l.sessions[0].leadout, 1200);
    expect_cue_sectors(*image.value());
    EXPECT_FALSE(image.value()->has_subchannel());

    // The header, the A2h entry with the lead-out at 00:18:00 (LBA 1200) and the name of the data file.
    std::ifstream in(mds, std::ios::binary);
    const std::vector<u8> m((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_GT(m.size(), 0x58U + 24U + 6U * 80U);
    EXPECT_EQ(std::memcmp(m.data(), "MEDIA DESCRIPTOR", 16), 0);
    const u8* a2 = &m[0x58 + 24 + 2 * 80];
    EXPECT_EQ(a2[4], 0xA2);
    EXPECT_EQ(a2[9], 0);
    EXPECT_EQ(a2[10], 18);
    EXPECT_EQ(a2[11], 0);
    EXPECT_EQ(std::memcmp(&m[m.size() - 6], "*.mdf", 6), 0);
}

/// Takes the DPM file next to a CUE sheet, writes it as the DPM block of an Alcohol image, and reads the block again.
TEST(Alcohol, KeepsDpmData) {
    const Folder folder("dc_alcohol_dpm");
    const auto cue_file = make_cue(folder);
    const formats::DpmData dpm{0, 100, {300, 620, 950, 1290, 1640}};
    ASSERT_TRUE(formats::write_dpm_file(formats::dpm_file_for(cue_file), dpm).ok());
    auto cue = open_disc_image(cue_file);
    ASSERT_TRUE(cue.ok());
    EXPECT_EQ(cue.value()->dpm().entries, dpm.entries);
    const auto mds = folder / "dpm.mds";
    ASSERT_TRUE(write_alcohol(mds, *cue.value()).ok());
    auto image = open_disc_image(mds);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_EQ(image.value()->dpm().start, 0);
    EXPECT_EQ(image.value()->dpm().resolution, 100U);
    EXPECT_EQ(image.value()->dpm().entries, dpm.entries);
    // An image without DPM data has none.
    std::filesystem::remove(formats::dpm_file_for(cue_file));
    EXPECT_TRUE(open_disc_image(cue_file).value()->dpm().empty());
}

/// Keeps the sub-channel of a CloneCD image in 2448-byte sectors, and keeps two sessions.
TEST(Alcohol, KeepsSubchannelAndSessions) {
    const Folder folder("dc_alcohol_sub");
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok());
    ASSERT_TRUE(write_clonecd(folder / "disc.ccd", *cue.value()).ok());
    auto ccd = open_clonecd(folder / "disc.ccd");
    ASSERT_TRUE(ccd.ok());
    ASSERT_TRUE(write_alcohol(folder / "sub.mds", *ccd.value()).ok());
    EXPECT_EQ(std::filesystem::file_size(folder / "sub.mdf"), u64{1200} * 2448);
    auto image = open_alcohol(folder / "sub.mds");
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_TRUE(image.value()->has_subchannel());
    expect_cue_sectors(*image.value());
    std::vector<u8> sub(kSubchannelBytes);
    for (const s32 lba : {0, 400, 700, 900, 1199}) {
        ASSERT_TRUE(image.value()->read_subchannel(lba, 1, sub).ok());
        const auto q = make_q_subchannel(ccd.value()->layout(), lba);  // The MDS file has no index 2.
        EXPECT_EQ(std::memcmp(sub.data() + 12, q.data(), 12), 0) << lba;
    }

    std::vector<u8> audio;
    for (s32 lba = 0; lba < 400; ++lba) {
        const auto s = audio_sector(lba, 3);
        audio.insert(audio.end(), s.begin(), s.end());
    }
    write_file(folder / "audio.bin", audio);
    std::vector<u8> data;
    const s32 data_start = 400 + 11250 + 150;
    for (s32 lba = data_start; lba < data_start + 100; ++lba) {
        const auto s = data_sector(lba);
        data.insert(data.end(), s.begin(), s.end());
    }
    write_file(folder / "data.bin", data);
    write_text(folder / "plus.cue",
               "REM SESSION 01\nFILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
               "REM SESSION 02\nFILE \"data.bin\" BINARY\n  TRACK 02 MODE1/2352\n    INDEX 01 00:00:00\n");
    auto plus = open_cue_image(folder / "plus.cue");
    ASSERT_TRUE(plus.ok());
    ASSERT_TRUE(write_alcohol(folder / "plus.mds", *plus.value()).ok());
    auto copy = open_alcohol(folder / "plus.mds");
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    const auto& c = copy.value()->layout();
    ASSERT_EQ(c.sessions.size(), 2U);
    EXPECT_EQ(c.sessions[0].leadout, 400);
    EXPECT_EQ(c.sessions[1].leadout, data_start + 100);
    ASSERT_EQ(c.tracks.size(), 2U);
    EXPECT_EQ(c.tracks[1].session, 2);
    EXPECT_EQ(c.tracks[1].pregap, 400 + 11250);
    EXPECT_EQ(c.tracks[1].start, data_start);
    std::vector<u8> raw(kRawSectorBytes);
    ASSERT_TRUE(copy.value()->read_raw(data_start + 7, 1, raw).ok());
    EXPECT_EQ(raw, data_sector(data_start + 7));
    ASSERT_TRUE(copy.value()->read_raw(399, 1, raw).ok());
    EXPECT_EQ(raw, audio_sector(399, 3));
}

/// Refuses files that are not MDS version 1 files, and an MDS file without its data file.
TEST(Alcohol, Refusals) {
    const Folder folder("dc_alcohol_refusals");
    EXPECT_EQ(open_alcohol(folder / "none.mds").error().code, ErrorCode::not_found);
    write_text(folder / "text.mds", "hello");
    EXPECT_EQ(open_alcohol(folder / "text.mds").error().code, ErrorCode::parse);
    std::vector<u8> v2(0x58, 0);
    std::memcpy(v2.data(), "MEDIA DESCRIPTOR", 16);
    v2[0x10] = 2;
    write_file(folder / "v2.mds", v2);
    EXPECT_EQ(open_alcohol(folder / "v2.mds").error().code, ErrorCode::unsupported);
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok());
    ASSERT_TRUE(write_alcohol(folder / "lone.mds", *cue.value()).ok());
    std::filesystem::remove(folder / "lone.mdf");
    EXPECT_EQ(open_alcohol(folder / "lone.mds").error().code, ErrorCode::not_found);
}

/// Writes the disc of make_cue() as a Nero image and opens it again: the indexes, the ISRC and the catalogue number
/// stay, and the 150 sectors before LBA 0 are stored first.
TEST(Nero, WritesAndOpens) {
    const Folder folder("dc_nero_write");
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok());
    std::vector<f64> steps;
    const auto nrg = folder / "copy.nrg";
    ASSERT_TRUE(write_nero(nrg, *cue.value(), [&steps](f64 f) { steps.push_back(f); }).ok());
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_FALSE(std::filesystem::exists(folder / "copy.nrg.part"));
    const u64 data_bytes = u64{150 + 1200} * kRawSectorBytes;
    ASSERT_GT(std::filesystem::file_size(nrg), data_bytes);

    std::ifstream in(nrg, std::ios::binary);
    const std::vector<u8> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(std::memcmp(&f[f.size() - 12], "NER5", 4), 0);
    EXPECT_EQ(std::memcmp(&f[data_bytes], "CUEX", 4), 0);
    // The empty Mode 1 sector of LBA -150 (00:00:00) comes first.
    EXPECT_EQ(f[15], 1);
    EXPECT_EQ(f[12], 0);
    EXPECT_EQ(f[13], 0);
    EXPECT_EQ(f[14], 0);

    // The file is found without the extension too.
    std::filesystem::copy_file(nrg, folder / "copy.bin");
    EXPECT_EQ(detect_image_format(folder / "copy.bin"), ImageFormat::nero);
    EXPECT_EQ(detect_image_format(nrg), ImageFormat::nero);
    auto image = open_disc_image(nrg);
    ASSERT_TRUE(image.ok()) << image.error().message;
    expect_cue_layout(image.value()->layout());
    expect_cue_sectors(*image.value());
    EXPECT_FALSE(image.value()->has_subchannel());
}

/// Keeps the sub-channel of a CloneCD image in 2448-byte sectors, and keeps two sessions.
TEST(Nero, KeepsSubchannelAndSessions) {
    const Folder folder("dc_nero_sub");
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok());
    ASSERT_TRUE(write_clonecd(folder / "disc.ccd", *cue.value()).ok());
    auto ccd = open_clonecd(folder / "disc.ccd");
    ASSERT_TRUE(ccd.ok());
    ASSERT_TRUE(write_nero(folder / "sub.nrg", *ccd.value()).ok());
    auto image = open_nero(folder / "sub.nrg");
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_TRUE(image.value()->has_subchannel());
    expect_cue_layout(image.value()->layout());
    expect_cue_sectors(*image.value());
    std::vector<u8> sub(kSubchannelBytes);
    for (const s32 lba : {0, 400, 700, 900, 1199}) {
        ASSERT_TRUE(image.value()->read_subchannel(lba, 1, sub).ok());
        const auto q = make_q_subchannel(image.value()->layout(), lba);
        EXPECT_EQ(std::memcmp(sub.data() + 12, q.data(), 12), 0) << lba;
    }

    std::vector<u8> audio;
    for (s32 lba = 0; lba < 400; ++lba) {
        const auto s = audio_sector(lba, 3);
        audio.insert(audio.end(), s.begin(), s.end());
    }
    write_file(folder / "audio.bin", audio);
    std::vector<u8> data;
    const s32 data_start = 400 + 11250 + 150;
    for (s32 lba = data_start; lba < data_start + 100; ++lba) {
        const auto s = data_sector(lba);
        data.insert(data.end(), s.begin(), s.end());
    }
    write_file(folder / "data.bin", data);
    write_text(folder / "plus.cue",
               "REM SESSION 01\nFILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
               "REM SESSION 02\nFILE \"data.bin\" BINARY\n  TRACK 02 MODE1/2352\n    INDEX 01 00:00:00\n");
    auto plus = open_cue_image(folder / "plus.cue");
    ASSERT_TRUE(plus.ok());
    ASSERT_TRUE(write_nero(folder / "plus.nrg", *plus.value()).ok());
    auto copy = open_nero(folder / "plus.nrg");
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    const auto& c = copy.value()->layout();
    ASSERT_EQ(c.sessions.size(), 2U);
    EXPECT_EQ(c.sessions[0].leadout, 400);
    EXPECT_EQ(c.sessions[1].leadout, data_start + 100);
    ASSERT_EQ(c.tracks.size(), 2U);
    EXPECT_EQ(c.tracks[1].session, 2);
    EXPECT_EQ(c.tracks[1].pregap, 400 + 11250);
    EXPECT_EQ(c.tracks[1].start, data_start);
    std::vector<u8> raw(kRawSectorBytes);
    ASSERT_TRUE(copy.value()->read_raw(data_start + 7, 1, raw).ok());
    EXPECT_EQ(raw, data_sector(data_start + 7));
    ASSERT_TRUE(copy.value()->read_raw(399, 1, raw).ok());
    EXPECT_EQ(raw, audio_sector(399, 3));
}

/// Checks the sessions, tracks, modes and pregaps that a DiscJuggler image keeps of the disc of make_cue().
void expect_cdi_layout(const DiscLayout& l) {
    ASSERT_EQ(l.tracks.size(), 3U);
    ASSERT_EQ(l.sessions.size(), 1U);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode1);
    EXPECT_EQ(l.tracks[0].control, kControlData);
    EXPECT_EQ(l.tracks[0].pregap, 0);
    EXPECT_EQ(l.tracks[0].start, 0);
    EXPECT_EQ(l.tracks[0].end, 300);
    EXPECT_EQ(l.tracks[1].mode, TrackMode::audio);
    EXPECT_EQ(l.tracks[1].pregap, 300);
    EXPECT_EQ(l.tracks[1].start, 450);
    EXPECT_EQ(l.tracks[1].end, 850);
    EXPECT_EQ(l.tracks[2].pregap, 850);
    EXPECT_EQ(l.tracks[2].start, 1000);
    EXPECT_EQ(l.tracks[2].end, 1200);
    EXPECT_EQ(l.sessions[0].leadout, 1200);
}

/// Writes the disc of make_cue() as a DiscJuggler image and opens it again: the version 3.5 trailer, the stored
/// sectors before LBA 0, the tracks and each sector.
TEST(DiscJuggler, WritesAndOpens) {
    const Folder folder("dc_cdi_write");
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok());
    std::vector<f64> steps;
    const auto cdi = folder / "copy.cdi";
    ASSERT_TRUE(write_discjuggler(cdi, *cue.value(), [&steps](f64 f) { steps.push_back(f); }).ok());
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_FALSE(std::filesystem::exists(folder / "copy.cdi.part"));
    const u64 data_bytes = u64{150 + 1200} * kRawSectorBytes;

    std::ifstream in(cdi, std::ios::binary);
    const std::vector<u8> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_GT(f.size(), data_bytes + 8);
    EXPECT_EQ(f[f.size() - 8], 0x06);
    EXPECT_EQ(f[f.size() - 5], 0x80);
    const u32 back = u32{f[f.size() - 4]} | (u32{f[f.size() - 3]} << 8U) | (u32{f[f.size() - 2]} << 16U) |
                     (u32{f[f.size() - 1]} << 24U);
    EXPECT_EQ(f.size() - back, data_bytes);  // The descriptor follows the sectors.
    EXPECT_EQ(f[data_bytes], 1);             // One session.
    EXPECT_EQ(f[15], 1);                     // The empty Mode 1 sector of LBA -150 comes first.

    EXPECT_EQ(detect_image_format(cdi), ImageFormat::discjuggler);
    auto image = open_disc_image(cdi);
    ASSERT_TRUE(image.ok()) << image.error().message;
    expect_cdi_layout(image.value()->layout());
    expect_cue_sectors(*image.value());
    EXPECT_FALSE(image.value()->has_subchannel());
}

/// Keeps two sessions: the data track of session 2 stays after the gap of the lead-out and the lead-in.
TEST(DiscJuggler, KeepsSessions) {
    const Folder folder("dc_cdi_sessions");
    std::vector<u8> audio;
    for (s32 lba = 0; lba < 400; ++lba) {
        const auto s = audio_sector(lba, 3);
        audio.insert(audio.end(), s.begin(), s.end());
    }
    write_file(folder / "audio.bin", audio);
    std::vector<u8> data;
    const s32 data_start = 400 + 11250 + 150;
    for (s32 lba = data_start; lba < data_start + 100; ++lba) {
        const auto s = data_sector(lba);
        data.insert(data.end(), s.begin(), s.end());
    }
    write_file(folder / "data.bin", data);
    write_text(folder / "plus.cue",
               "REM SESSION 01\nFILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
               "REM SESSION 02\nFILE \"data.bin\" BINARY\n  TRACK 02 MODE1/2352\n    INDEX 01 00:00:00\n");
    auto plus = open_cue_image(folder / "plus.cue");
    ASSERT_TRUE(plus.ok());
    ASSERT_TRUE(write_discjuggler(folder / "plus.cdi", *plus.value()).ok());
    auto copy = open_discjuggler(folder / "plus.cdi");
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    const auto& c = copy.value()->layout();
    ASSERT_EQ(c.sessions.size(), 2U);
    EXPECT_EQ(c.sessions[0].leadout, 400);
    EXPECT_EQ(c.sessions[1].leadout, data_start + 100);
    ASSERT_EQ(c.tracks.size(), 2U);
    EXPECT_EQ(c.tracks[1].session, 2);
    EXPECT_EQ(c.tracks[1].start, data_start);
    // The stored pregap of track 2 also holds the session gap; the track keeps its own pregap.
    EXPECT_EQ(c.tracks[1].pregap, plus.value()->layout().tracks[1].pregap);
    std::vector<u8> raw(kRawSectorBytes);
    ASSERT_TRUE(copy.value()->read_raw(data_start + 7, 1, raw).ok());
    EXPECT_EQ(raw, data_sector(data_start + 7));
    ASSERT_TRUE(copy.value()->read_raw(399, 1, raw).ok());
    EXPECT_EQ(raw, audio_sector(399, 3));
}

/// Appends a little-endian value of n bytes.
void put_le(std::vector<u8>& out, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        out.push_back(static_cast<u8>(v >> (8 * i)));
    }
}

/// Reads a version 2 image made by hand: one Mode 1 track of 2048-byte sectors with a pregap of 150, a record with
/// the optional leading block and the DiscJuggler 4 block, then an open session.
TEST(DiscJuggler, ReadsVersion2) {
    const Folder folder("dc_cdi_v2");
    std::vector<u8> file;
    for (s32 lba = -150; lba < 50; ++lba) {
        std::vector<u8> user(kUserSectorBytes, static_cast<u8>(lba + 150));
        file.insert(file.end(), user.begin(), user.end());
    }
    const u64 descriptor = file.size();
    put_le(file, 2, 2);  // Two sessions; the second is open.
    put_le(file, 1, 2);
    put_le(file, 7, 4);  // A leading value that is not 0: 8 more bytes.
    file.insert(file.end(), 8, 0xAB);
    const std::array<u8, 10> mark{0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF};
    file.insert(file.end(), mark.begin(), mark.end());
    file.insert(file.end(), mark.begin(), mark.end());
    file.insert(file.end(), 4, 0);
    put_le(file, 3, 1);
    file.insert(file.end(), {'a', 'b', 'c'});
    file.insert(file.end(), 19, 0);
    put_le(file, 0x80000000U, 4);  // The DiscJuggler 4 flag: 8 more bytes.
    file.insert(file.end(), 8, 0x11);
    file.insert(file.end(), 2, 0);
    put_le(file, 150, 4);  // The pregap.
    put_le(file, 50, 4);   // The length.
    file.insert(file.end(), 6, 0);
    put_le(file, 1, 4);  // Mode 1.
    file.insert(file.end(), 12, 0);
    put_le(file, 0, 4);    // The start.
    put_le(file, 200, 4);  // The stored sectors.
    file.insert(file.end(), 16, 0);
    put_le(file, 0, 4);  // 2048-byte sectors.
    file.insert(file.end(), 29, 0);
    file.insert(file.end(), 12, 0);  // The session trailer of version 2.
    put_le(file, 0, 2);              // The open session.
    file.insert(file.end(), 12, 0);
    put_le(file, 0x80000004U, 4);
    put_le(file, descriptor, 4);
    write_file(folder / "old.cdi", file);

    auto image = open_discjuggler(folder / "old.cdi");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.sessions.size(), 1U);
    ASSERT_EQ(l.tracks.size(), 1U);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode1);
    EXPECT_EQ(l.tracks[0].start, 0);
    EXPECT_EQ(l.tracks[0].end, 50);
    std::vector<u8> raw(kRawSectorBytes);
    ASSERT_TRUE(image.value()->read_raw(10, 1, raw).ok());
    EXPECT_EQ(raw[16], 160);
    EXPECT_EQ(raw[16 + 2047], 160);
    EXPECT_EQ(raw[15], 1);
}

/// Refuses a missing file, a file without a trailer, a damaged descriptor and tracks past the descriptor.
TEST(DiscJuggler, Refusals) {
    const Folder folder("dc_cdi_refusals");
    EXPECT_EQ(open_discjuggler(folder / "none.cdi").error().code, ErrorCode::not_found);
    write_text(folder / "text.cdi", "hello, this is not a DiscJuggler image");
    EXPECT_EQ(open_discjuggler(folder / "text.cdi").error().code, ErrorCode::parse);
    std::vector<u8> bad;
    put_le(bad, 1, 2);
    put_le(bad, 1, 2);
    bad.insert(bad.end(), 40, 0x55);  // No start marks.
    put_le(bad, 0x80000006U, 4);
    put_le(bad, bad.size() + 4, 4);
    write_file(folder / "bad.cdi", bad);
    EXPECT_EQ(open_discjuggler(folder / "bad.cdi").error().code, ErrorCode::parse);

    // A good image whose track claims more sectors than the file has.
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok());
    ASSERT_TRUE(write_discjuggler(folder / "good.cdi", *cue.value()).ok());
    std::ifstream in(folder / "good.cdi", std::ios::binary);
    std::vector<u8> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const usize total_at =
        u64{150 + 1200} * kRawSectorBytes + 2 + 2 + 4 + 20 + 4 + 1 + 8 + 19 + 4 + 8 + 2 + 4 + 4 + 6 + 4 + 12 + 4;
    f[total_at + 2] = 0x7F;
    write_file(folder / "long.cdi", f);
    EXPECT_EQ(open_discjuggler(folder / "long.cdi").error().code, ErrorCode::parse);
}

/// Refuses files without a Nero footer or without tracks.
TEST(Nero, Refusals) {
    const Folder folder("dc_nero_refusals");
    EXPECT_EQ(open_nero(folder / "none.nrg").error().code, ErrorCode::not_found);
    write_text(folder / "text.nrg", "hello, this is not a Nero image");
    EXPECT_EQ(open_nero(folder / "text.nrg").error().code, ErrorCode::parse);
    std::vector<u8> empty = {'E', 'N', 'D', '!', 0, 0, 0, 0, 'N', 'E', 'R', '5', 0, 0, 0, 0, 0, 0, 0, 0};
    write_file(folder / "empty.nrg", empty);
    EXPECT_EQ(open_nero(folder / "empty.nrg").error().code, ErrorCode::parse);
}

/// Every image format has a name in the format table, and an unknown format is "Unknown".
TEST(DiscImageFormat, EveryFormatHasName) {
    for (u8 value = static_cast<u8>(ImageFormat::clonecd); value <= static_cast<u8>(ImageFormat::qcow); ++value) {
        EXPECT_STRNE(to_string(static_cast<ImageFormat>(value)), "Unknown") << int{value};
    }
    EXPECT_STREQ(to_string(ImageFormat::unknown), "Unknown");
    EXPECT_STREQ(to_string(ImageFormat::qcow), "QCOW");
}

}  // namespace
}  // namespace dc::fs
