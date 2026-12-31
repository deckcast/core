// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/colour.hpp>
#include <deckcast/analog/rf_decode.hpp>
#include <deckcast/base/file_bytes.hpp>

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <numeric>

#include "rf_test_util.hpp"

namespace dc::analog {
namespace {

/// The codes of a picture number, as a disc has them in the first field.
constexpr std::array<FieldCodes, 2> kCodes = {FieldCodes{0, 0xF12345, 0xF12345}, FieldCodes{}};

/// Reads a file.
std::vector<u8> read_all(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

/// Reads 16-bit samples.
std::vector<s16> read_words(const std::filesystem::path& file) {
    const std::vector<u8> bytes = read_all(file);
    std::vector<s16> out(bytes.size() / 2);
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<s16>(static_cast<u16>(bytes[2 * i] | bytes[2 * i + 1] << 8));
    }
    return out;
}

/// Gives the strength of a tone in one channel of a stereo sound: 1 is the full level.
/// @param sound    The samples of both channels.
/// @param channel  The channel.
/// @param f        The frequency in hertz.
f64 tone_strength(const std::vector<s16>& sound, usize channel, f64 f) {
    std::complex<f64> sum;
    const usize count = sound.size() / 2;
    f64 weights = 0.0;
    for (usize i = 0; i < count; ++i) {
        const f64 window = 0.5 - 0.5 * std::cos(test::kTurn * static_cast<f64>(i) / static_cast<f64>(count));
        sum += window * sound[2 * i + channel] * std::polar(1.0, -test::kTurn * f * static_cast<f64>(i) / 44100.0);
        weights += window;
    }
    return 2.0 * std::abs(sum) / weights / 32767.0;
}

/// Writes a capture, decodes it and opens the result.
class RfDecodeTest : public testing::TestWithParam<VideoSystem> {
protected:
    /// Decodes a generated capture.
    /// @param rf       The capture.
    /// @param options  The settings of the decode.
    Result<RfDecodeReport> decode(const test::RfOptions& rf, RfDecodeOptions options = {}) {
        const auto file = folder_ / "disc.s16";
        test::write_rf_file(file, test::make_disc_capture(rf));
        source_ = open_rf_source(file).value();
        options.overwrite = true;
        return RfDecode(*source_, folder_ / "disc", options).run();
    }

    const test::ScratchFolder folder_;
    std::unique_ptr<RfSource> source_;
};

/// Tests the picture, the levels, the codes and the sound of both systems.
TEST_P(RfDecodeTest, DecodesPictureCodesAndSound) {
    test::RfOptions rf;
    rf.system = GetParam();
    rf.codes = kCodes;
    // Grey, a bright bar and a black bar. White with fast edges needs more than the band of the carrier.
    rf.picture = [](f64, f64 x) { return x > 0.4 && x < 0.6 ? 0.8 : x > 0.7 && x < 0.8 ? 0.0 : 0.4; };
    const auto report = decode(rf);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().system, GetParam());
    EXPECT_GE(report.value().fields, 3U);
    EXPECT_EQ(report.value().lost_fields, 0U);
    EXPECT_EQ(report.value().dropouts, 0U);
    EXPECT_FALSE(report.value().digital);
    EXPECT_GT(report.value().noise_db, 35.0);

    const auto capture = open_capture(report.value().video);
    ASSERT_TRUE(capture.ok()) << capture.error().message;
    EXPECT_EQ(capture.value()->info().system, GetParam());
    EXPECT_EQ(capture.value()->read_codes(0).value()[0], kCodes[0]);
    CompositeFrame frame;
    ASSERT_TRUE(capture.value()->read(0, frame).ok());
    const bool pal = GetParam() == VideoSystem::pal;
    // The rate of 4 samples for each cycle of the subcarrier. The row starts at the line pulse.
    const f64 rate = pal ? 17734475.0 : 14318181.8;
    const auto level = [&](u32 row, f64 x) {
        const auto at = static_cast<usize>((11.0e-6 + x * 50.0e-6) * rate);
        const f32* samples = frame.row(row);
        return std::accumulate(samples + at - 8, samples + at + 8, 0.0) / 16.0;
    };
    for (const u32 row : {120U, 121U, 300U, 301U}) {
        const f64 black = level(row, 0.75);
        const f64 white = level(row, 0.5) - black;
        EXPECT_NEAR(level(row, 0.2) - black, 0.5 * white, 0.02 * std::abs(white)) << row;
        EXPECT_NEAR(level(row, 0.9) - black, 0.5 * white, 0.02 * std::abs(white)) << row;
    }

    const std::vector<s16> sound = read_words(folder_ / "disc.pcm");
    ASSERT_GT(sound.size(), 4000U);
    for (const usize channel : {0U, 1U}) {
        // The recording has a pre-emphasis of 75 µs that the generator does not add, so the decoder makes it weaker.
        const f64 f = rf.tone[channel];
        const f64 expected = rf.tone_level / 1.5 / std::hypot(1.0, test::kTurn * f * 75.0e-6);
        EXPECT_NEAR(tone_strength(sound, channel, f), expected, 0.03 * expected) << channel;
        EXPECT_LT(tone_strength(sound, channel, rf.tone[1 - channel]), 0.01) << channel;
    }
}

/// Tests that all bits of a digital track come back, also with a disc that turns 1 % too fast.
TEST_P(RfDecodeTest, DecodesDigitalTrack) {
    std::mt19937 random(3);
    test::EfmWriter efm;
    std::array<u8, 2352> data{};
    for (int section = 0; section < 8; ++section) {
        std::generate(data.begin(), data.end(), [&] { return static_cast<u8>(random()); });
        efm.add_section(data, test::make_q(0, 1, 1, 1, 0, 0));
    }
    test::RfOptions rf;
    rf.system = GetParam();
    rf.digital = efm.t_values();
    rf.speed = 1.01;
    const auto report = decode(rf);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().digital);
    const std::vector<u8> values = read_all(folder_ / "disc.efm");
    ASSERT_GT(values.size(), 40000U);
    // The capture starts in the middle of a field, and the clock needs a short time.
    const std::span<const u8> part = std::span(values).subspan(2000, values.size() - 4000);
    const auto found = std::search(rf.digital.begin(), rf.digital.end(), part.begin(), part.end());
    EXPECT_NE(found, rf.digital.end());
}

/// Tests that a missing part of the signal becomes dropouts in the correct place, and that the fields stay complete.
TEST_P(RfDecodeTest, MarksAMissingPart) {
    test::RfOptions rf;
    rf.system = GetParam();
    rf.loss = {0.0500, 0.0502};  // Three lines.
    const auto report = decode(rf);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().lost_fields, 0U);
    EXPECT_GE(report.value().dropouts, 3U);
    EXPECT_LE(report.value().dropouts, 6U);
}

/// Tests that the number of threads does not change the files.
TEST_P(RfDecodeTest, GivesTheSameFilesWithEachNumberOfThreads) {
    test::RfOptions rf;
    rf.system = GetParam();
    rf.picture = [](f64 row, f64 x) { return std::fmod(row / 100.0 + x, 1.0); };
    std::vector<u8> first;
    for (const usize threads : {1U, 5U}) {
        RfDecodeOptions options;
        options.threads = threads;
        const auto report = decode(rf, options);
        ASSERT_TRUE(report.ok()) << report.error().message;
        const std::vector<u8> bytes = read_all(report.value().video);
        ASSERT_FALSE(bytes.empty());
        if (first.empty()) {
            first = bytes;
        } else {
            EXPECT_TRUE(first == bytes);
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Systems, RfDecodeTest, testing::Values(VideoSystem::ntsc, VideoSystem::pal),
                         [](const auto& one) { return one.param == VideoSystem::pal ? "Pal" : "Ntsc"; });

/// A tape format for a test.
struct TapeCase {
    RfMedium medium{RfMedium::vhs};
    VideoSystem system{VideoSystem::ntsc};
    f64 offset{0.0};  ///< The error of the carrier of the recorder, in hertz.
};

/// Writes the capture of a tape and decodes it.
class RfTapeTest : public testing::TestWithParam<TapeCase> {
protected:
    /// Gives a capture with four colour bars: grey, yellow, red and blue.
    static test::TapeOptions bars() {
        test::TapeOptions tape;
        tape.medium = GetParam().medium;
        tape.system = GetParam().system;
        tape.offset = GetParam().offset;
        // The systems with 525 lines have black a little above blanking.
        const f64 black = tape.system == VideoSystem::pal ? 0.0 : 0.075;
        tape.picture = [black](f64, f64 x) { return black + (1.0 - black) * bar_at(x).y; };
        tape.colour = [black](f64, f64 x) {
            const test::Yuv bar = bar_at(x);
            return (1.0 - black) * std::complex<f64>(bar.u, bar.v);
        };
        return tape;
    }

    /// Decodes a capture. The decoder must find the format without help.
    /// @param tape       The settings of the capture.
    /// @param long_play  The setting of the decoder.
    Result<RfDecodeReport> decode(const test::TapeOptions& tape, bool long_play = false) {
        test::write_rf_file(folder_ / "tape.s16", test::make_tape_capture(tape));
        source_ = open_rf_source(folder_ / "tape.s16").value();
        RfDecodeOptions options;
        options.long_play = long_play;
        options.overwrite = true;
        return RfDecode(*source_, folder_ / "tape", options).run();
    }

    /// Opens a decoded tape, makes a picture and compares the bars.
    /// @param file      The video of the set.
    /// @param accuracy  The largest error of a colour, from 0 to 255.
    static void expect_bars(const std::filesystem::path& file, f64 accuracy) {
        const auto capture = open_capture(file);
        ASSERT_TRUE(capture.ok()) << capture.error().message;
        const CaptureInfo& info = capture.value()->info();
        EXPECT_EQ(info.system, GetParam().system);
        EXPECT_EQ(info.tape_format, to_string(GetParam().medium));
        EXPECT_TRUE(info.separate_chroma);
        CompositeFrame frame;
        ASSERT_TRUE(capture.value()->read(0, frame).ok());
        ColourDecoder decoder(info);
        media::VideoPicture picture;
        const ColourReport report = decoder.decode(frame, picture);
        EXPECT_TRUE(report.colour);
        EXPECT_NEAR(report.burst_level, traits_of(info.system).burst_level, 0.02);
        EXPECT_GT(report.burst_steadiness, 0.98);
        std::vector<u8> rgba;
        to_rgba(picture, rgba);
        constexpr usize kPixels = 32;
        for (const u32 y : {60U, 61U, 300U, 301U, decoder.height() - 60U}) {
            for (usize bar = 0; bar < kBars.size(); ++bar) {
                const f64 time = 11.0e-6 + 50.0e-6 * (static_cast<f64>(bar) + 0.5) / kBars.size();
                const auto x = static_cast<usize>((time * info.sample_rate - info.active_start) * decoder.width() /
                                                  (info.active_end - info.active_start));
                for (usize i = 0; i < 3; ++i) {
                    // The mean of some pixels has less noise than one pixel.
                    f64 sum = 0.0;
                    for (usize k = 0; k < kPixels; ++k) {
                        sum += rgba[4 * (y * decoder.width() + x + k - kPixels / 2) + i];
                    }
                    EXPECT_NEAR(sum / kPixels, 255.0 * kBars[bar][i], accuracy)
                        << "row " << y << " bar " << bar << " part " << i;
                }
            }
        }
    }

    const test::ScratchFolder folder_;
    std::unique_ptr<RfSource> source_;

private:
    /// The colours of the bars.
    static constexpr std::array<std::array<f64, 3>, 4> kBars = {
        {{0.5, 0.5, 0.5}, {0.6, 0.6, 0.2}, {0.6, 0.2, 0.2}, {0.2, 0.2, 0.6}}};

    /// Gives the colour at a place from 0 to 1.
    static test::Yuv bar_at(f64 x) {
        const auto& rgb = kBars[std::min<usize>(static_cast<usize>(x * kBars.size()), kBars.size() - 1)];
        return test::from_rgb(rgb[0], rgb[1], rgb[2]);
    }
};

/// Tests that the format is found, and that the colours of the picture are correct.
TEST_P(RfTapeTest, DecodesColourBars) {
    const auto report = decode(bars());
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().medium, GetParam().medium);
    EXPECT_EQ(report.value().system, GetParam().system);
    EXPECT_GE(report.value().fields, 3U);
    EXPECT_EQ(report.value().lost_fields, 0U);
    EXPECT_EQ(report.value().dropouts, 0U);
    EXPECT_FALSE(report.value().sound);
    EXPECT_FALSE(report.value().digital);
    EXPECT_FALSE(std::filesystem::exists(folder_ / "tape.pcm"));
    expect_bars(report.value().video, 8.0);
}

/// Tests a tape whose speed is not steady and whose two heads are not at the same place.
TEST_P(RfTapeTest, FollowsAnUnsteadyTape) {
    test::TapeOptions tape = bars();
    tape.wobble = 4.0e-6;
    tape.jump = 8.0e-6;
    const auto report = decode(tape);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().medium, GetParam().medium);
    EXPECT_EQ(report.value().system, GetParam().system);
    EXPECT_EQ(report.value().lost_fields, 0U);
    expect_bars(report.value().video, 12.0);
}

/// Tests the setting for tapes whose burst is not stronger than usual.
TEST_P(RfTapeTest, DecodesLongPlay) {
    test::TapeOptions tape = bars();
    tape.long_play = true;
    const auto report = decode(tape, true);
    ASSERT_TRUE(report.ok()) << report.error().message;
    expect_bars(report.value().video, 8.0);
}

/// Tests that a colour system which the decoder does not know gives a grey picture.
TEST_P(RfTapeTest, GivesAGreyPictureForOtherColour) {
    test::TapeOptions tape = bars();
    tape.other_colour = true;
    const auto report = decode(tape);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const std::vector<s16> colour = read_words(folder_ / "tape_chroma.tbc");
    ASSERT_FALSE(colour.empty());
    // The zero of the unsigned samples is 32768, which is the smallest signed number.
    EXPECT_TRUE(std::all_of(colour.begin(), colour.end(), [](s16 value) { return value == -32768; }));
}

/// Tests a tape of a home computer, which has one very long vertical pulse.
TEST_P(RfTapeTest, FindsASolidVerticalPulse) {
    test::TapeOptions tape = bars();
    tape.solid = true;
    const auto report = decode(tape);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().system, GetParam().system);
    EXPECT_EQ(report.value().lost_fields, 0U);
    expect_bars(report.value().video, 10.0);
}

/// The formats of the tests. Three recorders have an error of the carrier.
constexpr std::array kTapes{
    TapeCase{RfMedium::vhs, VideoSystem::ntsc, 0.1e6}, TapeCase{RfMedium::vhs, VideoSystem::pal, -0.1e6},
    TapeCase{RfMedium::vhs, VideoSystem::pal_m, 0.0}, TapeCase{RfMedium::svhs, VideoSystem::ntsc, 0.1e6},
    TapeCase{RfMedium::svhs, VideoSystem::pal, 0.0}};

INSTANTIATE_TEST_SUITE_P(Tapes, RfTapeTest, testing::ValuesIn(kTapes), [](const auto& one) {
    const VideoSystem system = one.param.system;
    const char* const end = system == VideoSystem::pal ? "Pal" : system == VideoSystem::pal_m ? "PalM" : "Ntsc";
    return std::string(one.param.medium == RfMedium::svhs ? "SuperVhs" : "Vhs") + end;
});

/// Tests that a capture without a known signal gives an error and no files.
TEST(RfDecodeErrorTest, RefusesNoise) {
    const test::ScratchFolder folder;
    std::mt19937 random(5);
    std::normal_distribution<f32> noise(0.0F, 0.1F);
    std::vector<f32> samples(2'000'000);
    std::generate(samples.begin(), samples.end(), [&] { return noise(random); });
    test::write_rf_file(folder / "noise.s16", samples);
    const auto source = open_rf_source(folder / "noise.s16");
    ASSERT_TRUE(source.ok());
    EXPECT_EQ(examine_rf(*source.value()).value().system, VideoSystem::other);
    const auto report = RfDecode(*source.value(), folder / "noise", {}).run();
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::unsupported);
    EXPECT_FALSE(std::filesystem::exists(folder / "noise.tbc"));
}

}  // namespace
}  // namespace dc::analog
