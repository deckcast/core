// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/formats/wav.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <deckcast/disc_jobs/cue_burn.hpp>
#include "emulated_burner.hpp"
#include "reading_burner.hpp"
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

/// The sample frames in one sector.
constexpr s64 kSectorFrames = static_cast<s64>(cd::samples_per_sector);

using cd::test::BurnerState;
using cd::test::make_drive;

/// Gives the test sample of a frame and a channel in a file with a seed: a ramp that does not repeat
/// within a sector, so that a move of one sample shows.
s16 test_sample(int seed, s64 frame, int channel) {
    return static_cast<s16>(((frame * 7 + channel * 3001 + seed * 1009) % 60000) - 30000);
}

/// Gives the 16-bit little-endian stereo bytes of frames of a seed.
std::vector<u8> test_bytes(int seed, s64 frames) {
    std::vector<u8> out;
    out.reserve(static_cast<usize>(frames) * 4);
    for (s64 f = 0; f < frames; ++f) {
        for (int c = 0; c < 2; ++c) {
            const auto bits = static_cast<u16>(test_sample(seed, f, c));
            out.push_back(static_cast<u8>(bits & 0xFFU));
            out.push_back(static_cast<u8>(bits >> 8U));
        }
    }
    return out;
}

/// Writes a 16-bit WAV file of CD audio with the test samples of a seed.
std::filesystem::path write_wav(const std::filesystem::path& file, int seed, s64 frames) {
    formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(static_cast<usize>(frames) * 2);
    for (s64 f = 0; f < frames; ++f) {
        for (int c = 0; c < 2; ++c) {
            audio.samples[static_cast<usize>(f * 2 + c)] = static_cast<f32>(test_sample(seed, f, c)) / 32768.0F;
        }
    }
    EXPECT_TRUE(formats::write_wav(file, audio, formats::SampleFormat::int16).ok());
    return file;
}

using test::write_file;

using test::write_text;

/// Gives the program area that the emulated writer has, from LBA 0, as one byte string.
std::vector<u8> program_area(const BurnerState& state) {
    std::vector<u8> out;
    for (const auto& [lba, sector] : state.sectors) {
        if (lba >= 0) {
            out.insert(out.end(), sector.begin(), sector.end());
        }
    }
    return out;
}

/// Gives silence of a number of frames.
std::vector<u8> silence(s64 frames) {
    return std::vector<u8>(static_cast<usize>(frames) * 4, 0);
}

/// Appends bytes.
void append(std::vector<u8>& to, const std::vector<u8>& bytes) {
    to.insert(to.end(), bytes.begin(), bytes.end());
}

/// The frames of 5 seconds.
constexpr s64 kFive = 5 * 44100;

/// Checks a sheet with one WAV file and three tracks: the layout, the indexes, the flags, the
/// CD-TEXT and the audio on the disc.
TEST(CueBurn, OneFileThreeTracks) {
    test::TestDir dir;
    write_wav(dir.path() / "album.wav", 1, 3 * kFive);
    write_text(dir.path() / "album.cue",
               "CATALOG 0724384960650\r\n"
               "PERFORMER \"The Example Band\"\r\n"
               "TITLE \"An Album\"\r\n"
               "FILE \"album.wav\" WAVE\r\n"
               "  TRACK 01 AUDIO\r\n"
               "    TITLE \"One\"\r\n"
               "    ISRC GBAYE9900001\r\n"
               "    INDEX 01 00:00:00\r\n"
               "  TRACK 02 AUDIO\r\n"
               "    TITLE \"Two\"\r\n"
               "    FLAGS DCP PRE\r\n"
               "    INDEX 00 00:04:00\r\n"
               "    INDEX 01 00:05:00\r\n"
               "    INDEX 02 00:07:00\r\n"
               "  TRACK 03 AUDIO\r\n"
               "    TITLE \"Three\"\r\n"
               "    INDEX 01 00:10:00\r\n");
    auto plan = read_cue_burn(dir.path() / "album.cue");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto& layout = plan.value().layout;
    ASSERT_EQ(layout.tracks.size(), 3U);
    EXPECT_EQ(layout.mcn, "0724384960650");
    EXPECT_EQ(layout.tracks[0].sectors, 300);
    EXPECT_EQ(layout.tracks[0].isrc, "GBAYE9900001");
    EXPECT_EQ(layout.tracks[1].pregap, 75);
    EXPECT_EQ(layout.tracks[1].sectors, 375);
    EXPECT_EQ(layout.tracks[1].indexes, std::vector<s32>{150});
    EXPECT_TRUE(layout.tracks[1].pre_emphasis);
    EXPECT_TRUE(layout.tracks[1].copy_permitted);
    EXPECT_EQ(layout.tracks[2].sectors, 375);
    ASSERT_TRUE(layout.cd_text.has_value());
    EXPECT_EQ(layout.cd_text->blocks[0].album.title, "An Album");
    EXPECT_EQ(layout.cd_text->blocks[0].tracks[1].title, "Two");
    EXPECT_TRUE(plan.value().notes.empty());

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    CueBurnSettings settings;
    std::vector<f64> steps;
    auto report =
        CueBurnJob(drive, dir.path() / "album.cue", settings).run(fraction_control([&](f64 p) { steps.push_back(p); }));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(report.value().copies, 1);
    EXPECT_EQ(report.value().tracks, 3);
    EXPECT_EQ(report.value().sectors, 1125);
    EXPECT_TRUE(report.value().cd_text);
    EXPECT_EQ(program_area(*state), test_bytes(1, 3 * kFive));
    ASSERT_FALSE(steps.empty());
    EXPECT_TRUE(std::is_sorted(steps.begin(), steps.end()));
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
}

/// Checks that a CDTEXTFILE gives the CD-TEXT of the burn, with or without the header of 4 bytes, and that a sheet
/// with a bad CDTEXTFILE uses its own text.
TEST(CueBurn, CdTextFile) {
    test::TestDir dir;
    write_wav(dir.path() / "album.wav", 1, 2 * kFive);
    cd::CdText text;
    cd::CdTextBlock block;
    block.language = 0x09;
    block.album.title = "From The File";
    block.tracks.resize(2);
    block.tracks[0].title = "File One";
    block.tracks[1].title = "File Two";
    text.blocks.push_back(block);
    auto packs = cd::encode_cd_text(text);
    ASSERT_TRUE(packs.ok());
    const std::string sheet =
        "TITLE \"From The Sheet\"\r\n"
        "CDTEXTFILE \"album.cdt\"\r\n"
        "FILE \"album.wav\" WAVE\r\n"
        "  TRACK 01 AUDIO\r\n"
        "    INDEX 01 00:00:00\r\n"
        "  TRACK 02 AUDIO\r\n"
        "    INDEX 01 00:05:00\r\n";
    write_text(dir.path() / "album.cue", sheet);
    std::vector<u8> with_header{0, 0, 0, 0};
    append(with_header, packs.value());
    for (const auto& bytes : {packs.value(), with_header}) {
        write_file(dir.path() / "album.cdt", bytes);
        auto plan = read_cue_burn(dir.path() / "album.cue");
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        ASSERT_TRUE(plan.value().layout.cd_text.has_value());
        EXPECT_EQ(plan.value().layout.cd_text->blocks[0].album.title, "From The File");
        EXPECT_EQ(plan.value().layout.cd_text->blocks[0].tracks[1].title, "File Two");
        EXPECT_TRUE(plan.value().notes.empty());
    }
    std::filesystem::remove(dir.path() / "album.cdt");
    auto plan = read_cue_burn(dir.path() / "album.cue");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    ASSERT_TRUE(plan.value().layout.cd_text.has_value());
    EXPECT_EQ(plan.value().layout.cd_text->blocks[0].album.title, "From The Sheet");
    ASSERT_EQ(plan.value().notes.size(), 1U);
    EXPECT_NE(plan.value().notes[0].find("CDTEXTFILE"), std::string::npos);
}

/// Checks a sheet in the EAC style with one file for each track: the pregap of track 2 is at the end
/// of the file of track 1, and a file that does not end on a whole sector gets silence.
TEST(CueBurn, FileForEachTrackWithGapInPreviousFile) {
    test::TestDir dir;
    const s64 first_frames = kFive + 100;  // 100 frames into the next sector.
    write_wav(dir.path() / "01.wav", 1, first_frames);
    write_wav(dir.path() / "02.wav", 2, kFive);
    write_text(dir.path() / "album.cue",
               "FILE \"01.wav\" WAVE\r\n"
               "  TRACK 01 AUDIO\r\n"
               "    INDEX 01 00:00:00\r\n"
               "  TRACK 02 AUDIO\r\n"
               "    INDEX 00 00:04:00\r\n"
               "FILE \"02.wav\" WAVE\r\n"
               "    INDEX 01 00:00:00\r\n");
    auto plan = read_cue_burn(dir.path() / "album.cue");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto& layout = plan.value().layout;
    ASSERT_EQ(layout.tracks.size(), 2U);
    EXPECT_EQ(layout.tracks[0].sectors, 300);
    EXPECT_EQ(layout.tracks[1].pregap, 76);
    EXPECT_EQ(layout.tracks[1].sectors, 375);
    ASSERT_EQ(plan.value().notes.size(), 1U);
    EXPECT_NE(plan.value().notes[0].find("adds 488 samples"), std::string::npos) << plan.value().notes[0];

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    auto report = CueBurnJob(drive, dir.path() / "album.cue", {}).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    auto expected = test_bytes(1, first_frames);
    append(expected, silence(kSectorFrames - 100));
    append(expected, test_bytes(2, kFive));
    EXPECT_EQ(program_area(*state), expected);
}

/// Checks BINARY and MOTOROLA files, PREGAP and POSTGAP silence, and the write offset and test write.
TEST(CueBurn, RawFilesAndGaps) {
    test::TestDir dir;
    write_file(dir.path() / "a.bin", test_bytes(3, kFive));
    auto swapped = test_bytes(4, kFive);
    for (usize i = 0; i + 1 < swapped.size(); i += 2) {
        std::swap(swapped[i], swapped[i + 1]);
    }
    write_file(dir.path() / "b.raw", swapped);
    write_text(dir.path() / "album.cue",
               "FILE \"a.bin\" BINARY\r\n"
               "  TRACK 01 AUDIO\r\n"
               "    PREGAP 00:02:00\r\n"
               "    INDEX 01 00:00:00\r\n"
               "    POSTGAP 00:01:00\r\n"
               "FILE \"b.raw\" MOTOROLA\r\n"
               "  TRACK 02 AUDIO\r\n"
               "    PREGAP 00:02:00\r\n"
               "    INDEX 01 00:00:00\r\n");
    auto plan = read_cue_burn(dir.path() / "album.cue");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto& layout = plan.value().layout;
    EXPECT_EQ(layout.tracks[0].sectors, 450);
    EXPECT_EQ(layout.tracks[1].pregap, 150);
    EXPECT_EQ(layout.tracks[1].sectors, 375);
    EXPECT_FALSE(layout.cd_text.has_value());

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    CueBurnSettings settings;
    settings.test_write = true;
    auto report = CueBurnJob(drive, dir.path() / "album.cue", settings).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_NE(state->mode_page[2] & 0x10, 0);  // Test write.
    auto expected = test_bytes(3, kFive);
    append(expected, silence(75 * kSectorFrames + 150 * kSectorFrames));
    append(expected, test_bytes(4, kFive));
    EXPECT_EQ(program_area(*state), expected);

    // A write offset of 30 samples moves the audio 30 samples later.
    auto moved_state = std::make_shared<BurnerState>();
    auto moved_drive = make_drive(moved_state);
    settings.test_write = false;
    settings.write_offset = 30;
    ASSERT_TRUE(CueBurnJob(moved_drive, dir.path() / "album.cue", settings).run().ok());
    const auto moved = program_area(*moved_state);
    ASSERT_EQ(moved.size(), expected.size());
    EXPECT_TRUE(std::equal(expected.begin(), expected.end() - 120, moved.begin() + 120));
}

/// Checks that a missing file can have another audio extension, and that bad numbers are left out.
TEST(CueBurn, OtherExtensionAndBadNumbers) {
    test::TestDir dir;
    write_wav(dir.path() / "album.flac", 5, kFive);  // A WAV file with another name: FFmpeg reads the content.
    write_text(dir.path() / "album.cue",
               "CATALOG 12345\r\n"
               "FILE \"album.wav\" WAVE\r\n"
               "  TRACK 03 AUDIO\r\n"
               "    ISRC BAD\r\n"
               "    INDEX 01 00:00:00\r\n");
    auto plan = read_cue_burn(dir.path() / "album.cue");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_TRUE(plan.value().layout.mcn.empty());
    EXPECT_TRUE(plan.value().layout.tracks[0].isrc.empty());
    EXPECT_EQ(plan.value().notes.size(), 4U);
    ASSERT_EQ(plan.value().segments.size(), 1U);
    EXPECT_EQ(plan.value().segments[0].file.filename(), "album.flac");
}

/// Checks the sheets that the plan refuses.
TEST(CueBurn, Refusals) {
    test::TestDir dir;
    write_wav(dir.path() / "a.wav", 1, 2 * kFive);
    const auto refuse = [&](const std::string& text, ErrorCode code) {
        write_text(dir.path() / "x.cue", text);
        auto plan = read_cue_burn(dir.path() / "x.cue");
        ASSERT_FALSE(plan.ok()) << text;
        EXPECT_EQ(plan.error().code, code) << plan.error().message;
    };
    refuse("FILE a.wav WAVE\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n", ErrorCode::unsupported);
    refuse("FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 00 00:00:00\nINDEX 01 00:02:00\n", ErrorCode::unsupported);
    refuse("FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:01:00\n", ErrorCode::unsupported);
    refuse("FILE missing.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n", ErrorCode::not_found);
    refuse("FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 00 00:00:00\n", ErrorCode::invalid_argument);
    refuse("FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\nTRACK 02 AUDIO\nINDEX 01 00:09:00\n",
           ErrorCode::invalid_argument);  // Track 2 is shorter than 4 seconds.
    refuse("FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\nTRACK 02 AUDIO\nINDEX 01 00:11:00\n",
           ErrorCode::invalid_argument);  // After the end of the file.
    refuse("", ErrorCode::invalid_argument);

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    CueBurnSettings settings;
    settings.copies = 0;
    EXPECT_EQ(CueBurnJob(drive, dir.path() / "x.cue", settings).run().error().code, ErrorCode::invalid_argument);
}

/// Checks copies: the job asks for each next disc, and a stop ends the copies.
TEST(CueBurn, Copies) {
    test::TestDir dir;
    write_wav(dir.path() / "a.wav", 6, kFive);
    write_text(dir.path() / "a.cue", "FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    CueBurnSettings settings;
    settings.copies = 3;
    std::vector<int> asked;
    int written = 0;
    const auto next = [&](int copy) {
        asked.push_back(copy);
        written += program_area(*state) == test_bytes(6, kFive) ? 1 : 0;
        *state = BurnerState{};
        return true;
    };
    auto report = CueBurnJob(drive, dir.path() / "a.cue", settings, next).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().copies, 3);
    EXPECT_FALSE(report.value().stopped);
    EXPECT_EQ(asked, (std::vector<int>{2, 3}));
    EXPECT_EQ(written, 2);
    EXPECT_EQ(program_area(*state), test_bytes(6, kFive));

    *state = BurnerState{};
    auto stopped = CueBurnJob(drive, dir.path() / "a.cue", settings, [](int) { return false; }).run();
    ASSERT_TRUE(stopped.ok());
    EXPECT_EQ(stopped.value().copies, 1);
    EXPECT_TRUE(stopped.value().stopped);
}

/// Gives the R-W data of a sector of the CDG test file: a pattern of the sector number.
std::vector<u8> test_subcode(s64 sector) {
    std::vector<u8> out(96);
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>((static_cast<u64>(sector) * 7U + i) & 0x3FU);
    }
    return out;
}

/// Writes a CDG BIN file of sectors: 2352 bytes of the test audio of a seed and 96 bytes of R-W data.
void write_cdg_bin(const std::filesystem::path& file, int seed, s64 sectors) {
    const auto audio = test_bytes(seed, sectors * kSectorFrames);
    std::vector<u8> bytes;
    for (s64 s = 0; s < sectors; ++s) {
        bytes.insert(bytes.end(), audio.begin() + static_cast<std::ptrdiff_t>(s * 2352),
                     audio.begin() + static_cast<std::ptrdiff_t>((s + 1) * 2352));
        append(bytes, test_subcode(s));
    }
    write_file(file, bytes);
}

/// Writes a disc with a WAV track and two CD+G tracks from a 2448-byte BIN file: the audio and the R-W
/// data of each sector, zero R-W data for the WAV track, and a verify of the audio.
TEST(CueBurn, CdgBin) {
    test::TestDir dir;
    write_wav(dir.path() / "intro.wav", 1, kFive);
    write_cdg_bin(dir.path() / "karaoke.bin", 2, 900);
    write_text(dir.path() / "album.cue",
               "FILE \"intro.wav\" WAVE\r\n"
               "  TRACK 01 AUDIO\r\n"
               "    INDEX 01 00:00:00\r\n"
               "FILE \"karaoke.bin\" BINARY\r\n"
               "  TRACK 02 CDG\r\n"
               "    INDEX 00 00:00:00\r\n"
               "    INDEX 01 00:02:00\r\n"
               "  TRACK 03 CDG\r\n"
               "    INDEX 01 00:06:00\r\n");
    auto plan = read_cue_burn(dir.path() / "album.cue");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_TRUE(plan.value().layout.rw_subcode);
    ASSERT_EQ(plan.value().layout.tracks.size(), 3U);
    EXPECT_EQ(plan.value().layout.tracks[1].pregap, 150);
    EXPECT_EQ(plan.value().layout.tracks[2].sectors, 450);

    auto state = std::make_shared<BurnerState>();
    cd::Drive drive(std::make_unique<test::ReadingBurner>(state));
    CueBurnSettings settings;
    settings.verify = true;
    auto report = CueBurnJob(drive, dir.path() / "album.cue", settings).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().cdg);
    EXPECT_TRUE(state->error.empty()) << state->error;
    ASSERT_EQ(report.value().verified.size(), 1U);
    EXPECT_TRUE(report.value().verified[0].ok());

    const s64 intro = kFive / kSectorFrames;  // 375 sectors.
    const auto intro_audio = test_bytes(1, kFive);
    const auto cdg_audio = test_bytes(2, 900 * kSectorFrames);
    int checked = 0;
    for (s64 lba = 0; lba < intro + 900; lba += 37) {
        const auto& sector = state->sectors.at(static_cast<s32>(lba));
        ASSERT_EQ(sector.size(), 2448U);
        const bool in_cdg = lba >= intro;
        const auto& audio = in_cdg ? cdg_audio : intro_audio;
        const s64 at = (in_cdg ? lba - intro : lba) * 2352;
        EXPECT_TRUE(std::equal(sector.begin(), sector.begin() + 2352, audio.begin() + static_cast<std::ptrdiff_t>(at)))
            << lba;
        const auto sub = in_cdg ? test_subcode(lba - intro) : std::vector<u8>(96, 0);
        EXPECT_TRUE(std::equal(sector.begin() + 2352, sector.end(), sub.begin())) << lba;
        ++checked;
    }
    EXPECT_GT(checked, 30);
}

/// Writes a sheet of a rip with a .cdg file next to the WAV file of track 2: the graphics go in the R-W
/// data of the sectors of that file, and sectors after the end of the .cdg file get zero R-W data.
TEST(CueBurn, CdgFileOfRip) {
    test::TestDir dir;
    write_wav(dir.path() / "01 One.wav", 1, kFive);
    write_wav(dir.path() / "02 Two.wav", 2, kFive);
    std::vector<u8> cdg;
    for (s64 sector = 0; sector < 300; ++sector) {
        append(cdg, test_subcode(sector));
    }
    write_file(dir.path() / "02 Two.cdg", cdg);
    write_text(dir.path() / "album.cue",
               "FILE \"01 One.wav\" WAVE\r\n  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n"
               "FILE \"02 Two.wav\" WAVE\r\n  TRACK 02 AUDIO\r\n    INDEX 01 00:00:00\r\n");
    auto plan = read_cue_burn(dir.path() / "album.cue");
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_TRUE(plan.value().layout.rw_subcode);
    ASSERT_EQ(plan.value().notes.size(), 2U);
    EXPECT_NE(plan.value().notes[0].find("02 Two.cdg"), std::string::npos);

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    auto report = CueBurnJob(drive, dir.path() / "album.cue", {}).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().cdg);
    const s64 first = kFive / kSectorFrames;  // Track 2 starts at sector 375.
    const std::vector<u8> zero(96, 0);
    for (const s64 lba : {s64{0}, s64{374}, first, first + 1, first + 299, first + 300, first + 374}) {
        const auto& sector = state->sectors.at(static_cast<s32>(lba));
        ASSERT_EQ(sector.size(), 2448U);
        const bool graphics = lba >= first && lba < first + 300;
        const auto expected = graphics ? test_subcode(lba - first) : zero;
        EXPECT_TRUE(std::equal(sector.begin() + 2352, sector.end(), expected.begin())) << lba;
    }

    CueBurnPlanOptions no_cdg;
    no_cdg.cdg_files = false;
    auto plain = read_cue_burn(dir.path() / "album.cue", no_cdg);
    ASSERT_TRUE(plain.ok());
    EXPECT_FALSE(plain.value().layout.rw_subcode);
}

/// Checks the refusals of CDG tracks: in a WAVE file, and with an AUDIO track in the same BINARY file.
TEST(CueBurn, CdgRefusals) {
    test::TestDir dir;
    write_wav(dir.path() / "a.wav", 1, kFive);
    write_cdg_bin(dir.path() / "b.bin", 2, 900);
    write_text(dir.path() / "wave.cue", "FILE \"a.wav\" WAVE\r\n  TRACK 01 CDG\r\n    INDEX 01 00:00:00\r\n");
    auto wave = read_cue_burn(dir.path() / "wave.cue");
    ASSERT_FALSE(wave.ok());
    EXPECT_EQ(wave.error().code, ErrorCode::unsupported);
    write_text(dir.path() / "mixed.cue",
               "FILE \"b.bin\" BINARY\r\n  TRACK 01 CDG\r\n    INDEX 01 00:00:00\r\n"
               "  TRACK 02 AUDIO\r\n    INDEX 01 00:06:00\r\n");
    auto mixed = read_cue_burn(dir.path() / "mixed.cue");
    ASSERT_FALSE(mixed.ok());
    EXPECT_EQ(mixed.error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::disc_jobs
