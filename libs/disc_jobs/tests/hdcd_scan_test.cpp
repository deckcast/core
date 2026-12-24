// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/hdcd.hpp>

#include <algorithm>
#include <span>
#include <vector>

#include <deckcast/disc_jobs/hdcd_scan.hpp>
#include <deckcast/disc_jobs/wav_writer.hpp>
#include "hdcd_audio.hpp"
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

/// Checks that the scan finds HDCD in blocks of any size, also blocks with a part of a frame, and
/// gives the same report as the decoder on the whole track.
TEST(HdcdScan, FindsHdcdInBlocksOfAnySize) {
    const auto bytes = test::hdcd_bytes(3.0);
    std::vector<s16> samples(bytes.size() / 2);
    for (usize i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<s16>(static_cast<u16>(bytes[2 * i] | (bytes[2 * i + 1] << 8U)));
    }
    dsp::HdcdDecoder decoder(44100, 2);
    std::vector<s32> out(samples.size());
    decoder.process(samples, out);
    const auto expected = decoder.report();
    ASSERT_TRUE(expected.detected);

    for (const usize block : {usize{1}, usize{3}, usize{1001}, usize{2352}, bytes.size()}) {
        SCOPED_TRACE(block);
        HdcdScan scan;
        for (usize p = 0; p < bytes.size(); p += block) {
            scan.add(std::span<const u8>(bytes).subspan(p, std::min(block, bytes.size() - p)));
        }
        const auto r = scan.report();
        EXPECT_TRUE(r.detected);
        EXPECT_EQ(r.packets, expected.packets);
        EXPECT_EQ(r.peak_extend, expected.peak_extend);
        EXPECT_EQ(r.max_gain_db, expected.max_gain_db);
    }
}

/// Checks that audio without codes is not HDCD, and that reset() clears a scan.
TEST(HdcdScan, PlainAudioIsNotHdcd) {
    HdcdScan scan;
    scan.add(test::hdcd_bytes(2.0));
    EXPECT_TRUE(scan.report().detected);
    scan.reset();
    scan.add(test::plain_bytes(2.0));
    EXPECT_FALSE(scan.report().detected);
    EXPECT_EQ(scan.report().packets, 0U);
}

/// Checks the text of a report.
TEST(HdcdScan, Summary) {
    dsp::HdcdReport r;
    r.detected = true;
    r.packets = 812;
    r.peak_extend = dsp::HdcdPeakExtend::permanent;
    r.max_gain_db = -6.0F;
    EXPECT_EQ(hdcd_summary(r), "peak extension permanent, gain down to -6.0 dB, 812 codes");
    r.max_gain_db = 0.0F;
    r.peak_extend = dsp::HdcdPeakExtend::never;
    r.format_a = r.format_b = true;
    r.errors = 2;
    EXPECT_EQ(hdcd_summary(r), "peak extension never, no gain, 812 codes, format A and B, 2 bad codes");
    EXPECT_EQ(hdcd_output_for("a/b/01 One.flac", ".wav"), std::filesystem::path("a/b/HDCD 24-bit/01 One.wav"));
}

/// Checks the decoded WAV file: a 24-bit header and the top 24 bits of the decoder output.
TEST(HdcdScan, WritesDecodedWav) {
    test::TestDir dir;
    const auto bytes = test::hdcd_bytes(2.0);
    const auto cd = dir.path() / "cd.wav";
    {
        auto w = WavWriter::create(cd);
        ASSERT_TRUE(w.ok());
        ASSERT_TRUE(w.value().write(bytes).ok());
        ASSERT_TRUE(w.value().finish().ok());
    }
    const auto out = dir.path() / "HDCD 24-bit" / "cd.wav";
    auto made = write_hdcd_wav(cd, out);
    ASSERT_TRUE(made.ok()) << made.error().message;
    EXPECT_TRUE(made.value().detected);

    const auto file = test::read_file(out);
    const usize frames = bytes.size() / 4;
    ASSERT_EQ(file.size(), 44 + frames * 6);
    EXPECT_EQ(file[22], 2);   // channels
    EXPECT_EQ(file[32], 6);   // block align
    EXPECT_EQ(file[34], 24);  // bits

    std::vector<s16> samples(bytes.size() / 2);
    for (usize i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<s16>(static_cast<u16>(bytes[2 * i] | (bytes[2 * i + 1] << 8U)));
    }
    dsp::HdcdDecoder decoder(44100, 2);
    std::vector<s32> decoded(samples.size());
    decoder.process(samples, decoded);
    usize wrong = 0;
    for (usize i = 0; i < decoded.size(); ++i) {
        const auto v = static_cast<u32>(decoded[i]);
        const usize at = 44 + 3 * i;
        if (file[at] != ((v >> 8U) & 0xFFU) || file[at + 1] != ((v >> 16U) & 0xFFU) ||
            file[at + 2] != ((v >> 24U) & 0xFFU)) {
            ++wrong;
        }
    }
    EXPECT_EQ(wrong, 0U);
    EXPECT_FALSE(std::filesystem::exists(out.string() + ".part"));
}

/// Checks that a missing input file is an io error and leaves no output.
TEST(HdcdScan, MissingInputFails) {
    test::TestDir dir;
    const auto out = dir.path() / "out.wav";
    auto made = write_hdcd_wav(dir.path() / "none.wav", out);
    ASSERT_FALSE(made.ok());
    EXPECT_EQ(made.error().code, ErrorCode::io);
    EXPECT_FALSE(std::filesystem::exists(out));
}

}  // namespace
}  // namespace dc::disc_jobs
