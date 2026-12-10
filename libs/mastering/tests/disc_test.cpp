// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/ddp.hpp>
#include <deckcast/mastering/disc.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::formats::PcmAudio;
using namespace dc::mastering;  // NOLINT(google-build-using-namespace): the test uses many names.

/// Makes a track of a constant value: each frame of channel 0 is the value, channel 1 is minus it.
PcmAudio constant(double seconds, float value, std::uint16_t channels = 2) {
    PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = channels;
    const auto frames = static_cast<std::size_t>(seconds * 44100.0 + 0.5);
    audio.samples.resize(frames * channels);
    for (std::size_t f = 0; f < frames; ++f) {
        audio.samples[f * channels] = value;
        if (channels == 2) {
            audio.samples[f * channels + 1] = -value;
        }
    }
    return audio;
}

/// Gives the disc data of n tracks with titles and the default pause.
DiscInfo info_of(std::size_t n) {
    DiscInfo info;
    info.title = "Album";
    info.performer = "Artist";
    info.upc = "0123456789012";
    for (std::size_t i = 0; i < n; ++i) {
        DiscTrack t;
        t.title = "Track " + std::to_string(i + 1);
        info.tracks.push_back(t);
    }
    return info;
}

/// Reads a whole source into bytes.
std::vector<std::uint8_t> read_all(const dc::cd::BurnSource& source, std::int64_t frames) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(frames) * 4);
    for (std::size_t done = 0; done < out.size(); done += 2352 * 75) {
        const std::size_t n = std::min<std::size_t>(2352 * 75, out.size() - done);
        auto ok = source(std::span(out).subspan(done, n));
        EXPECT_TRUE(ok.ok());
    }
    return out;
}

/// Gives the 16-bit sample of a channel at a frame of a stream.
std::int16_t sample_at(const std::vector<std::uint8_t>& bytes, std::int64_t frame, int channel) {
    const auto i = static_cast<std::size_t>(frame * 4 + channel * 2);
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(bytes[i] | (bytes[i + 1] << 8U)));
}

/// The pauses are silence between the tracks, a pause of 0 is gapless, and each boundary goes to
/// the start of its sector.
TEST(DiscLayout, Sectors) {
    const std::vector<PcmAudio> tracks{constant(10.0, 0.25F), constant(5.5, 0.25F), constant(6.0, 0.25F)};
    DiscInfo info = info_of(3);
    info.tracks[2].pause_s = 0.0;
    info.tracks[0].index_s = {5.0};
    info.tracks[1].isrc = "USABC2600001";
    auto plan = disc_layout(tracks, info);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto& p = plan.value();
    EXPECT_EQ(p.start_frames, (std::vector<std::int64_t>{0, 529200, 771750}));
    EXPECT_EQ(p.pause_frames, (std::vector<std::int64_t>{0, 88200, 0}));
    EXPECT_EQ(p.frames, 1763 * 588);
    const auto& t = p.layout.tracks;
    ASSERT_EQ(t.size(), 3U);
    EXPECT_EQ(t[0].pregap, 0);
    EXPECT_EQ(t[0].sectors, 750);
    EXPECT_EQ(t[0].indexes, (std::vector<std::int32_t>{375}));
    EXPECT_EQ(t[1].pregap, 150);
    EXPECT_EQ(t[1].sectors, 412);
    EXPECT_EQ(t[1].isrc, "USABC2600001");
    EXPECT_EQ(t[2].pregap, 0);
    EXPECT_EQ(t[2].sectors, 451);
    EXPECT_EQ(dc::cd::layout_sectors(p.layout), 1763);
    EXPECT_EQ(p.layout.mcn, "0123456789012");
    ASSERT_TRUE(p.layout.cd_text.has_value());
    EXPECT_EQ(p.layout.cd_text->blocks.at(0).tracks.at(1).title, "Track 2");

    DiscInfo no_text;
    no_text.tracks.resize(3);
    auto plain = disc_layout(tracks, no_text);
    ASSERT_TRUE(plain.ok());
    EXPECT_FALSE(plain.value().layout.cd_text.has_value());
}

/// Tracks that a CD cannot hold, and disc data that does not fit, give invalid_argument.
TEST(DiscLayout, Errors) {
    const std::vector<PcmAudio> good{constant(5.0, 0.1F)};
    auto expect_invalid = [](std::span<const PcmAudio> tracks, const DiscInfo& info) {
        auto plan = disc_layout(tracks, info);
        ASSERT_FALSE(plan.ok());
        EXPECT_EQ(plan.error().code, ErrorCode::invalid_argument);
    };
    expect_invalid({}, info_of(0));
    expect_invalid(good, info_of(2));
    std::vector<PcmAudio> rate{constant(5.0, 0.1F)};
    rate[0].sample_rate = 48000;
    expect_invalid(rate, info_of(1));
    std::vector<PcmAudio> surround{constant(5.0, 0.1F)};
    surround[0].channels = 6;
    expect_invalid(surround, info_of(1));
    const std::vector<PcmAudio> short_track{constant(2.0, 0.1F)};
    expect_invalid(short_track, info_of(1));
    DiscInfo bad_index = info_of(1);
    bad_index.tracks[0].index_s = {3.0, 2.0};
    expect_invalid(good, bad_index);
    DiscInfo bad_isrc = info_of(1);
    bad_isrc.tracks[0].isrc = "bad";
    expect_invalid(good, bad_isrc);
}

/// The source gives the tracks at their start frames, silence in the pauses and at the end, and the
/// same sample on both channels for a mono track.
TEST(DiscAudio, Stream) {
    const std::vector<PcmAudio> tracks{constant(4.5, 0.5F), constant(4.25, 0.25F, 1)};
    DiscInfo info = info_of(2);
    info.tracks[1].pause_s = 1.0;
    auto plan = disc_layout(tracks, info);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    const auto bytes = read_all(disc_audio_source(tracks, plan.value()), plan.value().frames);
    const std::int64_t second = plan.value().start_frames[1];
    EXPECT_EQ(sample_at(bytes, 0, 0), 16384);
    EXPECT_EQ(sample_at(bytes, 0, 1), -16384);
    EXPECT_EQ(sample_at(bytes, second - 1, 0), 0);
    EXPECT_EQ(sample_at(bytes, second - 44100, 1), 0);
    EXPECT_EQ(sample_at(bytes, second, 0), 8192);
    EXPECT_EQ(sample_at(bytes, second, 1), 8192);
    EXPECT_EQ(sample_at(bytes, plan.value().frames - 1, 0), 0);

    // Dither with a seed repeats, and stays within one LSB of the value.
    DiscAudioOptions dither;
    dither.dither = true;
    dither.noise_shaping = dc::dsp::NoiseShaping::none;
    const auto a = read_all(disc_audio_source(tracks, plan.value(), dither), plan.value().frames);
    const auto b = read_all(disc_audio_source(tracks, plan.value(), dither), plan.value().frames);
    EXPECT_EQ(a, b);
    EXPECT_NEAR(sample_at(a, 1000, 0), 16384, 2);
}

/// export_ddp() writes a fileset that read_ddp() reads back with the same layout and audio, with
/// good checksums and the PQ sheets, and counts clipped samples.
TEST(DiscExport, Ddp) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_mastering_ddp_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const std::vector<PcmAudio> tracks{constant(4.5, 1.5F), constant(5.0, 0.25F)};
    DiscInfo info = info_of(2);
    info.tracks[1].isrc = "USABC2600002";
    std::vector<double> parts;
    DdpExportOptions options;
    auto report = export_ddp(dir, tracks, info, options, [&](double part) {
        parts.push_back(part);
        return true;
    });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().clipped, static_cast<std::int64_t>(tracks[0].samples.size()));
    EXPECT_FALSE(parts.empty());
    EXPECT_TRUE(std::filesystem::exists(dir / std::string(pq_sheet_text_name)));
    EXPECT_TRUE(std::filesystem::exists(dir / std::string(pq_sheet_csv_name)));

    auto image = dc::cd::read_ddp(dir);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_EQ(image.value().master_id, "0123456789012");
    const auto& layout = image.value().layout;
    ASSERT_EQ(layout.tracks.size(), 2U);
    EXPECT_EQ(layout.tracks[0].sectors, report.value().plan.layout.tracks[0].sectors);
    EXPECT_EQ(layout.tracks[1].pregap, 150);
    EXPECT_EQ(layout.tracks[1].isrc, "USABC2600002");
    EXPECT_EQ(layout.mcn, "0123456789012");
    ASSERT_TRUE(layout.cd_text.has_value());
    EXPECT_EQ(layout.cd_text->blocks.at(0).album.title, "Album");

    auto source = dc::cd::ddp_audio_source(image.value());
    ASSERT_TRUE(source.ok());
    const auto from_ddp = read_all(source.value(), report.value().plan.frames);
    const auto direct = read_all(disc_audio_source(tracks, report.value().plan), report.value().plan.frames);
    EXPECT_EQ(from_ddp, direct);
    EXPECT_EQ(sample_at(from_ddp, 0, 0), 32767);
    EXPECT_EQ(sample_at(from_ddp, 0, 1), -32768);

    auto checks = dc::cd::verify_ddp_checksums(dir);
    ASSERT_TRUE(checks.ok()) << checks.error().message;
    for (const auto& c : checks.value()) {
        EXPECT_TRUE(c.ok) << c.checksum_file << " " << c.file;
    }

    auto stopped = export_ddp(dir, tracks, info, options, [](double) { return false; });
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
    std::filesystem::remove_all(dir, ec);
}

}  // namespace
