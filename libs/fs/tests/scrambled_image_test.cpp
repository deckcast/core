// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/scrambled_image.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

using Sector = std::array<u8, kRawSectorBytes>;

/// The first sectors and the end of the parts of the test disc: a Mode 1 track, an audio track with a pregap and an
/// index 2, the lead-out, then a second session with a Mode 2 track.
constexpr s32 kPregap2 = 300;
constexpr s32 kStart2 = 450;
constexpr s32 kIndex2 = 600;
constexpr s32 kEnd1 = 800;
constexpr s32 kStart3 = kEnd1 + 11400;
constexpr s32 kEnd2 = kStart3 + 200;

/// Gives the sector of the test disc at an LBA, without the scrambler: zeros outside the tracks.
Sector disc_sector(s32 lba, bool two_sessions) {
    Sector raw{};
    std::array<u8, kUserSectorBytes> user{};
    for (usize i = 0; i < user.size(); ++i) {
        user[i] = static_cast<u8>(i * 7 + static_cast<usize>(lba));
    }
    if (lba >= 0 && lba < kPregap2) {
        encode_mode1_sector(static_cast<u32>(lba), user, raw);
    } else if (lba >= kPregap2 && lba < kEnd1) {
        for (usize i = 0; i < raw.size(); ++i) {
            raw[i] = static_cast<u8>(i * 13 + static_cast<usize>(lba) * 3 + 1);
        }
    } else if (two_sessions && lba >= kStart3 && lba < kEnd2) {
        encode_mode2_form1_sector(static_cast<u32>(lba), XaSubheader{}, user, raw);
    }
    return raw;
}

/// Tells if a sector of the test disc is a data sector.
bool is_data(s32 lba) {
    return (lba >= 0 && lba < kPregap2) || lba >= kStart3;
}

/// Gives the 96 packed bytes of the sub-channel of a sector of the first session.
std::array<u8, kSubchannelBytes> disc_sub(s32 lba) {
    std::array<u8, kSubchannelBytes> sub{};
    u8* q = sub.data() + 12;
    const bool track2 = lba >= kPregap2;
    q[0] = track2 ? 0x01 : 0x41;
    q[1] = lba >= kEnd1 ? 0xAA : track2 ? 2 : 1;
    q[2] = track2 && lba < kStart2 ? 0 : lba >= kIndex2 && lba < kEnd1 ? 2 : 1;
    const auto msf = lba_to_msf(lba);
    std::transform(msf.begin(), msf.end(), q + 7, [](u8 v) { return to_bcd(v); });
    const u16 crc = cd_crc16(std::span<const u8>(q, 10));
    q[10] = static_cast<u8>(crc >> 8U);
    q[11] = static_cast<u8>(crc & 0xFFU);
    return sub;
}

/// How write_dump() writes the main channel.
struct DumpOptions {
    s32 first{-static_cast<s32>(kScramLeadInSectors)};  ///< The LBA of the first sector of the file.
    s32 offset_bytes{0};                                ///< The write offset in bytes.
    bool scrambled{true};                               ///< Data sectors with the scrambler.
    bool two_sessions{false};                           ///< The second session.
};

/// A folder with the files of one dump, removed at the end.
class Dump {
public:
    /// Makes an empty folder with a name.
    explicit Dump(const std::string& name) : path_(std::filesystem::temp_directory_path() / ("dc_scram_" + name)) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    /// Removes the folder.
    ~Dump() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    Dump(const Dump&) = delete;
    Dump& operator=(const Dump&) = delete;

    /// Gives the path of a file of the dump.
    [[nodiscard]] std::filesystem::path file(const char* name) const { return path_ / name; }

    /// Writes bytes to a file at an offset of it. The bytes before the offset are zeros.
    void write(const char* name, const std::vector<u8>& bytes, u64 offset = 0) const {
        std::ofstream out(file(name), std::ios::binary | std::ios::trunc);
        out.seekp(static_cast<std::streamoff>(offset));
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    /// Writes the main channel. The lead-in is a hole in the file, so the file is small on the disk.
    void write_main(const char* name, const DumpOptions& options) const {
        std::vector<u8> bytes;
        for (s32 lba = 0; lba < (options.two_sessions ? kEnd2 : kEnd1) + 100; ++lba) {
            auto s = disc_sector(lba, options.two_sessions);
            if (options.scrambled && is_data(lba)) {
                scramble_cd_sector(s);
            }
            bytes.insert(bytes.end(), s.begin(), s.end());
        }
        s64 at = -s64{options.first} * kRawSectorBytes + options.offset_bytes;
        if (at < 0) {
            bytes.erase(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(-at));
            at = 0;
        }
        write(name, bytes, static_cast<u64>(at));
    }

    /// Writes the sub-channel of the first session, raw or packed, from the LBA first.
    void write_sub(const char* name, bool raw, s32 first) const {
        std::vector<u8> bytes;
        for (s32 lba = 0; lba < kEnd1 + 100; ++lba) {
            auto s = disc_sub(lba);
            if (raw) {
                std::array<u8, kSubchannelBytes> r{};
                unpack_subchannel(s, r);
                s = r;
            }
            bytes.insert(bytes.end(), s.begin(), s.end());
        }
        write(name, bytes, static_cast<u64>(-first) * kSubchannelBytes);
    }

    /// Writes the full TOC, with or without the 4-byte header.
    void write_full_toc(bool two_sessions, bool header) const {
        std::vector<u8> toc;
        const auto add = [&](u8 session, u8 control, u8 point, std::array<u8, 3> p) {
            const std::array<u8, 11> d{session, static_cast<u8>(0x10U | control), 0, point, 0, 0, 0, 0, p[0], p[1],
                                       p[2]};
            toc.insert(toc.end(), d.begin(), d.end());
        };
        add(1, 4, 0xA0, {1, 0, 0});
        add(1, 0, 0xA1, {2, 0, 0});
        add(1, 0, 0xA2, lba_to_msf(kEnd1));
        add(1, 4, 1, lba_to_msf(0));
        add(1, 0, 2, lba_to_msf(kStart2));
        if (two_sessions) {
            add(2, 4, 0xA0, {3, 0x20, 0});
            add(2, 4, 0xA1, {3, 0, 0});
            add(2, 4, 0xA2, lba_to_msf(kEnd2));
            add(2, 4, 3, lba_to_msf(kStart3));
        }
        if (header) {
            const std::array<u8, 4> h{0, static_cast<u8>(toc.size() + 2), 1, static_cast<u8>(two_sessions ? 2 : 1)};
            toc.insert(toc.begin(), h.begin(), h.end());
        }
        write("disc.fulltoc", toc);
    }

private:
    std::filesystem::path path_;
};

/// Compares each sector of the tracks of an image with the test disc.
void expect_disc(DiscImage& image, bool two_sessions) {
    Sector raw{};
    for (const auto& t : image.layout().tracks) {
        for (s32 lba = t.pregap; lba < t.end; ++lba) {
            const auto r = image.read_raw(lba, 1, raw);
            ASSERT_TRUE(r) << r.error().message;
            ASSERT_EQ(raw, disc_sector(lba, two_sessions)) << "LBA " << lba;
        }
    }
}

/// Checks the first session of the test disc with the facts of the sub-channel.
void expect_first_session(const DiscLayout& l) {
    ASSERT_GE(l.tracks.size(), 2U);
    EXPECT_EQ(l.sessions[0].leadout, kEnd1);
    EXPECT_EQ(l.tracks[0].mode, TrackMode::mode1);
    EXPECT_EQ(l.tracks[0].start, 0);
    EXPECT_EQ(l.tracks[0].end, kPregap2);
    EXPECT_EQ(l.tracks[1].mode, TrackMode::audio);
    EXPECT_EQ(l.tracks[1].pregap, kPregap2);
    EXPECT_EQ(l.tracks[1].start, kStart2);
    EXPECT_EQ(l.tracks[1].end, kEnd1);
    EXPECT_EQ(l.tracks[1].indexes, std::vector<s32>{kIndex2});
}

/// The sequence starts with the bytes of ECMA-130 Annex B, does not change the sync, and is its own inverse.
TEST(ScrambledImage, ScramblerHasTheSequenceOfTheStandard) {
    Sector s{};
    scramble_cd_sector(s);
    EXPECT_TRUE(std::all_of(s.begin(), s.begin() + 12, [](u8 b) { return b == 0; }));
    const std::array<u8, 12> expected{0x01, 0x80, 0x00, 0x60, 0x00, 0x28, 0x00, 0x1E, 0x80, 0x08, 0x60, 0x06};
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), s.begin() + 12));
    scramble_cd_sector(s);
    EXPECT_EQ(s, Sector{});
}

/// A redumper dump with a TOC and a sub-channel gives each sector, for positive and negative write offsets.
TEST(ScrambledImage, FindsTheWriteOffset) {
    for (const s32 offset : {0, 48, -2588, 4 * 5000}) {
        SCOPED_TRACE(offset);
        const Dump dump("offset");
        dump.write_main("disc.scram", {.offset_bytes = offset});
        dump.write_full_toc(false, true);
        dump.write_sub("disc.subcode", true, -static_cast<s32>(kScramLeadInSectors));
        EXPECT_EQ(detect_image_format(dump.file("disc.scram")), ImageFormat::scrambled);
        auto image = open_disc_image(dump.file("disc.scram"));
        ASSERT_TRUE(image) << image.error().message;
        expect_first_session(image.value()->layout());
        EXPECT_FALSE(image.value()->layout().estimated);
        expect_disc(*image.value(), false);
        ASSERT_TRUE(image.value()->has_subchannel());
        std::array<u8, kSubchannelBytes> sub{};
        ASSERT_TRUE(image.value()->read_subchannel(500, 1, sub));
        EXPECT_EQ(sub, disc_sub(500));
    }
}

/// Two sessions, a TOC without its header, and no sub-channel: the second session has its mode and its pregap.
TEST(ScrambledImage, OpensTwoSessions) {
    const Dump dump("sessions");
    dump.write_main("disc.scram", {.offset_bytes = -24, .two_sessions = true});
    dump.write_full_toc(true, false);
    auto image = open_disc_image(dump.file("disc.scram"));
    ASSERT_TRUE(image) << image.error().message;
    const auto& l = image.value()->layout();
    ASSERT_EQ(l.sessions.size(), 2U);
    EXPECT_EQ(l.sessions[1].disc_type, 0x20);
    ASSERT_EQ(l.tracks.size(), 3U);
    EXPECT_EQ(l.tracks[2].session, 2);
    EXPECT_EQ(l.tracks[2].mode, TrackMode::mode2);
    EXPECT_EQ(l.tracks[2].pregap, kStart3 - 150);
    EXPECT_FALSE(image.value()->has_subchannel());
    expect_disc(*image.value(), true);
}

/// A .scrap file has data sectors without the scrambler: the reader does not change them.
TEST(ScrambledImage, KeepsPlainDataSectors) {
    const Dump dump("scrap");
    dump.write_main("disc.scrap", {.offset_bytes = 12, .scrambled = false});
    dump.write_full_toc(false, true);
    auto image = open_disc_image(dump.file("disc.scrap"));
    ASSERT_TRUE(image) << image.error().message;
    expect_disc(*image.value(), false);
}

/// A .scm file starts at LBA 0 and has a CCD file and a packed SUB file.
TEST(ScrambledImage, OpensADiscImageCreatorDump) {
    const Dump dump("scm");
    dump.write_main("disc.scm", {.first = 0});
    dump.write_sub("disc.sub", false, 0);
    DiscLayout layout;
    layout.sessions = {{1, kEnd1, 0}};
    layout.tracks.resize(2);
    layout.tracks[0].mode = TrackMode::mode1;
    layout.tracks[0].control = kControlData;
    layout.tracks[0].end = kPregap2;
    layout.tracks[1].number = 2;
    layout.tracks[1].pregap = kPregap2;
    layout.tracks[1].start = kStart2;
    layout.tracks[1].end = kEnd1;
    layout.tracks[1].indexes = {kIndex2};
    const std::string ccd = format_ccd(layout);
    dump.write("disc.ccd", {ccd.begin(), ccd.end()});
    auto image = open_disc_image(dump.file("disc.scm"));
    ASSERT_TRUE(image) << image.error().message;
    expect_first_session(image.value()->layout());
    EXPECT_TRUE(image.value()->has_subchannel());
    expect_disc(*image.value(), false);
}

/// The TOC of format 0 is used when there is no full TOC, with times or with LBAs.
TEST(ScrambledImage, ReadsATocOfFormat0) {
    for (const bool times : {true, false}) {
        SCOPED_TRACE(times);
        const Dump dump("toc0");
        dump.write_main("disc.scram", {});
        std::vector<u8> toc{0, 26, 1, 2};
        const auto add = [&](u8 control, u8 track, s32 lba) {
            const auto msf = lba_to_msf(lba);
            const auto v = static_cast<u32>(lba);
            const std::array<u8, 8> d{0,
                                      static_cast<u8>(0x10U | control),
                                      track,
                                      0,
                                      0,
                                      times ? msf[0] : static_cast<u8>(v >> 16U),
                                      times ? msf[1] : static_cast<u8>(v >> 8U),
                                      times ? msf[2] : static_cast<u8>(v)};
            toc.insert(toc.end(), d.begin(), d.end());
        };
        add(4, 1, 0);
        add(0, 2, kStart2);
        add(0, 0xAA, kEnd1);
        dump.write("disc.toc", toc);
        auto image = open_disc_image(dump.file("disc.scram"));
        ASSERT_TRUE(image) << image.error().message;
        const auto& l = image.value()->layout();
        ASSERT_EQ(l.tracks.size(), 2U);
        EXPECT_EQ(l.tracks[1].start, kStart2);
        EXPECT_EQ(l.end(), kEnd1);
        expect_disc(*image.value(), false);
    }
}

/// Without a TOC, the layout comes from the sub-channel up to the lead-out, else from the headers.
TEST(ScrambledImage, OpensWithoutAToc) {
    const Dump dump("no_toc");
    dump.write_main("disc.scram", {.offset_bytes = 100});
    {
        auto image = open_disc_image(dump.file("disc.scram"));
        ASSERT_TRUE(image) << image.error().message;
        const auto& l = image.value()->layout();
        EXPECT_TRUE(l.estimated);
        ASSERT_EQ(l.tracks.size(), 2U);
        EXPECT_EQ(l.tracks[0].end, kPregap2);
        Sector raw{};
        ASSERT_TRUE(image.value()->read_raw(7, 1, raw));
        EXPECT_EQ(raw, disc_sector(7, false));
    }
    dump.write_sub("disc.subcode", true, -static_cast<s32>(kScramLeadInSectors));
    auto image = open_disc_image(dump.file("disc.scram"));
    ASSERT_TRUE(image) << image.error().message;
    EXPECT_FALSE(image.value()->layout().estimated);
    expect_first_session(image.value()->layout());
    expect_disc(*image.value(), false);
}

/// A sector with a damaged sync still loses its scrambler; a sector that was not read stays zeros.
TEST(ScrambledImage, KeepsDamagedSectors) {
    const Dump dump("damaged");
    dump.write_main("disc.scram", {});
    dump.write_full_toc(false, true);
    {
        std::fstream f(dump.file("disc.scram"), std::ios::binary | std::ios::in | std::ios::out);
        const auto at = [](s32 lba) {
            return static_cast<std::streamoff>((s64{kScramLeadInSectors} + lba) * kRawSectorBytes);
        };
        f.seekp(at(20) + 3);
        f.put(0);
        f.seekp(at(30));
        const Sector zeros{};
        f.write(reinterpret_cast<const char*>(zeros.data()), zeros.size());
    }
    auto image = open_disc_image(dump.file("disc.scram"));
    ASSERT_TRUE(image) << image.error().message;
    Sector raw{};
    ASSERT_TRUE(image.value()->read_raw(20, 1, raw));
    auto expected = disc_sector(20, false);
    expected[3] = 0;
    EXPECT_EQ(raw, expected);
    ASSERT_TRUE(image.value()->read_raw(30, 1, raw));
    EXPECT_EQ(raw, Sector{});
}

/// A data track without any data sector, a missing file and an empty file give errors.
TEST(ScrambledImage, RefusesUnusableFiles) {
    const Dump dump("bad");
    EXPECT_EQ(open_scrambled_image(dump.file("disc.scram")).error().code, ErrorCode::not_found);
    dump.write("disc.scram", {});
    EXPECT_EQ(open_scrambled_image(dump.file("disc.scram")).error().code, ErrorCode::parse);
    dump.write("disc.scram", std::vector<u8>(usize{kEnd1} * kRawSectorBytes, 0x11));
    dump.write_full_toc(false, true);
    EXPECT_EQ(open_scrambled_image(dump.file("disc.scram")).error().code, ErrorCode::parse);
}

}  // namespace
}  // namespace dc::fs
