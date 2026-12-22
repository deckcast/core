// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dsp/dsd.hpp>
#include <deckcast/sacd/render.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>

namespace dc::sacd {
namespace {

/// The PCM rate of the test sine: 2 × 44100.
constexpr u32 kPcmRate = 88'200;

/// Makes interleaved stereo PCM of a 1 kHz sine at a level, for a number of SACD frames.
std::vector<f32> sine(u64 frames, f32 level, u32 rate = kPcmRate) {
    const auto n = static_cast<usize>(frames * rate / kFramesPerSecond);
    std::vector<f32> out(n * 2);
    for (usize i = 0; i < n; ++i) {
        const auto v = static_cast<f32>(level * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<f64>(i) / rate));
        out[2 * i] = v;
        out[2 * i + 1] = v;
    }
    return out;
}

/// Makes stereo DSD64 of a 1 kHz sine at a level, for a number of SACD frames.
formats::DsdAudio dsd_sine(u64 frames, f32 level) {
    auto conv = dsp::PcmToDsd::make(kPcmRate, kSacdDsdRate, 2);
    formats::DsdAudio audio;
    audio.channels.resize(2);
    conv.value().process(sine(frames, level), audio.channels);
    conv.value().finish(audio.channels);
    audio.samples = frames * kFrameBytes * 8;
    return audio;
}

/// Gives the RMS level of the left channel of DSD between two times in SACD frames, through DSD to PCM.
f64 level(const std::vector<std::vector<u8>>& channels, u64 first_frame, u64 frames) {
    auto conv = dsp::DsdToPcm::make(kSacdDsdRate, kPcmRate, channels.size());
    std::vector<std::span<const u8>> spans;
    for (const auto& ch : channels) {
        spans.emplace_back(ch);
    }
    std::vector<f32> pcm;
    conv.value().process(spans, pcm);
    conv.value().finish(pcm);
    const u64 per_frame = kPcmRate / kFramesPerSecond;
    f64 sum = 0;
    u64 count = 0;
    for (u64 i = first_frame * per_frame; i < (first_frame + frames) * per_frame; ++i) {
        const f64 v = pcm[static_cast<usize>(i) * channels.size()];
        sum += v * v;
        ++count;
    }
    return std::sqrt(sum / static_cast<f64>(count));
}

/// Gives the bytes of a range of SACD frames of each channel.
std::vector<std::vector<u8>> slice(const formats::DsdAudio& audio, u64 first, u64 frames) {
    std::vector<std::vector<u8>> out;
    for (const auto& ch : audio.channels) {
        out.emplace_back(ch.begin() + static_cast<std::ptrdiff_t>(first * kFrameBytes),
                         ch.begin() + static_cast<std::ptrdiff_t>((first + frames) * kFrameBytes));
    }
    return out;
}

/// A folder for the test files, removed at the end of a test.
class SacdRender : public ::testing::Test {
protected:
    /// Makes the folder and writes a DSF and a DSDIFF file of 2 s of a sine.
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() / "dc_sacd_render_test";
        std::filesystem::create_directories(dir_);
        audio_ = dsd_sine(150, 0.25F);
        ASSERT_TRUE(formats::write_dsf(dir_ / "sine.dsf", audio_).ok());
        ASSERT_TRUE(formats::write_dsdiff(dir_ / "sine.dff", audio_).ok());
    }

    /// Removes the folder.
    void TearDown() override { std::filesystem::remove_all(dir_); }

    /// Gives the path of a test file as UTF-8.
    std::string file(const char* name) const { return (dir_ / name).string(); }

    std::filesystem::path dir_;  ///< The folder.
    formats::DsdAudio audio_;    ///< The audio of the DSD files.
};

/// Gives a reader of clips that uses read_clip with no PCM reader.
ClipReadFn dsd_reader() {
    return [](const Clip& clip, u32 channels) {
        /// Reads the clip from its file.
        return read_clip(clip, channels);
    };
}

/// A cut of a DSF or DSDIFF file on frames keeps the DSD bits, and two clips follow each other.
TEST_F(SacdRender, KeepsTheBitsOfCuts) {
    Clip clip{1, file("sine.dsf"), 10, 50, 0.0F, 0, 0, dsp::FadeCurve::linear};
    auto dsf = read_clip(clip, 2);
    ASSERT_TRUE(dsf.ok()) << dsf.error().message;
    EXPECT_EQ(dsf.value(), slice(audio_, 10, 50));
    clip.file = file("sine.dff");
    auto dff = read_clip(clip, 2);
    ASSERT_TRUE(dff.ok()) << dff.error().message;
    EXPECT_EQ(dff.value(), slice(audio_, 10, 50));

    Project p;
    Area area;
    add_clip(p, area, file("sine.dsf"), 0, 40);
    add_clip(p, area, file("sine.dff"), 100, 30);
    RenderReport report;
    auto out = render_area_audio(area, dsd_reader(), &report);
    ASSERT_TRUE(out.ok()) << out.error().message;
    auto expect = slice(audio_, 0, 40);
    const auto second = slice(audio_, 100, 30);
    for (usize c = 0; c < 2; ++c) {
        expect[c].insert(expect[c].end(), second[c].begin(), second[c].end());
    }
    EXPECT_EQ(out.value().channels, expect);
    EXPECT_EQ(out.value().samples, 70 * kFrameBytes * 8);
    EXPECT_EQ(report.frames, 70U);
    EXPECT_EQ(report.clips, 2U);
    EXPECT_EQ(report.kept_clips, 2U);
    EXPECT_EQ(report.edits, 0U);
}

/// A DSDIFF file with DST frames is decoded (here with plain frames, which the DST format allows).
TEST_F(SacdRender, DecodesDstFiles) {
    formats::DsdFileFormat format;
    format.kind = formats::DsdFileKind::dsdiff_dst;
    auto writer = formats::DsdFileWriter::create(dir_ / "plain.dst.dff", format);
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    for (u64 f = 0; f < 20; ++f) {
        std::vector<u8> frame{0x40};
        for (u64 b = 0; b < kFrameBytes; ++b) {
            frame.push_back(audio_.channels[0][static_cast<usize>(f * kFrameBytes + b)]);
            frame.push_back(audio_.channels[1][static_cast<usize>(f * kFrameBytes + b)]);
        }
        ASSERT_TRUE(writer.value().write_dst_frame(frame).ok());
    }
    ASSERT_TRUE(writer.value().finish().ok());
    const auto probe = probe_audio(file("plain.dst.dff"));
    ASSERT_TRUE(probe.has_value());
    EXPECT_TRUE(probe->dst);
    EXPECT_EQ(probe->frames, 20U);
    auto out = read_clip({1, file("plain.dst.dff"), 5, 10, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2);
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(out.value(), slice(audio_, 5, 10));
    EXPECT_EQ(read_clip({1, file("plain.dst.dff"), 15, 10, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2).error().code,
              ErrorCode::invalid_argument);
}

/// A PCM file goes through PCM to DSD with the exact length, and keeps its level.
TEST_F(SacdRender, ConvertsPcm) {
    const PcmReadFn pcm = [](const std::string&, u64, u64 frames) -> Result<PcmBlock> {
        /// Gives a sine for the frames.
        return PcmBlock{kPcmRate, 2, sine(frames, 0.25F)};
    };
    std::ofstream(dir_ / "master.wav") << "RIFF....WAVE";
    auto out = read_clip({1, file("master.wav"), 0, 75, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2, pcm);
    ASSERT_TRUE(out.ok()) << out.error().message;
    ASSERT_EQ(out.value().size(), 2U);
    EXPECT_EQ(out.value()[0].size(), 75 * kFrameBytes);
    EXPECT_NEAR(level(out.value(), 20, 40), 0.25 / std::sqrt(2.0), 0.01);
    EXPECT_EQ(read_clip({1, file("master.wav"), 0, 75, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2).error().code,
              ErrorCode::unsupported);
    EXPECT_EQ(read_clip({1, file("master.wav"), 0, 75, 0.0F, 0, 0, dsp::FadeCurve::linear}, 6, pcm).error().code,
              ErrorCode::invalid_argument);
    const PcmReadFn odd = [](const std::string&, u64, u64 frames) -> Result<PcmBlock> {
        /// Gives a sine at a rate that PCM to DSD does not take.
        return PcmBlock{96'000, 2, sine(frames, 0.25F, 96'000)};
    };
    EXPECT_EQ(read_clip({1, file("master.wav"), 0, 75, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2, odd).error().code,
              ErrorCode::unsupported);
}

/// The gain and the fades of a clip change its level in DXD.
TEST_F(SacdRender, AppliesGainAndFades) {
    Project p;
    Area area;
    add_clip(p, area, file("sine.dsf"), 0, 150);
    area.clips[0].gain_db = -6.0F;
    area.clips[0].fade_out = 30;
    area.clips[0].curve = dsp::FadeCurve::linear;
    RenderReport report;
    auto out = render_area_audio(area, dsd_reader(), &report);
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(report.edits, 2U);
    EXPECT_EQ(report.kept_clips, 0U);
    EXPECT_EQ(report.modulator_resets, 0U);
    EXPECT_NEAR(level(out.value().channels, 40, 40) / level(audio_.channels, 40, 40), 0.501, 0.01);
    EXPECT_LT(level(out.value().channels, 147, 2), 0.1 * level(audio_.channels, 147, 2));

    area.clips[0].gain_db = 0.0F;
    area.clips[0].fade_out = 0;
    area.clips[0].fade_in = 30;
    out = render_area_audio(area, dsd_reader(), &report);
    ASSERT_TRUE(out.ok());
    EXPECT_EQ(report.edits, 1U);
    EXPECT_LT(level(out.value().channels, 1, 2), 0.1 * level(audio_.channels, 1, 2));
    EXPECT_NEAR(level(out.value().channels, 60, 40), level(audio_.channels, 60, 40), 0.002);
}

/// Bad files, bad clips, a wrong reader and a cancel give errors.
TEST_F(SacdRender, RefusesBadInput) {
    EXPECT_EQ(read_clip({1, file("missing.dsf"), 0, 10, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2).error().code,
              ErrorCode::io);
    EXPECT_EQ(read_clip({1, file("sine.dsf"), 100, 60, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(read_clip({1, file("sine.dsf"), 0, 10, 0.0F, 0, 0, dsp::FadeCurve::linear}, 6).error().code,
              ErrorCode::invalid_argument);
    auto fast = audio_;
    fast.sample_rate = 2 * kSacdDsdRate;
    ASSERT_TRUE(formats::write_dsf(dir_ / "fast.dsf", fast).ok());
    EXPECT_EQ(read_clip({1, file("fast.dsf"), 0, 10, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2).error().code,
              ErrorCode::unsupported);

    Project p;
    Area area;
    add_clip(p, area, file("sine.dsf"), 0, 10);
    const ClipReadFn wrong = [](const Clip&, u32) -> Result<std::vector<std::vector<u8>>> {
        /// Gives one byte too few.
        return std::vector<std::vector<u8>>(2, std::vector<u8>(10 * kFrameBytes - 1));
    };
    const DsdSinkFn none = [](std::span<const std::vector<u8>>) -> Result<void> {
        /// Drops the bytes.
        return {};
    };
    EXPECT_EQ(render_area(area, wrong, none).error().code, ErrorCode::internal);
    std::atomic<bool> cancel{true};
    EXPECT_EQ(render_area(area, dsd_reader(), none, {}, &cancel).error().code, ErrorCode::conflict);
    area.clips[0].fade_in = 8;
    area.clips[0].fade_out = 8;
    EXPECT_EQ(render_area(area, dsd_reader(), none).error().code, ErrorCode::invalid_argument);
    area.clips[0].length = 0;
    EXPECT_EQ(render_area(area, dsd_reader(), none).error().code, ErrorCode::invalid_argument);
    const DsdSinkFn full = [](std::span<const std::vector<u8>>) -> Result<void> {
        /// Fails as a full disk does.
        return fail(ErrorCode::io, "full");
    };
    area.clips[0] = {9, file("sine.dsf"), 0, 10, 0.0F, 0, 0, dsp::FadeCurve::linear};
    EXPECT_EQ(render_area(area, dsd_reader(), full).error().code, ErrorCode::io);
}

/// The probe reads DSF and DSDIFF headers and gives other files to the PCM probe.
TEST_F(SacdRender, ProbesFiles) {
    auto dsf = probe_audio(file("sine.dsf"));
    ASSERT_TRUE(dsf.has_value());
    EXPECT_TRUE(dsf->dsd);
    EXPECT_FALSE(dsf->dst);
    EXPECT_EQ(dsf->channels, 2U);
    EXPECT_EQ(dsf->sample_rate, kSacdDsdRate);
    EXPECT_EQ(dsf->frames, 150U);
    auto dff = probe_audio(file("sine.dff"));
    ASSERT_TRUE(dff.has_value());
    EXPECT_EQ(dff->frames, 150U);
    EXPECT_FALSE(probe_audio(file("missing.dsf")).has_value());
    std::ofstream(dir_ / "x.wav") << "RIFF";
    EXPECT_FALSE(probe_audio(file("x.wav")).has_value());
    const auto wav = probe_audio(file("x.wav"), [](const std::string&) -> std::optional<AudioProbe> {
        /// Says that the file is stereo PCM.
        return AudioProbe{false, false, 2, 96'000, 75};
    });
    ASSERT_TRUE(wav.has_value());
    EXPECT_FALSE(wav->dsd);
}

}  // namespace
}  // namespace dc::sacd
