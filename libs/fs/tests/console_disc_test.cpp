// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/byte_order.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/console_disc.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/track_volume.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "game_disc_images.hpp"

namespace dc::fs {
namespace {

using test::GameFile;
using test::put_text;

/// Gives the bytes of a text.
std::vector<u8> text_bytes(std::string_view text) {
    return {text.begin(), text.end()};
}

/// Makes an ISO 9660 volume of files, with a system identifier and a label.
std::vector<u8> make_iso(const std::vector<GameFile>& files, const std::string& system = {},
                         const std::string& label = "LABEL") {
    IsoBuilder builder;
    DateTime date;
    date.year = 1996;
    date.month = 1;
    date.day = 1;
    for (const auto& f : files) {
        EXPECT_TRUE(builder.add_file("/" + f.path, f.data.size(), date, bytes_reader(f.data)).ok());
    }
    IsoBuildOptions options;
    options.header.system = system;
    options.header.label = label;
    MemorySink sink(kUserSectorBytes);
    EXPECT_TRUE(builder.build(sink, options).ok());
    return sink.bytes();
}

/// Finds the console of an image of 2048-byte sectors, with its ISO 9660 volume when it has one.
ConsoleDiscInfo identify(std::vector<u8> image) {
    MemorySource source(std::move(image), kUserSectorBytes);
    auto iso = open_iso9660(source);
    return identify_console_disc(source, 0, iso.ok() ? &iso.value() : nullptr);
}

/// Makes a PARAM.SFO file of text values.
std::vector<u8> make_sfo(const std::vector<std::pair<std::string, std::string>>& values) {
    std::vector<u8> keys;
    std::vector<u8> data;
    std::vector<u8> out(20 + values.size() * 16);
    for (usize i = 0; i < values.size(); ++i) {
        u8* p = &out[20 + i * 16];
        endian::put_le16(p, static_cast<u16>(keys.size()));
        endian::put_le16(p + 2, 0x0204);
        endian::put_le32(p + 4, static_cast<u32>(values[i].second.size() + 1));
        endian::put_le32(p + 8, static_cast<u32>(values[i].second.size() + 1));
        endian::put_le32(p + 12, static_cast<u32>(data.size()));
        keys.insert(keys.end(), values[i].first.begin(), values[i].first.end());
        keys.push_back(0);
        data.insert(data.end(), values[i].second.begin(), values[i].second.end());
        data.push_back(0);
    }
    put_text(out, 1, "PSF");
    endian::put_le32(&out[8], static_cast<u32>(out.size()));
    endian::put_le32(&out[12], static_cast<u32>(out.size() + keys.size()));
    endian::put_le32(&out[16], static_cast<u32>(values.size()));
    out.insert(out.end(), keys.begin(), keys.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

/// The Sega discs have their facts in the first sector.
TEST(ConsoleDisc, ReadsSegaHeaders) {
    auto mega = make_iso({{"A.BIN", {1}}});
    put_text(mega, 0, "SEGADISCSYSTEM  ");
    put_text(mega, 0x100, "SEGA MEGA DRIVE ");
    put_text(mega, 0x110, "(C)T-99 1993.OCT");
    put_text(mega, 0x120, "NIHON");
    put_text(mega, 0x150, "WORLD   TITLE   ");
    put_text(mega, 0x180, "GM T-99015 -00");
    put_text(mega, 0x1F0, "JU ");
    auto info = identify(mega);
    EXPECT_EQ(info.system, ConsoleSystem::mega_cd);
    EXPECT_EQ(info.title, "WORLD TITLE");
    EXPECT_EQ(info.product, "GM T-99015 -00");
    EXPECT_EQ(info.region, "Japan, USA");
    put_text(mega, 0x100, "SEGA 32X        ");
    EXPECT_EQ(identify(mega).system, ConsoleSystem::mega_cd_32x);

    auto saturn = make_iso({{"A.BIN", {1}}});
    put_text(saturn, 0, "SEGA SEGASATURN SEGA ENTERPRISESGS-9999   V1.00319960101CD-1/1  JTUE      ");
    put_text(saturn, 0x60, "SATURN TEST");
    info = identify(saturn);
    EXPECT_EQ(info.system, ConsoleSystem::saturn);
    EXPECT_EQ(info.product, "GS-9999");
    EXPECT_EQ(info.version, "V1.003");
    EXPECT_EQ(info.date, "19960101");
    EXPECT_EQ(info.region, "Japan, Asia, USA, Europe");
    EXPECT_EQ(info.title, "SATURN TEST");

    auto dreamcast = make_iso({{"A.BIN", {1}}});
    put_text(dreamcast, 0, "SEGA SEGAKATANA SEGA ENTERPRISES8B40 GD-ROM1/1  JUE     E000F10 HDR-0099  V1.00019990909");
    put_text(dreamcast, 0x60, "1ST_READ.BIN    ");
    put_text(dreamcast, 0x80, "DREAM TEST");
    info = identify(dreamcast);
    EXPECT_EQ(info.system, ConsoleSystem::dreamcast);
    EXPECT_EQ(info.product, "HDR-0099");
    EXPECT_EQ(info.version, "V1.000");
    EXPECT_EQ(info.date, "19990909");
    EXPECT_EQ(info.boot_file, "1ST_READ.BIN");
    EXPECT_EQ(info.title, "DREAM TEST");
}

/// The Sony discs have their facts in small files.
TEST(ConsoleDisc, ReadsSonyFiles) {
    auto info = identify(make_iso({{"SYSTEM.CNF", text_bytes("BOOT = cdrom:\\SLUS_005.94;1\r\nTCB = 4\r\n")}}));
    EXPECT_EQ(info.system, ConsoleSystem::playstation);
    EXPECT_EQ(info.product, "SLUS-00594");
    EXPECT_EQ(info.region, "USA");

    info = identify(make_iso({{"SYSTEM.CNF", text_bytes("BOOT2 = cdrom0:\\SLES_500.01;1\r\nVER = 1.02\r\n")}}));
    EXPECT_EQ(info.system, ConsoleSystem::playstation2);
    EXPECT_EQ(info.product, "SLES-50001");
    EXPECT_EQ(info.region, "Europe");
    EXPECT_EQ(info.version, "1.02");

    info = identify(make_iso({{"PSX.EXE", {1}}}, "PLAYSTATION"));
    EXPECT_EQ(info.system, ConsoleSystem::playstation);
    EXPECT_EQ(info.boot_file, "PSX.EXE");
    // A program for another system can have the same name.
    EXPECT_FALSE(identify(make_iso({{"PSX.EXE", {1}}}, "WIN32")).known());

    info = identify(make_iso({{"UMD_DATA.BIN", text_bytes("ULUS-10041|0|1")},
                              {"PSP_GAME/PARAM.SFO", make_sfo({{"DISC_ID", "ULUS10041"}, {"TITLE", "Umd Test"}})}}));
    EXPECT_EQ(info.system, ConsoleSystem::psp);
    EXPECT_EQ(info.product, "ULUS10041");
    EXPECT_EQ(info.title, "Umd Test");

    info = identify(make_iso({{"UMD_DATA.BIN", text_bytes("ULJS-00001|0|1")}}));
    EXPECT_EQ(info.product, "ULJS-00001");
    EXPECT_EQ(info.region, "Japan");

    info = identify(make_iso(
        {{"PS3_DISC.SFB", {1}},
         {"PS3_GAME/PARAM.SFO", make_sfo({{"TITLE", "Blu Test"}, {"TITLE_ID", "BLES00001"}, {"VERSION", "01.00"}})}}));
    EXPECT_EQ(info.system, ConsoleSystem::playstation3);
    EXPECT_EQ(info.product, "BLES00001");
    EXPECT_EQ(info.version, "01.00");
    EXPECT_EQ(info.region, "Europe");
}

/// A PARAM.SFO file with places outside the file gives no text.
TEST(ConsoleDisc, IgnoresADamagedParameterFile) {
    auto sfo = make_sfo({{"TITLE", "X"}});
    endian::put_le32(&sfo[12], 0xFFFFFFF0);
    endian::put_le32(&sfo[16], 0xFFFFFFFF);
    const auto info = identify(make_iso({{"PS3_DISC.SFB", {1}}, {"PS3_GAME/PARAM.SFO", sfo}}));
    EXPECT_EQ(info.system, ConsoleSystem::playstation3);
    EXPECT_TRUE(info.title.empty());
}

/// Some systems have a file in the root folder or an identifier that only their discs have.
TEST(ConsoleDisc, FindsMarkerFilesAndIdentifiers) {
    EXPECT_EQ(identify(make_iso({{"IPL.TXT", {1}}})).system, ConsoleSystem::neo_geo_cd);
    EXPECT_EQ(identify(make_iso({{"CONTROL.TAT", {1}}})).system, ConsoleSystem::vis);
    EXPECT_EQ(identify(make_iso({{"CDTV.TM", {1}}}, "CDTV")).system, ConsoleSystem::cdtv);
    EXPECT_EQ(identify(make_iso({{"CDTV.TM", {1}}, {"CD32.TM", {1}}}, "CDTV")).system, ConsoleSystem::amiga_cd32);
    EXPECT_EQ(identify(make_iso({{"A.AJS", {1}}}, "ASAHI-CDV")).system, ConsoleSystem::playdia);
    auto towns = make_iso({{"A.EXP", {1}}});
    put_text(towns, 0, "IPL4");
    EXPECT_EQ(identify(towns).system, ConsoleSystem::fm_towns);
    EXPECT_EQ(identify(towns).title, "LABEL");
    EXPECT_FALSE(identify(make_iso({{"README.TXT", {1}}}, "WIN32")).known());
}

/// The discs with their own file systems, and the encrypted Wii U disc.
TEST(ConsoleDisc, FindsDiscsWithTheirOwnFileSystems) {
    EXPECT_EQ(identify(test::make_opera_disc({{"LaunchMe", {1}}})).system, ConsoleSystem::three_do);
    EXPECT_EQ(identify(test::make_xdvdfs_disc({{"default.xex", {1}}})).system, ConsoleSystem::xbox360);
    EXPECT_EQ(identify(test::make_xdvdfs_disc({{"default.xbe", {1}}})).system, ConsoleSystem::xbox);
    const auto cube = identify(test::make_nintendo_disc({}));
    EXPECT_EQ(cube.system, ConsoleSystem::gamecube);
    EXPECT_EQ(cube.product, "GTSE99");
    EXPECT_EQ(cube.region, "USA");
    EXPECT_EQ(cube.version, "1.01");
    EXPECT_EQ(identify(test::make_nintendo_disc({}, true)).system, ConsoleSystem::wii);
    std::vector<u8> wii_u(4 * 2048);
    put_text(wii_u, 0, "WUP-P-TSTE-00");
    EXPECT_EQ(identify(wii_u).system, ConsoleSystem::wii_u);
    EXPECT_EQ(identify(wii_u).product, "WUP-P-TSTE");
}

/// The first bytes of a PC Engine data track of some sectors. The program is sectors 2 to 4.
std::vector<u8> make_pc_engine_track(usize sectors) {
    std::vector<u8> out(sectors * kUserSectorBytes);
    out[kUserSectorBytes + 2] = 2;
    out[kUserSectorBytes + 3] = 3;
    put_text(out, kUserSectorBytes + 0x20, "PC Engine CD-ROM SYSTEM");
    put_text(out, kUserSectorBytes + 0x6A, "ENGINE TEST     ");
    return out;
}

/// PC Engine and PC-FX discs give the place of their program on the disc.
TEST(ConsoleDisc, FindsTheProgramsOfDiscsWithoutAFileSystem) {
    // The data track starts at sector 5.
    std::vector<u8> disc(5 * kUserSectorBytes);
    const auto track = make_pc_engine_track(10);
    disc.insert(disc.end(), track.begin(), track.end());
    MemorySource source(disc, kUserSectorBytes);
    auto info = identify_console_disc(source, 5, nullptr);
    EXPECT_EQ(info.system, ConsoleSystem::pc_engine);
    EXPECT_TRUE(info.tracks_only());
    EXPECT_EQ(info.title, "ENGINE TEST");
    ASSERT_EQ(info.programs.size(), 1U);
    EXPECT_EQ(info.programs[0].lba, 7);
    EXPECT_EQ(info.programs[0].sectors, 3U);

    std::vector<u8> fx(10 * kUserSectorBytes);
    put_text(fx, 0, "PC-FX:Hu_CD-ROM ");
    put_text(fx, 2048, "FX TEST");
    endian::put_le32(&fx[2048 + 0x20], 2);
    endian::put_le32(&fx[2048 + 0x24], 100);  // Past the end of the disc: no program.
    put_text(fx, 2048 + 0x34, "MAKER");
    info = identify(fx);
    EXPECT_EQ(info.system, ConsoleSystem::pc_fx);
    EXPECT_EQ(info.title, "FX TEST");
    EXPECT_EQ(info.maker, "MAKER");
    EXPECT_TRUE(info.programs.empty());
}

/// Makes a track of a layout.
ImageTrack make_track(int number, int session, TrackMode mode, s32 start, s32 end) {
    ImageTrack t;
    t.number = number;
    t.session = session;
    t.mode = mode;
    t.control = mode == TrackMode::audio ? 0 : kControlData;
    t.pregap = start;
    t.start = start;
    t.end = end;
    return t;
}

/// Makes an image in memory of raw sectors that follow each other in the bytes, one extent for each track.
std::unique_ptr<DiscImage> make_image(DiscLayout layout, std::vector<u8> bytes) {
    std::vector<ImageExtent> extents;
    u64 offset = 0;
    for (const auto& t : layout.tracks) {
        ImageExtent e;
        e.first = t.start;
        e.count = static_cast<u32>(t.end - t.start);
        e.offset = offset;
        e.mode = t.mode;
        offset += u64{e.count} * kRawSectorBytes;
        extents.push_back(e);
    }
    /// Copies bytes of the buffer.
    ImageReader reader = [data = std::move(bytes)](u64 at, std::span<u8> out) -> Result<void> {
        if (at + out.size() > data.size()) {
            return fail(ErrorCode::io, "past the end");
        }
        std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(at), out.size(), out.begin());
        return {};
    };
    return std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{"memory"},
                                       std::vector<ImageReader>{std::move(reader)}, std::move(extents));
}

/// Reads a file of a volume in parts of a size.
std::vector<u8> read_in_parts(Volume& volume, const Entry& file, usize part) {
    std::vector<u8> out;
    std::vector<u8> buffer(part);
    while (true) {
        const auto n = volume.read(file, out.size(), buffer);
        EXPECT_TRUE(n.ok());
        if (!n.ok() || n.value() == 0) {
            return out;
        }
        out.insert(out.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(n.value()));
    }
}

/// The program of a Jaguar disc is in audio sectors of the second session, also with swapped bytes.
TEST(ConsoleDisc, FindsAJaguarDisc) {
    for (const bool swapped : {false, true}) {
        DiscLayout layout;
        layout.sessions = {{1, 10, 0}, {2, 40, 0}};
        layout.tracks = {make_track(1, 1, TrackMode::audio, 0, 10), make_track(2, 2, TrackMode::audio, 20, 40)};
        std::vector<u8> bytes(30 * kRawSectorBytes, 0x11);
        std::string header = "xATARI APPROVED DATA HEADER ATRI ";
        if (swapped) {
            for (usize i = 0; i + 1 < header.size(); i += 2) {
                std::swap(header[i], header[i + 1]);
            }
        }
        put_text(bytes, 11 * kRawSectorBytes, header);
        auto image = make_image(layout, bytes);
        const auto info = identify_audio_disc(*image);
        EXPECT_EQ(info.system, ConsoleSystem::jaguar_cd);

        TrackVolume volume(*image, info);
        const auto files = volume.list(volume.root());
        ASSERT_TRUE(files.ok());
        ASSERT_EQ(files.value().size(), 2U);
        EXPECT_EQ(files.value()[0].name, "Track 01.wav");
        EXPECT_EQ(files.value()[1].name, "Track 02.bin");
        const auto program = read_in_parts(volume, files.value()[1], 5000);
        EXPECT_TRUE(std::equal(program.begin(), program.end(), bytes.begin() + 10 * kRawSectorBytes, bytes.end()));
    }
    DiscLayout layout;
    layout.sessions = {{1, 10, 0}};
    layout.tracks = {make_track(1, 1, TrackMode::audio, 0, 10)};
    EXPECT_FALSE(identify_audio_disc(*make_image(layout, std::vector<u8>(10 * kRawSectorBytes))).known());
}

/// The tracks of a PC Engine disc show as a program, a WAV file and an ISO file, and read in parts of any size.
TEST(TrackVolume, GivesTheTracksAsFiles) {
    const auto data = make_pc_engine_track(50);
    DiscLayout layout;
    layout.sessions = {{1, 60, 0}};
    layout.tracks = {make_track(1, 1, TrackMode::audio, 0, 10), make_track(2, 1, TrackMode::mode1, 10, 60)};
    std::vector<u8> bytes(60 * kRawSectorBytes, 0x22);
    for (usize i = 0; i < 50; ++i) {
        encode_mode1_sector(static_cast<u32>(10 + i),
                            std::span<const u8, kUserSectorBytes>(&data[i * kUserSectorBytes], kUserSectorBytes),
                            std::span<u8, kRawSectorBytes>(&bytes[(10 + i) * kRawSectorBytes], kRawSectorBytes));
    }
    auto image = make_image(layout, bytes);
    ConsoleDiscInfo info;
    info.system = ConsoleSystem::pc_engine;
    info.programs = {{"Boot program.bin", 12, 3}};
    TrackVolume volume(*image, info);
    const auto files = volume.list(volume.root());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 3U);
    for (const usize part : {usize{1000}, usize{100'000}}) {
        const auto program = read_in_parts(volume, files.value()[0], part);
        ASSERT_EQ(program.size(), 3U * kUserSectorBytes);
        EXPECT_TRUE(std::equal(program.begin(), program.end(), data.begin() + 2 * kUserSectorBytes));
        const auto wav = read_in_parts(volume, files.value()[1], part);
        ASSERT_EQ(wav.size(), kRawSectorHeaderBytes + 10 * kRawSectorBytes);
        EXPECT_EQ(std::memcmp(wav.data(), "RIFF", 4), 0);
        EXPECT_EQ(std::memcmp(&wav[8], "WAVEfmt ", 8), 0);
        EXPECT_EQ(endian::le32(&wav[40]), 10U * kRawSectorBytes);
        EXPECT_TRUE(std::equal(wav.begin() + kRawSectorHeaderBytes, wav.end(), bytes.begin()));
        EXPECT_EQ(files.value()[2].name, "Track 02.iso");
        EXPECT_EQ(read_in_parts(volume, files.value()[2], part), data);
    }
    EXPECT_EQ(volume.list(files.value()[0]).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(volume.read(volume.root(), 0, bytes).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::fs
