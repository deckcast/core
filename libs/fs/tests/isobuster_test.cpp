// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/isobuster.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <random>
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

/// Reads a whole file.
std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes text to a file.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

/// Gives the user data of a Mode 1 sector of an LBA: a pattern of the LBA.
std::array<u8, kUserSectorBytes> user_data(s32 lba) {
    std::array<u8, kUserSectorBytes> user{};
    for (usize i = 0; i < user.size(); ++i) {
        user[i] = static_cast<u8>(i * 7 + static_cast<usize>(lba));
    }
    return user;
}

/// Gives a raw Mode 1 sector of an LBA.
std::vector<u8> data_sector(s32 lba) {
    std::vector<u8> raw(kRawSectorBytes);
    encode_mode1_sector(static_cast<u32>(lba), user_data(lba),
                        std::span<u8, kRawSectorBytes>(raw.data(), kRawSectorBytes));
    return raw;
}

/// Gives a raw Mode 2 Form 1 sector of an LBA.
std::vector<u8> mode2_sector(s32 lba) {
    std::vector<u8> raw(kRawSectorBytes);
    encode_mode2_form1_sector(static_cast<u32>(lba), XaSubheader{}, user_data(lba),
                              std::span<u8, kRawSectorBytes>(raw.data(), kRawSectorBytes));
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

/// Writes a CUE sheet with two sessions: a Mode 1 track of 300 sectors and an audio track of 400 sectors with a
/// stored pregap of 150 sectors, then a Mode 1 track in session 2. Gives the CUE path.
std::filesystem::path make_cue(const Folder& folder) {
    std::vector<u8> one;
    for (s32 lba = 0; lba < 300; ++lba) {
        const auto s = data_sector(lba);
        one.insert(one.end(), s.begin(), s.end());
    }
    for (s32 lba = 300; lba < 850; ++lba) {
        const auto s = audio_sector(lba, 1);
        one.insert(one.end(), s.begin(), s.end());
    }
    write_file(folder / "one.bin", one);
    std::vector<u8> two;
    for (s32 lba = 850 + 11400; lba < 850 + 11400 + 200; ++lba) {
        const auto s = data_sector(lba);
        two.insert(two.end(), s.begin(), s.end());
    }
    write_file(folder / "two.bin", two);
    write_text(folder / "disc.cue",
               "REM SESSION 01\n"
               "FILE \"one.bin\" BINARY\n"
               "  TRACK 01 MODE1/2352\n"
               "    INDEX 01 00:00:00\n"
               "  TRACK 02 AUDIO\n"
               "    FLAGS DCP\n"
               "    INDEX 00 00:04:00\n"
               "    INDEX 01 00:06:00\n"
               "REM SESSION 02\n"
               "FILE \"two.bin\" BINARY\n"
               "  TRACK 03 MODE1/2352\n"
               "    INDEX 01 00:00:00\n");
    return folder / "disc.cue";
}

/// Writes an ISO file of sectors 2048-byte sectors with the pattern of user_data().
std::filesystem::path make_iso(const Folder& folder, s32 sectors) {
    std::vector<u8> iso;
    for (s32 lba = 0; lba < sectors; ++lba) {
        const auto u = user_data(lba);
        iso.insert(iso.end(), u.begin(), u.end());
    }
    write_file(folder / "in.iso", iso);
    return folder / "in.iso";
}

/// Puts a little-endian integer of n bytes at an offset.
void put(std::vector<u8>& b, usize at, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Gives a little-endian integer of n bytes at an offset.
u64 get(const std::vector<u8>& b, usize at, usize n) {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v |= u64{b[at + i]} << (8 * i);
    }
    return v;
}

/// One track record of a test IBP file.
struct Record {
    u32 number;
    u32 session;
    u64 start;
    u64 length;
    u8 mode;
    u8 adr;
    u32 moved;
};

/// The fields of a test IBP file, written as the format description gives them, without write_ibp().
struct TestIbp {
    u32 version{2};
    u8 selector{0xA8};  ///< A8h selects key byte 26h, A9h key byte 27h, others key byte 25h.
    u32 block{2048};
    u32 read_mode{2};
    u64 sectors{0};
    u64 scan_range{0};
    bool generic{false};
    u32 clone{0};
    std::vector<Record> records;
    std::vector<u8> cd_text;  ///< The packs.
    std::vector<u8> bitmap;
    int index_kind{-1};  ///< -1: no index entry; 0 to 3: one entry of this kind.
    u32 range_first{0};
    u32 range_bits{0};

    /// Gives the bytes of the file.
    [[nodiscard]] std::vector<u8> bytes() const {
        const usize text_at = 0x140 + records.size() * 100;
        const usize text_bytes = cd_text.empty() ? 0 : cd_text.size() + 4;
        const usize bitmap_at = text_at + text_bytes;
        const usize index_at = (bitmap_at + bitmap.size() + 0x18) & ~usize{7};
        std::vector<u8> f(index_at + 16, 0);
        const char sig[] = "IBP file\0\0\xAA\xBB\xCC\xDD\xEE\xFF";
        std::memcpy(f.data(), sig, 16);
        put(f, 0x10, version, 4);
        put(f, 0x20, 0x22B, 4);
        f[0x24] = selector;
        f[0x25] = 0x5A;
        f[0x26] = 0x14;
        f[0x27] = 0x77;
        put(f, 0x28, 5, 4);
        put(f, 0x58, f.size(), 8);
        put(f, 0x60, bitmap_at, 8);
        put(f, 0x68, bitmap.size(), 4);
        put(f, 0x6C, sectors, 8);
        put(f, 0x74, 1, 4);
        put(f, 0x80, scan_range, 8);
        put(f, 0x90, 0x140, 8);
        put(f, 0x98, records.size() * 100, 4);
        put(f, 0x9C, text_at, 8);
        put(f, 0xA4, text_bytes, 2);
        f[0xA7] = generic ? 1 : 0;
        put(f, 0xA8, block, 4);
        put(f, 0xAC, read_mode, 4);
        put(f, 0xB8, sectors, 8);
        put(f, 0xC0, 1, 4);
        put(f, 0xC4, records.size(), 4);
        f[0xCC] = 0x20;
        put(f, 0xE8, bitmap.size(), 8);
        put(f, 0xF0, index_at, 8);
        put(f, 0xF8, index_kind < 0 ? 0 : 1, 4);
        put(f, 0xFC, clone, 4);
        put(f, 0x1C, ibp_checksum(std::span<const u8>(f).subspan(0x58, 0xE8)), 4);
        const u8 select = selector ^ 0xAA;
        const u8 key = select == 2 ? f[0x26] : select == 3 ? f[0x27] : f[0x25];
        for (usize i = 0x58; i < 0x140; ++i) {
            f[i] ^= key;
        }
        for (usize i = 0; i < records.size(); ++i) {
            const auto& r = records[i];
            std::vector<u8> rec(100, 0);
            put(rec, 4, r.number, 4);
            put(rec, 8, r.start, 8);
            put(rec, 0x10, r.length, 8);
            put(rec, 0x18, r.session, 4);
            rec[0x1C] = r.mode;
            rec[0x1D] = r.adr;
            put(rec, 0x34, r.moved, 4);
            rec[0] = static_cast<u8>(r.length);
            for (usize k = 1; k < 0x63; ++k) {
                rec[k] ^= rec[0];
            }
            std::copy(rec.begin(), rec.end(), f.begin() + static_cast<std::ptrdiff_t>(0x140 + i * 100));
        }
        if (!cd_text.empty()) {
            f[text_at + 1] = static_cast<u8>(text_bytes - 2);
            std::copy(cd_text.begin(), cd_text.end(), f.begin() + static_cast<std::ptrdiff_t>(text_at + 4));
        }
        std::copy(bitmap.begin(), bitmap.end(), f.begin() + static_cast<std::ptrdiff_t>(bitmap_at));
        if (index_kind >= 0) {
            f[index_at] = static_cast<u8>(index_kind);
            put(f, index_at + 4, bitmap.size(), 4);
            put(f, index_at + 8, range_first, 4);
            put(f, index_at + 12, range_bits, 4);
        }
        return f;
    }
};

/// The checksum runs from the seed 22Bh: an empty block gives the seed, and one zero byte gives table[2] ^ 22B00h.
TEST(IsoBuster, Checksum) {
    EXPECT_EQ(ibp_checksum({}), 0x22BU);
    const std::array<u8, 1> zero{0};
    // c = 22Bh; c ^= 0; c = (22Bh << 8) ^ table[(22Bh >> 8) & FFh] = 22B00h ^ table[2] (EE0E612Ch).
    EXPECT_EQ(ibp_checksum(zero), 0x22B00U ^ 0xEE0E612CU);
}

/// Writes a disc with two sessions, a data track and an audio track as raw sectors, and opens it again.
TEST(IsoBuster, WritesAndOpensACd) {
    const Folder folder("dc_ibp_cd");
    auto cue = open_disc_image(make_cue(folder));
    ASSERT_TRUE(cue.ok()) << cue.error().message;
    std::vector<f64> steps;
    const auto ibp = folder / "disc.ibp";
    ASSERT_TRUE(write_ibp(ibp, *cue.value(), {}, [&steps](f64 f) { steps.push_back(f); }).ok());
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_FALSE(std::filesystem::exists(folder / "disc.ibq.part"));
    const s32 end = 850 + 11400 + 200;
    EXPECT_EQ(std::filesystem::file_size(folder / "disc.ibq"), u64(end) * kRawSectorBytes);

    // The prefix as IsoBuster writes it.
    const auto f = read_file(ibp);
    ASSERT_GE(f.size(), 0x140U);
    EXPECT_EQ(std::memcmp(f.data(), "IBP file\0\0\xAA\xBB\xCC\xDD\xEE\xFF", 16), 0);
    EXPECT_EQ(get(f, 0x10, 4), 2U);
    EXPECT_EQ(f[0x24], 0xA8);
    EXPECT_EQ(f[0x26], 0x14);
    EXPECT_EQ(get(f, 0x28, 4), 5U);
    std::vector<u8> plain(f.begin() + 0x58, f.begin() + 0x140);
    for (auto& b : plain) {
        b ^= 0x14;
    }
    EXPECT_EQ(ibp_checksum(plain), get(f, 0x1C, 4));
    EXPECT_EQ(get(plain, 0xB0 - 0x58, 8), 0x105U);
    EXPECT_EQ(get(plain, 0x58 - 0x58, 8), f.size());

    auto info = read_ibp(folder / "disc.ibq");
    ASSERT_TRUE(info.ok()) << info.error().message;
    const auto& i = info.value();
    EXPECT_EQ(i.version, 2U);
    EXPECT_EQ(i.block_bytes, kRawSectorBytes);
    EXPECT_EQ(i.read_mode, 3U);
    EXPECT_EQ(i.sectors, u64(end));
    EXPECT_EQ(i.sessions, 2U);
    EXPECT_EQ(i.disc_status, 2);
    ASSERT_EQ(i.tracks.size(), 3U);
    EXPECT_EQ(i.tracks[1].mode_code, 0xF0);
    EXPECT_EQ(i.tracks[1].adr_control, 0x12);
    EXPECT_EQ(i.tracks[2].mode_code, 0x01);
    EXPECT_EQ(i.tracks[2].adr_control, 0x14);
    // The lead-out of session 1, the lead-in of session 2 and the start of its pregap are not stored.
    EXPECT_EQ(i.unreadable, u64{11400 - 150});
    EXPECT_EQ(i.not_read, 0U);
    ASSERT_EQ(i.data_files.size(), 1U);

    EXPECT_EQ(detect_image_format(ibp), ImageFormat::isobuster);
    EXPECT_EQ(detect_image_format(folder / "disc.ibq"), ImageFormat::isobuster);
    std::filesystem::copy_file(ibp, folder / "renamed.dat");
    EXPECT_EQ(detect_image_format(folder / "renamed.dat"), ImageFormat::isobuster);
    EXPECT_STREQ(to_string(ImageFormat::isobuster), "IsoBuster");

    auto image = open_disc_image(ibp);
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& l = image.value()->layout();
    const auto& o = cue.value()->layout();
    ASSERT_EQ(l.tracks.size(), 3U);
    ASSERT_EQ(l.sessions.size(), 2U);
    for (usize t = 0; t < 3; ++t) {
        EXPECT_EQ(l.tracks[t].number, o.tracks[t].number) << t;
        EXPECT_EQ(l.tracks[t].session, o.tracks[t].session) << t;
        EXPECT_EQ(l.tracks[t].mode, o.tracks[t].mode) << t;
        EXPECT_EQ(l.tracks[t].control, o.tracks[t].control) << t;
        EXPECT_EQ(l.tracks[t].pregap, o.tracks[t].pregap) << t;
        EXPECT_EQ(l.tracks[t].start, o.tracks[t].start) << t;
        EXPECT_EQ(l.tracks[t].end, o.tracks[t].end) << t;
    }
    EXPECT_EQ(l.sessions[0].leadout, 850);
    EXPECT_EQ(l.sessions[1].leadout, end);
    std::vector<u8> a(kRawSectorBytes);
    std::vector<u8> b(kRawSectorBytes);
    for (const s32 lba : {0, 299, 300, 449, 450, 849, 850 + 11250, 850 + 11400, end - 1}) {
        ASSERT_TRUE(image.value()->read_raw(lba, 1, a).ok()) << lba;
        ASSERT_TRUE(cue.value()->read_raw(lba, 1, b).ok()) << lba;
        EXPECT_EQ(a, b) << lba;
    }
}

/// Writes an ISO file as 2048-byte sectors in parts of 1 MiB, and opens the parts as one stream.
TEST(IsoBuster, WritesUserDataInParts) {
    const Folder folder("dc_ibp_parts");
    auto iso = open_disc_image(make_iso(folder, 1500));
    ASSERT_TRUE(iso.ok());
    // An old part with a higher number is removed.
    write_text(folder / "data.ibq05", "old");
    IbpWriteOptions options;
    options.part_bytes = 1 << 20;
    ASSERT_TRUE(write_ibp(folder / "data.ibp", *iso.value(), options).ok());
    EXPECT_EQ(std::filesystem::file_size(folder / "data.ibq"), u64{1} << 20U);
    EXPECT_EQ(std::filesystem::file_size(folder / "data.ibq01"), u64{1} << 20U);
    EXPECT_EQ(std::filesystem::file_size(folder / "data.ibq02"), u64{1500} * 2048 - (u64{2} << 20U));
    EXPECT_FALSE(std::filesystem::exists(folder / "data.ibq03"));
    EXPECT_FALSE(std::filesystem::exists(folder / "data.ibq05"));

    auto info = read_ibp(folder / "data.ibp");
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().block_bytes, 2048U);
    EXPECT_EQ(info.value().read_mode, 2U);
    EXPECT_EQ(info.value().data_files.size(), 3U);
    EXPECT_EQ(info.value().unreadable + info.value().not_read, 0U);

    {
        // The image is closed at the end of the block, so that Windows can rename its files.
        auto image = open_ibp(folder / "data.ibp");
        ASSERT_TRUE(image.ok()) << image.error().message;
        auto source = image.value()->track_source(0);
        ASSERT_TRUE(source.ok());
        ASSERT_EQ(source.value()->block_count(), 1500U);
        std::vector<u8> all(usize{1500} * 2048);
        ASSERT_TRUE(source.value()->read(0, 1500, all).ok());
        EXPECT_EQ(all, read_file(folder / "in.iso"));
    }

    // The other numbering of parts: data01.ibq, data02.ibq.
    std::filesystem::rename(folder / "data.ibq01", folder / "data01.ibq");
    std::filesystem::rename(folder / "data.ibq02", folder / "data02.ibq");
    auto other = read_ibp(folder / "data.ibp");
    ASSERT_TRUE(other.ok());
    EXPECT_EQ(other.value().data_files.size(), 3U);
}

/// Opens an IBP file written from the format description: version 5 with the first track moved to LBA 0, key
/// byte 27h, a track whose mode comes from its sector headers, CD-TEXT, a missing range of the index entry, a scan
/// range and a short IBQ file.
TEST(IsoBuster, OpensAFileOfTheDescription) {
    const Folder folder("dc_ibp_description");
    TestIbp t;
    t.version = 5;
    t.selector = 0xA9;
    t.block = kRawSectorBytes;
    t.read_mode = 3;
    t.sectors = 400;
    t.scan_range = 350;
    // Track 1 starts at LBA 32, stored from 0; track 2 has mode code 00h and Mode 2 sector headers.
    t.records = {{1, 1, 0, 32 + 168, 0x01, 0x14, 32}, {2, 1, 200, 200, 0x00, 0x14, 0}};
    t.cd_text.assign(36, 0);
    t.cd_text[0] = 0x80;
    t.cd_text[4] = 'D';
    t.bitmap.assign(50, 0);
    t.index_kind = 2;
    t.range_first = 100;
    t.range_bits = 10;
    write_file(folder / "x.ibp", t.bytes());
    // The IBQ holds 380 sectors: sectors 380 to 399 were not written.
    std::vector<u8> ibq;
    for (s32 lba = 0; lba < 380; ++lba) {
        const auto s = lba < 200 ? data_sector(lba) : mode2_sector(lba);
        ibq.insert(ibq.end(), s.begin(), s.end());
    }
    write_file(folder / "x.ibq", ibq);

    auto info = read_ibp(folder / "x.ibp");
    ASSERT_TRUE(info.ok()) << info.error().message;
    const auto& i = info.value();
    EXPECT_EQ(i.version, 5U);
    ASSERT_EQ(i.tracks.size(), 2U);
    EXPECT_EQ(i.tracks[0].start, 32U);
    EXPECT_EQ(i.tracks[0].length, 168U);
    EXPECT_EQ(i.unreadable, 10U);
    EXPECT_EQ(i.not_read, 50U);
    EXPECT_EQ(i.cd_text.size(), 36U);

    auto image = open_ibp(folder / "x.ibq");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.tracks.size(), 2U);
    EXPECT_EQ(l.tracks[0].pregap, 0);
    EXPECT_EQ(l.tracks[0].start, 32);
    EXPECT_EQ(l.tracks[0].end, 200);
    EXPECT_EQ(l.tracks[1].mode, TrackMode::mode2);
    EXPECT_EQ(l.tracks[1].end, 400);
    EXPECT_EQ(l.sessions[0].disc_type, 0x20);
    ASSERT_EQ(l.cd_text.size(), 36U);
    EXPECT_EQ(l.cd_text[4], 'D');
    std::vector<u8> raw(kRawSectorBytes);
    ASSERT_TRUE(image.value()->read_raw(99, 1, raw).ok());
    EXPECT_EQ(raw, data_sector(99));
    ASSERT_TRUE(image.value()->read_raw(105, 1, raw).ok());
    EXPECT_EQ(raw, std::vector<u8>(kRawSectorBytes, 0));  // In the missing range.
    ASSERT_TRUE(image.value()->read_raw(300, 1, raw).ok());
    EXPECT_EQ(raw, mode2_sector(300));
    ASSERT_TRUE(image.value()->read_raw(360, 1, raw).ok());
    EXPECT_EQ(raw, std::vector<u8>(kRawSectorBytes, 0));  // After the scan range.
    ASSERT_TRUE(image.value()->read_raw(399, 1, raw).ok());
    EXPECT_EQ(raw, std::vector<u8>(kRawSectorBytes, 0));  // After the end of the IBQ.
}

/// Opens a hard disk image (512-byte sectors, no tracks) as one track of 2048-byte sectors, and tells that a managed
/// clone has its data on a drive.
TEST(IsoBuster, OpensABlockDeviceAndNamesAClone) {
    const Folder folder("dc_ibp_disk");
    TestIbp t;
    t.generic = true;
    t.block = 512;
    t.sectors = 4098;
    t.bitmap.assign((4098 + 7) / 8, 0);
    t.bitmap[1] = 0x01;  // Sector 8 is missing.
    t.index_kind = 3;
    write_file(folder / "disk.ibp", t.bytes());
    std::vector<u8> ibq(usize{4100} * 512);
    for (usize k = 0; k < ibq.size(); ++k) {
        ibq[k] = static_cast<u8>(k / 512 + 1);
    }
    write_file(folder / "disk.ibq", ibq);
    auto image = open_ibp(folder / "disk.ibp");
    ASSERT_TRUE(image.ok()) << image.error().message;
    ASSERT_EQ(image.value()->layout().tracks.size(), 1U);
    EXPECT_EQ(image.value()->layout().tracks[0].end, 1025);
    auto source = image.value()->track_source(0);
    ASSERT_TRUE(source.ok());
    std::vector<u8> s(2048);
    ASSERT_TRUE(source.value()->read(2, 1, s).ok());
    EXPECT_EQ(s[0], 0);     // Sector 8.
    EXPECT_EQ(s[512], 10);  // Sector 9.
    ASSERT_TRUE(source.value()->read(1024, 1, s).ok());
    EXPECT_EQ(s[0], static_cast<u8>(4097));
    EXPECT_EQ(s[512], static_cast<u8>(4098));
    EXPECT_EQ(s[1024], 0);  // After the end of the disk.

    TestIbp clone;
    clone.version = 4;
    clone.clone = 7;
    clone.sectors = 10;
    clone.bitmap.assign(2, 0);
    clone.records = {{1, 1, 0, 10, 0x01, 0x14, 0}};
    write_file(folder / "clone.ibp", clone.bytes());
    auto opened = open_ibp(folder / "clone.ibp");
    ASSERT_FALSE(opened.ok());
    EXPECT_EQ(opened.error().code, ErrorCode::not_found);
    EXPECT_NE(opened.error().message.find("device id 7"), std::string::npos) << opened.error().message;
}

/// Refuses files that are not IBP files, damaged headers and versions that it does not know, and survives damaged
/// files.
TEST(IsoBuster, RefusesDamagedFiles) {
    const Folder folder("dc_ibp_damaged");
    write_text(folder / "none.ibp", "not an IBP file at all, but long enough to have a header block .............");
    EXPECT_EQ(read_ibp(folder / "none.ibp").error().code, ErrorCode::parse);
    EXPECT_EQ(read_ibp(folder / "missing.ibp").error().code, ErrorCode::not_found);
    TestIbp t;
    t.sectors = 100;
    t.records = {{1, 1, 0, 100, 0x01, 0x14, 0}};
    t.bitmap.assign(13, 0);
    auto good = t.bytes();
    write_file(folder / "a.ibq", std::vector<u8>(usize{100} * 2048, 1));

    auto bad = good;
    bad[0x70] ^= 1;
    write_file(folder / "a.ibp", bad);
    EXPECT_EQ(open_ibp(folder / "a.ibp").error().code, ErrorCode::parse);
    t.version = 6;
    write_file(folder / "a.ibp", t.bytes());
    EXPECT_EQ(open_ibp(folder / "a.ibp").error().code, ErrorCode::unsupported);
    t.version = 2;
    t.block = 1000;
    write_file(folder / "a.ibp", t.bytes());
    EXPECT_EQ(open_ibp(folder / "a.ibp").error().code, ErrorCode::unsupported);

    std::mt19937 random(7);
    for (int round = 0; round < 300; ++round) {
        auto damaged = good;
        for (int k = 0; k < 4; ++k) {
            damaged[random() % damaged.size()] = static_cast<u8>(random());
        }
        if (round % 3 == 0) {
            damaged.resize(random() % damaged.size());
        }
        write_file(folder / "a.ibp", damaged);
        auto image = open_ibp(folder / "a.ibp");
        if (image.ok()) {
            std::vector<u8> raw(kRawSectorBytes);
            const auto end = image.value()->layout().end();
            for (s32 lba = 0; lba < std::min(end, 5); ++lba) {
                static_cast<void>(image.value()->read_raw(lba, 1, raw));
            }
        }
    }
}

/// Writes the data track of an ISO file as a debug dump and opens it.
TEST(IsoBuster, WritesAndOpensADebugDump) {
    const Folder folder("dc_ib_dump");
    auto iso = open_disc_image(make_iso(folder, 300));
    ASSERT_TRUE(iso.ok());
    ASSERT_TRUE(write_ib_dump(folder / "drive.ibdat", *iso.value()).ok());
    EXPECT_EQ(std::filesystem::file_size(folder / "drive.ibdat"), 0x30U + 300U * 2048U);
    EXPECT_EQ(std::filesystem::file_size(folder / "drive.ibadr"), 0x1CU + 300U * 8U);
    EXPECT_EQ(detect_image_format(folder / "drive.ibadr"), ImageFormat::isobuster_dump);
    std::filesystem::copy_file(folder / "drive.ibdat", folder / "drive.bin");
    EXPECT_EQ(detect_image_format(folder / "drive.bin"), ImageFormat::isobuster_dump);
    auto info = read_ib_dump(folder / "drive.ibadr");
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().version, 2U);
    EXPECT_EQ(info.value().block_bytes, 2048U);
    EXPECT_EQ(info.value().raw_bytes, 2352U);
    EXPECT_EQ(info.value().medium_blocks, 300U);
    EXPECT_EQ(info.value().blocks, 300U);
    auto image = open_disc_image(folder / "drive.ibdat");
    ASSERT_TRUE(image.ok()) << image.error().message;
    auto source = image.value()->track_source(0);
    ASSERT_TRUE(source.ok());
    std::vector<u8> all(usize{300} * 2048);
    ASSERT_TRUE(source.value()->read(0, 300, all).ok());
    EXPECT_EQ(all, read_file(folder / "in.iso"));
}

/// Opens a version 1 dump of 512-byte blocks read out of order, with a block read twice (the first one wins) and
/// blocks that were not read, and a dump of raw Mode 2 sectors.
TEST(IsoBuster, OpensDumpsOfOtherBlocks) {
    const Folder folder("dc_ib_dump_blocks");
    std::vector<u8> dat(0x30, 0);
    std::memcpy(dat.data(), "ISOBUSTER DEBUG DUMP FILE ", 26);
    put(dat, 0x1A, 1, 2);
    put(dat, 0x1C, 512, 4);
    put(dat, 0x20, 512, 4);
    std::vector<u8> adr(0x1C, 0);
    std::memcpy(adr.data(), "ISOBUSTER DEBUG AD DUMP FILE", 28);
    const std::array<u32, 4> lbas{5, 2, 5, 9};
    for (usize k = 0; k < lbas.size(); ++k) {
        const u32 lba = lbas[k];
        std::vector<u8> block(512, static_cast<u8>(lba + (k >= 2 ? 100 : 0)));
        dat.insert(dat.end(), block.begin(), block.end());
        adr.resize(adr.size() + 4);
        put(adr, adr.size() - 4, lba, 4);
    }
    write_file(folder / "old.ibdat", dat);
    write_file(folder / "old.ibadr", adr);
    auto info = read_ib_dump(folder / "old.ibdat");
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().blocks, 4U);
    EXPECT_EQ(info.value().distinct, 3U);
    auto image = open_ib_dump(folder / "old.ibdat");
    ASSERT_TRUE(image.ok()) << image.error().message;
    // Ten blocks of 512 bytes: three sectors of 2048 bytes.
    EXPECT_EQ(image.value()->layout().tracks[0].end, 3);
    auto source = image.value()->track_source(0);
    ASSERT_TRUE(source.ok());
    std::vector<u8> s(2048);
    ASSERT_TRUE(source.value()->read(1, 1, s).ok());  // Blocks 4 to 7.
    EXPECT_EQ(s[0], 0);
    EXPECT_EQ(s[512], 5);  // The first block of LBA 5, not the second (105).
    ASSERT_TRUE(source.value()->read(0, 1, s).ok());
    EXPECT_EQ(s[1024], 2);
    ASSERT_TRUE(source.value()->read(2, 1, s).ok());
    EXPECT_EQ(s[512], 109);

    std::vector<u8> raw_dat(0x30, 0);
    std::memcpy(raw_dat.data(), "ISOBUSTER DEBUG DUMP FILE ", 26);
    put(raw_dat, 0x1A, 2, 2);
    put(raw_dat, 0x1C, 2352, 4);
    put(raw_dat, 0x28, 20, 8);
    std::vector<u8> raw_adr(0x1C, 0);
    std::memcpy(raw_adr.data(), "ISOBUSTER DEBUG AD DUMP FILE", 28);
    for (s32 lba = 16; lba < 20; ++lba) {
        const auto sector = mode2_sector(lba);
        raw_dat.insert(raw_dat.end(), sector.begin(), sector.end());
        raw_adr.resize(raw_adr.size() + 8);
        put(raw_adr, raw_adr.size() - 8, static_cast<u64>(lba), 8);
    }
    write_file(folder / "raw.ibdat", raw_dat);
    write_file(folder / "raw.ibadr", raw_adr);
    auto raw_image = open_ib_dump(folder / "raw.ibadr");
    ASSERT_TRUE(raw_image.ok()) << raw_image.error().message;
    EXPECT_EQ(raw_image.value()->layout().tracks[0].mode, TrackMode::mode2);
    EXPECT_EQ(raw_image.value()->layout().tracks[0].end, 20);
    std::vector<u8> raw(kRawSectorBytes);
    ASSERT_TRUE(raw_image.value()->read_raw(17, 1, raw).ok());
    EXPECT_EQ(raw, mode2_sector(17));

    put(dat, 0x1A, 3, 2);
    write_file(folder / "old.ibdat", dat);
    EXPECT_EQ(read_ib_dump(folder / "old.ibdat").error().code, ErrorCode::unsupported);
    write_text(folder / "none.ibdat", "no dump");
    EXPECT_FALSE(read_ib_dump(folder / "none.ibdat").ok());
}

}  // namespace
}  // namespace dc::fs
