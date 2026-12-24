// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/drive.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/disc_jobs/cue_burn.hpp>
#include <deckcast/disc_jobs/disc_verify.hpp>
#include "emulated_burner.hpp"
#include "emulated_disc.hpp"
#include "reading_burner.hpp"
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

using cd::test::BurnerState;
using cd::test::EmulatedDisc;
using cd::test::EmulatedReader;
using test::ReadingBurner;

constexpr s32 kSectors = 1250;  ///< The sectors of the test disc.

/// Gives the layout of the test disc: three tracks of 400, 350 and 500 sectors with no pregaps.
cd::DiscLayout layout() {
    cd::DiscLayout out;
    for (const s32 sectors : {400, 350, 500}) {
        cd::BurnTrack track;
        track.sectors = sectors;
        out.tracks.push_back(track);
    }
    return out;
}

/// Gives the test disc of the layout.
EmulatedDisc disc() {
    return EmulatedDisc({0, 400, 750}, kSectors);
}

/// Gives a source of the audio of a disc with the bytes moved: byte i of the source is byte
/// i + move of the disc.
cd::BurnSource source_of(const EmulatedDisc& d, s64 move) {
    auto position = std::make_shared<s64>(0);
    return [&d, move, position](std::span<u8> out) -> Result<void> {
        for (auto& b : out) {
            b = d.byte_at((*position)++ + move);
        }
        return {};
    };
}

/// Gives the MD5 of bytes.
std::string md5_of(const std::vector<u8>& bytes) {
    cd::Md5 md5;
    md5.update(bytes);
    return md5.finish_hex();
}

/// Checks a disc that is the same as the image: no different samples, no shift, and the same MD5
/// as the image bytes.
TEST(DiscVerify, SameDisc) {
    auto d = disc();
    EmulatedReader reader(d, false);
    std::vector<f64> steps;
    auto result =
        verify_against(reader, layout(), source_of(d, 0), {}, fraction_control([&](f64 p) { steps.push_back(p); }));
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_TRUE(result.value().ok());
    EXPECT_EQ(result.value().sectors, kSectors);
    EXPECT_EQ(result.value().different_sectors(), 0U);
    const auto expected = md5_of(d.bytes(0, s64{kSectors} * 2352));
    EXPECT_EQ(result.value().image_md5, expected);
    EXPECT_EQ(result.value().disc_md5, expected);
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    const auto log = verify_log(result.value());
    ASSERT_EQ(log.size(), 8U);
    EXPECT_EQ(log[0], "Verify: the disc is the same as the image");
    EXPECT_NE(log[5].find("Track 1: image CRC"), std::string::npos);
    EXPECT_NE(log[5].find(", OK"), std::string::npos);
}

/// Checks a disc with one sector that always reads wrong: the sector is in the log, and the MD5 of
/// the disc is not the MD5 of the image.
TEST(DiscVerify, DifferentSector) {
    auto d = disc();
    cd::test::SectorFault fault;
    fault.bad_reads = 100;
    fault.same_bad = true;
    d.faults[500] = fault;
    EmulatedReader reader(d, false);
    auto result = verify_against(reader, layout(), source_of(d, 0));
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_FALSE(result.value().ok());
    EXPECT_EQ(result.value().different_sectors(), 1U);
    EXPECT_TRUE(result.value().compare.tracks[0].ok());
    EXPECT_FALSE(result.value().compare.tracks[1].ok());
    EXPECT_EQ(result.value().compare.tracks[1].different_sectors, std::vector<s32>{500});
    EXPECT_GT(result.value().compare.read_retries, 0);
    EXPECT_NE(result.value().disc_md5, result.value().image_md5);
    const auto log = verify_log(result.value());
    EXPECT_EQ(log[0], "Verify: 1 sector is not the same as the image");
    EXPECT_NE(log[6].find("1 sector: 0:06.50"), std::string::npos) << log[6];
}

/// Checks a disc with the audio 30 samples later than the image: the shift is found, and with the
/// read offset correction of 30 samples the disc is the same, with the same MD5.
TEST(DiscVerify, ShiftAndReadOffset) {
    auto d = disc();
    EmulatedReader reader(d, false);
    auto shifted = verify_against(reader, layout(), source_of(d, 120));
    ASSERT_TRUE(shifted.ok()) << shifted.error().message;
    EXPECT_FALSE(shifted.value().ok());
    EXPECT_EQ(shifted.value().compare.shift, 30);
    EXPECT_EQ(shifted.value().different_sectors(), 0U);
    EXPECT_EQ(verify_log(shifted.value())[0],
              "Verify: the audio agrees, but it is shifted by 30 samples. Check the write offset and the read offset");

    for (const int offset : {30, -30}) {
        VerifySettings settings;
        settings.read_offset = offset;
        auto corrected = verify_against(reader, layout(), source_of(d, s64{offset} * 4), settings);
        ASSERT_TRUE(corrected.ok()) << corrected.error().message;
        EXPECT_TRUE(corrected.value().ok()) << offset;
        EXPECT_EQ(corrected.value().disc_md5, corrected.value().image_md5) << offset;
    }
}

/// Checks the refusals and the cancel.
TEST(DiscVerify, RefusalsAndCancel) {
    auto d = disc();
    EmulatedReader reader(d, false);
    VerifySettings settings;
    settings.read_offset = 6000;
    EXPECT_EQ(verify_against(reader, layout(), source_of(d, 0), settings).error().code, ErrorCode::invalid_argument);
    settings = {};
    settings.max_reads = 0;
    EXPECT_EQ(verify_against(reader, layout(), source_of(d, 0), settings).error().code, ErrorCode::invalid_argument);
    std::atomic<bool> cancel{true};
    EXPECT_EQ(verify_against(reader, layout(), source_of(d, 0), {}, JobControl({}, &cancel)).error().code,
              ErrorCode::conflict);
}

/// Writes a CUE sheet with verify on, and verifies the disc again with verify_cue().
TEST(DiscVerify, BurnAndVerifyCue) {
    test::TestDir dir;
    auto d = disc();
    const auto audio = d.bytes(0, s64{kSectors} * 2352);
    {
        std::ofstream out(dir.path() / "a.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(audio.data()), static_cast<std::streamsize>(audio.size()));
        std::ofstream cue(dir.path() / "a.cue", std::ios::binary);
        cue << "FILE \"a.bin\" BINARY\r\n  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n"
               "  TRACK 02 AUDIO\r\n    INDEX 01 00:05:25\r\n";
    }
    auto state = std::make_shared<BurnerState>();
    cd::Drive drive(std::make_unique<ReadingBurner>(state));
    CueBurnSettings settings;
    settings.verify = true;
    auto report = CueBurnJob(drive, dir.path() / "a.cue", settings).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().verified.size(), 1U);
    EXPECT_TRUE(report.value().verified[0].ok());
    EXPECT_EQ(report.value().verified[0].image_md5, md5_of(audio));

    auto again = verify_cue(drive, dir.path() / "a.cue");
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_TRUE(again.value().ok());

    // A test write is not verified.
    auto test_state = std::make_shared<BurnerState>();
    cd::Drive test_drive(std::make_unique<ReadingBurner>(test_state));
    settings.test_write = true;
    auto tested = CueBurnJob(test_drive, dir.path() / "a.cue", settings).run();
    ASSERT_TRUE(tested.ok()) << tested.error().message;
    EXPECT_TRUE(tested.value().verified.empty());
}

}  // namespace
}  // namespace dc::disc_jobs
