// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/image_burn.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <deckcast/disc_jobs/image_burn.hpp>
#include "emulated_burner.hpp"
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

using cd::test::BurnerState;
using cd::test::make_drive;

/// Gives the byte of a test sector at a position: Mode 1 sectors get the header mode byte 1.
u8 test_byte(s32 lba, usize at, bool data) {
    if (data && at == 15) {
        return 1;
    }
    return static_cast<u8>((static_cast<usize>(lba) * 31U + at * 5U + 3U) & 0xFFU);
}

/// Writes count raw sectors to a file, from the LBA first.
void write_sectors(const std::filesystem::path& file, s32 first, s32 count, bool data) {
    std::ofstream out(file, std::ios::binary);
    std::vector<char> sector(2352);
    for (s32 lba = first; lba < first + count; ++lba) {
        for (usize i = 0; i < sector.size(); ++i) {
            sector[i] = static_cast<char>(test_byte(lba, i, data));
        }
        out.write(sector.data(), static_cast<std::streamsize>(sector.size()));
    }
}

/// Makes a two-session CUE sheet: a Mode 1 track and an audio track in session 1 (LBA 0 to 900), and a
/// Mode 1 track in session 2 (LBA 12300 to 12600).
std::filesystem::path two_session_cue(const std::filesystem::path& folder) {
    // disc.bin: track 1 (450 sectors, data), then track 2 (pregap at 450, index 1 at 600, end 900, audio).
    {
        std::ofstream out(folder / "disc.bin", std::ios::binary);
        std::vector<char> sector(2352);
        for (s32 lba = 0; lba < 900; ++lba) {
            for (usize i = 0; i < sector.size(); ++i) {
                sector[i] = static_cast<char>(test_byte(lba, i, lba < 450));
            }
            out.write(sector.data(), static_cast<std::streamsize>(sector.size()));
        }
    }
    write_sectors(folder / "s2.bin", 12300, 300, true);
    const auto cue = folder / "disc.cue";
    std::ofstream(cue) << "FILE \"disc.bin\" BINARY\n"
                          "  TRACK 01 MODE1/2352\n"
                          "    INDEX 01 00:00:00\n"
                          "  TRACK 02 AUDIO\n"
                          "    INDEX 00 00:06:00\n"
                          "    INDEX 01 00:08:00\n"
                          "REM SESSION 02\n"
                          "FILE \"s2.bin\" BINARY\n"
                          "  TRACK 03 MODE1/2352\n"
                          "    INDEX 01 00:00:00\n";
    return cue;
}

/// Gives the settings of a write with verification.
ImageBurnSettings verify_settings() {
    ImageBurnSettings settings;
    settings.verify = true;
    return settings;
}

/// Checks the sectors that the emulated writer has against the test sectors of the two-session image.
void expect_two_sessions(const BurnerState& state) {
    EXPECT_TRUE(state.error.empty()) << state.error;
    ASSERT_EQ(state.cue_sheets.size(), 2U);
    for (s32 lba : {0, 449, 450, 899, 12300, 12599}) {
        const auto& sector = state.sectors.at(lba);
        ASSERT_EQ(sector.size(), 2352U) << lba;
        const bool data = lba < 450 || lba >= 12300;
        EXPECT_EQ(sector[100], test_byte(lba, 100, data)) << lba;
        EXPECT_EQ(sector[2351], test_byte(lba, 2351, data)) << lba;
    }
    EXPECT_EQ(state.sectors.count(900), 0U);
    EXPECT_EQ(state.sectors.at(12150)[100], 0);  // The pregap of session 2 that the image does not hold.
}

}  // namespace

/// Each kind of file goes to the writer that keeps the most of it.
TEST(ImageBurn, Routes) {
    test::TestDir dir;
    const auto cue = two_session_cue(dir.path());
    auto route = burn_route(cue);
    ASSERT_TRUE(route.ok()) << route.error().message;
    EXPECT_EQ(route.value(), BurnRoute::image);

    write_sectors(dir.path() / "audio.bin", 0, 600, false);
    std::ofstream(dir.path() / "audio.cue") << "FILE \"audio.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n";
    EXPECT_EQ(burn_route(dir.path() / "audio.cue").value(), BurnRoute::audio_cue);
    std::ofstream(dir.path() / "wave.cue") << "FILE \"a.wav\" WAVE\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n";
    EXPECT_EQ(burn_route(dir.path() / "wave.cue").value(), BurnRoute::audio_cue);

    std::ofstream(dir.path() / "disc.iso", std::ios::binary) << std::string(2048 * 20, '\0');
    EXPECT_EQ(burn_route(dir.path() / "disc.iso").value(), BurnRoute::data);

    auto image = fs::open_disc_image(cue);
    ASSERT_TRUE(image.ok());
    ASSERT_TRUE(fs::write_clonecd(dir.path() / "copy.ccd", *image.value()).ok());
    EXPECT_EQ(burn_route(dir.path() / "copy.ccd").value(), BurnRoute::image);

    std::ofstream(dir.path() / "notes.txt") << "text";
    auto refused = burn_route(dir.path() / "notes.txt");
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::invalid_argument);
}

/// The layout of an image becomes the layout of the writer, with notes for the parts that are not written.
TEST(ImageBurn, RawLayout) {
    fs::DiscLayout layout;
    layout.sessions = {{1, 900, 0x00}, {2, 12600, 0x20}};
    fs::ImageTrack audio;
    audio.end = 450;
    audio.control = fs::kControlCopy | fs::kControlPreEmphasis;
    audio.isrc = "USABC2600001";
    fs::ImageTrack formless;
    formless.number = 2;
    formless.mode = fs::TrackMode::mode2;
    formless.control = fs::kControlData;
    formless.pregap = 450;
    formless.start = 600;
    formless.end = 900;
    formless.indexes = {700};
    fs::ImageTrack xa = formless;
    xa.number = 3;
    xa.session = 2;
    xa.pregap = xa.start = 12300;
    xa.end = 12600;
    xa.indexes.clear();
    layout.tracks = {audio, formless, xa};
    layout.catalog = "0123456789012";
    layout.cd_text = std::vector<u8>(18, 0);
    std::vector<std::string> notes;
    const auto raw = raw_layout_of(layout, true, notes);
    ASSERT_EQ(raw.sessions.size(), 2U);
    ASSERT_EQ(raw.sessions[0].tracks.size(), 2U);
    EXPECT_EQ(raw.sessions[0].tracks[0].form, cd::SectorForm::audio);
    EXPECT_EQ(raw.sessions[0].tracks[0].control, 0x03);
    EXPECT_EQ(raw.sessions[0].tracks[0].isrc, "USABC2600001");
    EXPECT_EQ(raw.sessions[0].tracks[1].form, cd::SectorForm::mode2_formless);
    EXPECT_EQ(raw.sessions[0].tracks[1].indexes, std::vector<s32>{700});
    EXPECT_EQ(raw.sessions[1].disc_type, 0x20);
    EXPECT_EQ(raw.sessions[1].tracks[0].form, cd::SectorForm::mode2_xa);
    EXPECT_EQ(raw.mcn, "0123456789012");
    EXPECT_EQ(notes.size(), 2U);
    EXPECT_TRUE(cd::validate_raw_layout(raw).ok());
}

/// A two-session CUE sheet goes to the disc with both sessions, and the verification reads its data tracks.
TEST(ImageBurn, WritesTwoSessionCue) {
    test::TestDir dir;
    const auto cue = two_session_cue(dir.path());
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    double last = 0;
    auto report = ImageBurnJob(drive, cue, verify_settings()).run(fraction_control([&](f64 p) { last = p; }));
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& r = report.value();
    EXPECT_EQ(r.format, "CUE sheet");
    EXPECT_EQ(r.copies, 1);
    EXPECT_EQ(r.sessions, 2);
    EXPECT_EQ(r.tracks, 3);
    EXPECT_EQ(r.sectors, 12600);
    EXPECT_TRUE(r.notes.empty());
    EXPECT_EQ(last, 1.0);
    expect_two_sessions(*state);
    ASSERT_EQ(r.verified.size(), 1U);
    EXPECT_TRUE(r.verified[0].ok());
    EXPECT_EQ(r.verified[0].sectors, 450 + 300);
    EXPECT_EQ(r.verified[0].image_md5, r.verified[0].disc_md5);
    EXPECT_EQ(describe_image_burn(r, 1, false), "Wrote 1 of 1 disc(s): CUE sheet, 2 sessions, 3 tracks, 2:48.00");
}

/// A CloneCD image of the same disc writes the same sectors; its sub-channel is not written.
TEST(ImageBurn, WritesCloneCd) {
    test::TestDir dir;
    auto image = fs::open_disc_image(two_session_cue(dir.path()));
    ASSERT_TRUE(image.ok());
    const auto ccd = dir.path() / "copy.ccd";
    ASSERT_TRUE(fs::write_clonecd(ccd, *image.value()).ok());
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    auto report = ImageBurnJob(drive, ccd, {}).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().format, "CloneCD");
    EXPECT_EQ(report.value().notes.size(), 1U);
    expect_two_sessions(*state);
}

/// The verification finds a sector that is not the same and a sector that cannot be read.
TEST(ImageBurn, VerifyFindsDifferences) {
    test::TestDir dir;
    const auto cue = two_session_cue(dir.path());
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    ASSERT_TRUE(ImageBurnJob(drive, cue, {}).run().ok());
    state->sectors.at(10)[500] ^= 0xFF;
    state->bad_reads.insert(12400);
    auto image = fs::open_disc_image(cue);
    ASSERT_TRUE(image.ok());
    auto checked = verify_image_disc(drive, *image.value());
    ASSERT_TRUE(checked.ok()) << checked.error().message;
    EXPECT_EQ(checked.value().different, (std::vector<s32>{10, 12400}));
    EXPECT_EQ(checked.value().unreadable, 1);
    EXPECT_FALSE(checked.value().ok());
}

/// Copies ask for the next disc; a refusal stops them. Bad settings and a cancel fail.
TEST(ImageBurn, CopiesAndRefusals) {
    test::TestDir dir;
    const auto cue = two_session_cue(dir.path());
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    ImageBurnSettings settings;
    settings.copies = 2;
    settings.test_write = true;
    settings.verify = true;  // Not after a test write.
    int asked = 0;
    auto report = ImageBurnJob(drive, cue, settings, [&](int copy) {
                      asked = copy;
                      return false;
                  }).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().copies, 1);
    EXPECT_TRUE(report.value().stopped);
    EXPECT_TRUE(report.value().verified.empty());
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(describe_image_burn(report.value(), 2, true).rfind("Simulated 1 of 2 disc(s)", 0), 0U);

    settings.copies = 0;
    EXPECT_EQ(ImageBurnJob(drive, cue, settings).run().error().code, ErrorCode::invalid_argument);

    auto fresh = std::make_shared<BurnerState>();
    auto other = make_drive(fresh);
    std::atomic<bool> cancel{true};
    auto cancelled = ImageBurnJob(other, cue, {}).run(JobControl({}, &cancel));
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);
}

}  // namespace dc::disc_jobs
