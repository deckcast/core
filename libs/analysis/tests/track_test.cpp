// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/track.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <numbers>
#include <vector>

#include "analysis_test_util.hpp"
#include "drums.hpp"
#include "song_util.hpp"

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

using dc::analysis::analyze;
using dc::analysis::analyze_album;
using dc::analysis::analyze_file;
using dc::analysis::TrackAnalysisOptions;
using dc::analysis::TrackAnalyzer;
using dc::analysis::test::sine;
using dc::analysis::test::TempFile;

/// One pass gives the loudness, the track gain and the waveform data.
TEST(TrackAnalysis, AnalyzeInMemory) {
    const auto audio = sine(44100, 2, 1000.0, -23.0, 5.0);
    const auto result = analyze(audio);
    ASSERT_TRUE(result.ok());
    const auto& a = result.value();
    EXPECT_EQ(a.frames, audio.frames());
    EXPECT_DOUBLE_EQ(a.duration_s(), 5.0);
    EXPECT_EQ(a.channels, 2U);
    ASSERT_TRUE(a.loudness.has_value());
    EXPECT_NEAR(a.loudness->integrated_lufs, -23.0, 0.1);
    EXPECT_NEAR(a.loudness->sample_peak, dc::analysis::test::amplitude_of(-23.0), 0.001);
    ASSERT_TRUE(a.replay_gain.has_value());
    EXPECT_NEAR(a.replay_gain->gain_db, 5.0, 0.1);
    ASSERT_TRUE(a.waveform.has_value());
    EXPECT_EQ(a.waveform->bins.size(), 500U);
}

/// A mono track is measured as dual mono by default, so it has the loudness of the same stereo track.
TEST(TrackAnalysis, MonoIsDualMono) {
    const auto mono = analyze(sine(48000, 1, 1000.0, -23.0, 5.0));
    ASSERT_TRUE(mono.ok());
    EXPECT_NEAR(mono.value().loudness->integrated_lufs, -23.0, 0.1);

    TrackAnalysisOptions single;
    single.mono_as_dual_mono = false;
    const auto one_speaker = analyze(sine(48000, 1, 1000.0, -23.0, 5.0), single);
    ASSERT_TRUE(one_speaker.ok());
    EXPECT_NEAR(one_speaker.value().loudness->integrated_lufs, -26.0, 0.1);
}

/// The options turn off the parts that are not necessary.
TEST(TrackAnalysis, OptionsTurnOffParts) {
    TrackAnalysisOptions only_waveform;
    only_waveform.loudness = false;
    const auto a = analyze(sine(48000, 2, 1000.0, -10.0, 1.0), only_waveform);
    ASSERT_TRUE(a.ok());
    EXPECT_FALSE(a.value().loudness.has_value());
    EXPECT_FALSE(a.value().replay_gain.has_value());
    EXPECT_TRUE(a.value().waveform.has_value());

    TrackAnalysisOptions only_loudness;
    only_loudness.waveform = false;
    const auto b = analyze(sine(48000, 2, 1000.0, -10.0, 1.0), only_loudness);
    ASSERT_TRUE(b.ok());
    EXPECT_TRUE(b.value().loudness.has_value());
    EXPECT_FALSE(b.value().waveform.has_value());

    EXPECT_FALSE(TrackAnalyzer::create(0.0, 2).ok());
    EXPECT_FALSE(TrackAnalyzer::create(48000.0, 0, only_waveform).ok());
}

/// One pass also gives the tempo, the beat grid and the key of a track with drums and chords.
TEST(TrackAnalysis, TempoAndKey) {
    dc::analysis::test::DrumPattern pattern;
    pattern.bpm = 126.0;
    pattern.first_beat_s = 0.1;
    pattern.seconds = 20.0;
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples = dc::analysis::test::drums(pattern);
    // A minor chords (A, D, E and A again), two seconds each, under the drums.
    const int chords[4][3] = {{57, 60, 64}, {62, 65, 69}, {64, 68, 71}, {57, 60, 64}};
    for (usize f = 0; f < audio.frames(); ++f) {
        const f64 t = static_cast<f64>(f) / 44100.0;
        const auto& chord = chords[static_cast<usize>(t / 2.0) % 4];
        f64 v = 0.0;
        for (const int note : chord) {
            const f64 hz = 440.0 * std::pow(2.0, (note - 69) / 12.0);
            v += std::sin(2.0 * std::numbers::pi * hz * t) + 0.5 * std::sin(4.0 * std::numbers::pi * hz * t);
        }
        audio.samples[2 * f] += static_cast<f32>(0.06 * v);
        audio.samples[2 * f + 1] += static_cast<f32>(0.06 * v);
    }
    const auto result = analyze(audio);
    ASSERT_TRUE(result.ok());
    ASSERT_TRUE(result.value().tempo.has_value());
    EXPECT_NEAR(result.value().tempo->grid.bpm, 126.0, 0.01);
    EXPECT_NEAR(result.value().tempo->grid.nearest_beat_s(0.1), 0.1, 0.012);
    ASSERT_TRUE(result.value().key.has_value());
    EXPECT_EQ(dc::analysis::key_name(result.value().key->key), "Am");

    TrackAnalysisOptions neither;
    neither.tempo = false;
    neither.key = false;
    const auto none = analyze(audio, neither);
    ASSERT_TRUE(none.ok());
    EXPECT_FALSE(none.value().tempo.has_value());
    EXPECT_FALSE(none.value().key.has_value());
}

/// The options turn off the vocal analysis and the suggestions.
TEST(TrackAnalysis, SuggestionsCanBeOff) {
    const auto song = dc::analysis::test::standard_song();
    TrackAnalysisOptions options;
    options.vocals = false;
    options.suggestions = false;
    const auto off = dc::analysis::test::analyse_song(song, options);
    EXPECT_FALSE(off.vocals.has_value());
    EXPECT_FALSE(off.structure.has_value());
    EXPECT_TRUE(off.cues.empty());
    EXPECT_TRUE(off.loops.empty());

    // Without vocal data, the loops are not checked for vocals, and there is no vocal cue.
    options.suggestions = true;
    const auto no_vocals = dc::analysis::test::analyse_song(song, options);
    ASSERT_TRUE(no_vocals.structure.has_value());
    EXPECT_FALSE(no_vocals.cues.empty());
    EXPECT_FALSE(no_vocals.loops.empty());
    for (const auto& c : no_vocals.cues) {
        EXPECT_NE(c.kind, dc::analysis::SuggestedCueKind::vocal_in);
    }
}

#ifdef DC_ANALYSIS_HAS_MEDIA

/// Writes audio to a 24-bit WAV file.
void write(const TempFile& file, const dc::formats::PcmAudio& audio) {
    ASSERT_TRUE(dc::formats::write_wav(file.path(), audio, dc::formats::SampleFormat::int24).ok());
}

/// analyze_file() decodes the file and gives the same result as the audio in memory.
TEST(TrackAnalysis, AnalyzeFile) {
    const TempFile file("track.wav");
    const auto audio = sine(44100, 2, 440.0, -14.0, 4.0);
    write(file, audio);
    const auto result = analyze_file(file.path());
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(result.value().frames, audio.frames());
    EXPECT_NEAR(result.value().loudness->integrated_lufs, analyze(audio).value().loudness->integrated_lufs, 0.01);

    const auto missing = analyze_file(dc::analysis::test::TempFile("missing.wav").path());
    EXPECT_FALSE(missing.ok());
}

/// analyze_album() gives each track and the album gain of all tracks together.
TEST(TrackAnalysis, AnalyzeAlbum) {
    const TempFile quiet("quiet.wav");
    const TempFile loud("loud.wav");
    write(quiet, sine(48000, 2, 1000.0, -23.0, 10.0));
    write(loud, sine(48000, 2, 1000.0, -13.0, 10.0));
    const std::vector<std::filesystem::path> files{quiet.path(), loud.path()};
    const auto album = analyze_album(files);
    ASSERT_TRUE(album.ok()) << album.error().message;
    ASSERT_EQ(album.value().tracks.size(), 2U);
    EXPECT_NEAR(album.value().tracks[0].replay_gain->gain_db, 5.0, 0.1);
    EXPECT_NEAR(album.value().tracks[1].replay_gain->gain_db, -5.0, 0.1);
    ASSERT_TRUE(album.value().album_gain.has_value());
    EXPECT_NEAR(album.value().album_gain->gain_db, -18.0 - (-13.0 + 10.0 * std::log10(1.1 / 2.0)), 0.1);

    TrackAnalysisOptions no_loudness;
    no_loudness.loudness = false;
    EXPECT_FALSE(analyze_album(files, no_loudness).ok());
}

#else

/// Without dc_media, file analysis is not available.
TEST(TrackAnalysis, FileNeedsMedia) {
    const auto result = analyze_file("any.wav");
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, dc::ErrorCode::unsupported);
}

#endif

}  // namespace
