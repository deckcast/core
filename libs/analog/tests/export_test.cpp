// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/export.hpp>
#include <deckcast/analog/sound.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/video_reader.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <memory>

#include "analog_test_util.hpp"

namespace dc::analog {
namespace {

using namespace test;

/// The video frames of the test disc.
constexpr u32 kFrames = 10;
/// The channel bits of the digital track in one PAL field: 4.3218 MHz / 50.
constexpr u32 kFieldBits = 86'436;

/// Gives a sample of the digital sound.
s16 digital_sample(u64 frame, usize channel) {
    return static_cast<s16>(std::lround(12000.0 * std::sin(static_cast<f64>(frame) * (channel == 0 ? 0.05 : 0.08))));
}

/// Makes a PAL disc with a picture, an analogue sound and a digital track.
class ExportTest : public ::testing::Test {
protected:
    /// Writes the set.
    /// @param data_track  The digital track has two sound sections and then data sectors.
    void make_disc(bool data_track) {
        std::vector<u8> pcm(usize{882} * 2 * kFrames * 4);
        for (usize i = 0; i < pcm.size() / 4; ++i) {
            endian::put_le16(pcm.data() + 4 * i, static_cast<u32>(i % 20000));
            endian::put_le16(pcm.data() + 4 * i + 2, static_cast<u32>(-static_cast<s32>(i % 20000)));
        }
        write_bytes(folder_ / "disc.pcm", pcm);

        EfmWriter writer;
        u64 sample = 0;
        for (u32 i = 0; i < 36; ++i) {
            std::array<u8, 2352> bytes{};
            const bool data = data_track && i >= 12;
            if (data) {
                std::array<u8, 2048> user{};
                user.fill(static_cast<u8>(i));
                fs::encode_mode1_sector(i, user, bytes);
                fs::scramble_cd_sector(bytes);
            } else {
                for (usize k = 0; k < 588; ++k, ++sample) {
                    endian::put_le16(bytes.data() + 4 * k, static_cast<u32>(digital_sample(sample, 0)));
                    endian::put_le16(bytes.data() + 4 * k + 2, static_cast<u32>(digital_sample(sample, 1)));
                }
            }
            const u32 start = data ? 12 : 0;
            writer.add_section(bytes, make_q(data ? 4 : 0, 1, data ? 2 : 1, 1, i - start, 150 + i));
        }
        writer.flush();
        write_bytes(folder_ / "disc.efm", writer.t_values());

        TbcSetOptions options;
        options.shape = kPal;
        options.fields = 2 * kFrames;
        options.field_extra = R"(,"audioSamples":882)";
        options.t_values = values_of_fields(writer.t_values());
        const auto file = write_tbc_set(folder_, "disc", options, [](u32, f64) { return from_rgb(0.8, 0.4, 0.2); });

        auto opened = open_capture(file);
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        capture_ = std::move(opened).value();
        ASSERT_EQ(capture_->info().frames, kFrames);
    }

    /// Divides the T-values between the fields of the video by their length.
    static std::vector<u32> values_of_fields(const std::vector<u8>& values) {
        std::vector<u32> out(usize{2} * kFrames);
        u64 bits = 0;
        for (const u8 value : values) {
            if (const auto field = static_cast<usize>(bits / kFieldBits); field < out.size()) {
                ++out[field];
            }
            bits += value;
        }
        return out;
    }

    ScratchFolder folder_;
    std::unique_ptr<Capture> capture_;
};

/// Tests the video files of both kinds: the number of frames, the shape, the colour and the sound tracks.
TEST_F(ExportTest, WritesVideo) {
    make_disc(false);
    for (const auto kind : {media::VideoFileKind::ffv1, media::VideoFileKind::prores}) {
        const auto file = folder_ / (std::string("out") + media::file_extension(kind));
        VideoExportOptions options;
        options.kind = kind;
        options.range = {2, 6};
        options.threads = 3;
        auto report = VideoExport(*capture_, file, options).run();
        ASSERT_TRUE(report.ok()) << report.error().message;
        EXPECT_EQ(report.value().frames, 6U);
        EXPECT_EQ(report.value().grey_frames, 0U);
        EXPECT_EQ(report.value().sound_tracks, 2U);

        media::VideoReaderOptions one_thread;
        one_thread.threads = 1;
        auto reader = media::VideoReader::open(file, one_thread);
        ASSERT_TRUE(reader.ok()) << reader.error().message;
        EXPECT_EQ(reader.value()->info().width, 922U);
        EXPECT_EQ(reader.value()->info().height, 576U);
        EXPECT_NEAR(reader.value()->info().frame_rate, 25.0, 0.01);
        EXPECT_NEAR(reader.value()->info().display_aspect, 922 * 0.8317 / 576, 0.01);
        u32 frames = 0;
        std::vector<u8> rgba(usize{64} * 48 * 4);
        for (;;) {
            auto frame = reader.value()->read();
            ASSERT_TRUE(frame.ok()) << frame.error().message;
            if (!frame.value()) {
                break;
            }
            ++frames;
            ASSERT_TRUE(media::VideoScaler().scale(frame.value(), {rgba, 64 * 4, 64, 48}).ok());
            const u8* pixel = rgba.data() + 4 * (24 * 64 + 32);
            EXPECT_NEAR(pixel[0], 204, 8);
            EXPECT_NEAR(pixel[1], 102, 8);
            EXPECT_NEAR(pixel[2], 51, 8);
        }
        EXPECT_EQ(frames, 6U);
        // The file exists now, so a second task must not replace it.
        EXPECT_EQ(VideoExport(*capture_, file, options).run().error().code, ErrorCode::conflict);
    }
}

/// Tests the analogue sound: the samples of the range and the length.
TEST_F(ExportTest, WritesAnalogueSound) {
    make_disc(false);
    SoundExportOptions options;
    options.range = {1, 4};
    auto report = SoundExport(*capture_, folder_ / "sound.wav", options).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().samples, 4U * 1764);
    auto wav = formats::read_wav(folder_ / "sound.wav");
    ASSERT_TRUE(wav.ok()) << wav.error().message;
    ASSERT_EQ(wav.value().frames(), 4U * 1764);
    EXPECT_EQ(std::lround(wav.value().samples[0] * 32768), 1764);
    EXPECT_EQ(std::lround(wav.value().samples[1] * 32768), -1764);
}

/// Tests the digital sound. The samples of the disc come out after the delay of the error correction.
TEST_F(ExportTest, WritesDigitalSound) {
    make_disc(false);
    EXPECT_FALSE(examine_digital_track(*capture_).value().data);
    SoundExportOptions options;
    options.digital = true;
    options.range = {0, 8};
    auto report = SoundExport(*capture_, folder_ / "sound.wav", options).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().samples, 8U * 1764);
    const auto wav = formats::read_wav(folder_ / "sound.wav");
    ASSERT_TRUE(wav.ok());
    constexpr usize kDelay = CircDecoder::kDelay * 6;
    for (usize i = kDelay; i < 8U * 1764; ++i) {
        ASSERT_EQ(std::lround(wav.value().samples[2 * i] * 32768), digital_sample(i - kDelay, 0)) << i;
        ASSERT_EQ(std::lround(wav.value().samples[2 * i + 1] * 32768), digital_sample(i - kDelay, 1)) << i;
    }

    // A range that starts later gives the same samples as the same part of the full sound.
    options.range = {3, 4};
    ASSERT_TRUE(SoundExport(*capture_, folder_ / "part.wav", options).run().ok());
    const auto part = formats::read_wav(folder_ / "part.wav");
    ASSERT_TRUE(part.ok());
    // The two starts can differ by two frames of the track, which have six samples each.
    const auto full = [&](s64 i) { return wav.value().samples[static_cast<usize>(2 * (3 * 1764 + i))]; };
    s64 shift = -12;
    while (shift <= 12 &&
           (full(500 + shift) != part.value().samples[1000] || full(501 + shift) != part.value().samples[1002])) {
        ++shift;
    }
    ASSERT_LE(shift, 12);
    for (s64 i = 500; i < 3 * 1764; ++i) {
        ASSERT_FLOAT_EQ(part.value().samples[static_cast<usize>(2 * i)], full(i + shift)) << i;
    }
}

/// Tests the disc image of a track with sound and data.
TEST_F(ExportTest, WritesDiscImage) {
    make_disc(true);
    auto report = DigitalImageExport(*capture_, folder_ / "disc.cue", {}).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().first_sector, 150U);
    EXPECT_EQ(report.value().tracks, 2U);
    EXPECT_EQ(report.value().data_tracks, 1U);
    EXPECT_EQ(report.value().missing, 0U);
    EXPECT_EQ(report.value().damaged, 0U);

    auto image = fs::open_cue_image(folder_ / "disc.cue");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& tracks = image.value()->layout().tracks;
    ASSERT_EQ(tracks.size(), 2U);
    EXPECT_EQ(tracks[0].mode, fs::TrackMode::audio);
    EXPECT_EQ(tracks[1].mode, fs::TrackMode::mode1);
    EXPECT_EQ(tracks[1].start, 12);
    ASSERT_GE(tracks[1].end, 27);
    std::array<u8, 2352> sector{};
    for (s32 lba = 12; lba < 27; ++lba) {
        ASSERT_TRUE(image.value()->read_raw(lba, 1, sector).ok());
        EXPECT_TRUE(fs::check_cd_sector(sector)) << lba;
        EXPECT_EQ(sector[16], lba);
    }
    // The data is not sound, so the video gets only the analogue sound.
    EXPECT_TRUE(examine_digital_track(*capture_).value().data);
    VideoExportOptions options;
    options.range = {0, 1};
    EXPECT_EQ(VideoExport(*capture_, folder_ / "out.mkv", options).run().value().sound_tracks, 1U);
}

/// Tests the errors: an empty range, a sound that does not exist and a cancel. No file stays.
TEST_F(ExportTest, Errors) {
    make_disc(false);
    VideoExportOptions options;
    options.range = {kFrames, 1};
    EXPECT_EQ(VideoExport(*capture_, folder_ / "a.mkv", options).run().error().code, ErrorCode::invalid_argument);
    SoundExportOptions sound;
    sound.index = 4;
    EXPECT_EQ(SoundExport(*capture_, folder_ / "a.wav", sound).run().error().code, ErrorCode::not_found);
    std::atomic<bool> cancel{false};
    const JobControl control([&cancel](std::string_view, f64) { cancel = true; }, &cancel);
    EXPECT_EQ(VideoExport(*capture_, folder_ / "a.mkv", {}).run(control).error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(folder_ / "a.mkv"));
    EXPECT_FALSE(std::filesystem::exists(folder_ / "a.mkv.part"));
}

}  // namespace
}  // namespace dc::analog
