// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Track analysis: loudness, ReplayGain, waveform data, tempo, beat grid, key, vocal activity,
/// structure, and suggested cue points and loops of a track or an album in one pass.

#include <deckcast/analysis/cue_points.hpp>
#include <deckcast/analysis/key_detection.hpp>
#include <deckcast/analysis/loop_points.hpp>
#include <deckcast/analysis/replaygain.hpp>
#include <deckcast/analysis/structure.hpp>
#include <deckcast/analysis/tempo.hpp>
#include <deckcast/analysis/vocals.hpp>
#include <deckcast/analysis/waveform.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/dsp/loudness.hpp>
#include <deckcast/formats/pcm.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace dc::analysis {

/// The parts of a track analysis to do.
struct TrackAnalysisOptions {
    bool loudness{true};                 ///< Measure loudness and calculate ReplayGain.
    bool true_peak{true};                ///< Measure the true peak, not only the sample peak.
    bool mono_as_dual_mono{true};        ///< Measure a 1-channel track as dual mono, because it plays on two speakers.
    bool waveform{true};                 ///< Make waveform data.
    WaveformOptions waveform_options;    ///< The settings of the waveform data.
    bool tempo{true};                    ///< Find the tempo, the beats and the beat grid.
    TempoOptions tempo_options;          ///< The settings of the tempo analysis.
    bool key{true};                      ///< Find the key.
    KeyOptions key_options;              ///< The settings of the key analysis.
    bool vocals{true};                   ///< Find the vocal activity (for the loop suggestions).
    VocalOptions vocal_options;          ///< The settings of the vocal analysis.
    bool suggestions{true};              ///< Find the structure, and suggest cue points and loops. Needs the waveform.
    StructureOptions structure_options;  ///< The settings of the structure analysis.
    CueOptions cue_options;              ///< The settings of the cue suggestions.
    LoopOptions loop_options;            ///< The settings of the loop suggestions.
};

/// The loudness values of a track.
struct LoudnessSummary {
    double integrated_lufs{dsp::silence_lufs};  ///< Gated loudness, in LUFS.
    double loudness_range_lu{0.0};              ///< Loudness range, in LU.
    double sample_peak{0.0};                    ///< Largest sample peak, linear.
    double true_peak{0.0};                      ///< Largest true peak (or sample peak), linear.
};

/// The result of a track analysis.
struct TrackAnalysis {
    double sample_rate{0.0};                  ///< The sample rate of the analysed audio.
    std::size_t channels{0};                  ///< The channel count of the analysed audio.
    std::uint64_t frames{0};                  ///< The frame count of the analysed audio.
    std::optional<LoudnessSummary> loudness;  ///< The loudness, when the options ask for it.
    std::optional<ReplayGain> replay_gain;    ///< The track gain. No value for silence or without loudness.
    std::optional<Waveform> waveform;         ///< The waveform data, when the options ask for it.
    std::optional<TempoEstimate> tempo;       ///< The tempo and grid. No value without rhythm or without tempo.
    std::optional<KeyEstimate> key;           ///< The key. No value without tonal audio or without key.
    std::optional<VocalActivity> vocals;      ///< The vocal activity, when the options ask for it.
    std::optional<TrackStructure> structure;  ///< The downbeat and the sections. Needs a tempo and the waveform.
    std::vector<SuggestedCue> cues;           ///< Suggested cue points. Needs the waveform.
    std::vector<SuggestedLoop> loops;         ///< Suggested loops. Needs the structure.

    /// Gives the length in seconds.
    [[nodiscard]] double duration_s() const noexcept {
        return sample_rate > 0.0 ? static_cast<double>(frames) / sample_rate : 0.0;
    }
};

/// Analyses a track that comes in blocks of interleaved audio.
class TrackAnalyzer {
public:
    /// Makes an analyser. It fails with invalid_argument for a sample rate or a channel count that
    /// the loudness meter does not accept.
    [[nodiscard]] static Result<TrackAnalyzer> create(double sample_rate, std::size_t channels,
                                                      const TrackAnalysisOptions& options = {});

    /// Reserves memory for audio of a known length.
    void reserve(std::uint64_t total_frames);

    /// Analyses a block of interleaved audio. A partial frame at the end is ignored.
    void add(std::span<const float> interleaved);

    /// Gives the result. The loudness meter keeps its measurement for album_replaygain().
    [[nodiscard]] TrackAnalysis finish();

    /// Gives the loudness meter, or null without loudness in the options.
    [[nodiscard]] const dsp::LoudnessMeter* loudness_meter() const noexcept;

private:
    /// Makes an analyser from its parts. Use create().
    TrackAnalyzer(double sample_rate, std::size_t channels, std::optional<dsp::LoudnessMeter> meter,
                  std::optional<WaveformBuilder> waveform, std::optional<TempoAnalyzer> tempo,
                  std::optional<KeyAnalyzer> key, std::optional<VocalAnalyzer> vocals,
                  const TrackAnalysisOptions& options);

    double sample_rate_;
    std::size_t channels_;
    std::uint64_t frames_{0};
    std::optional<dsp::LoudnessMeter> meter_;
    std::optional<WaveformBuilder> waveform_;
    std::optional<TempoAnalyzer> tempo_;
    std::optional<KeyAnalyzer> key_;
    std::optional<VocalAnalyzer> vocals_;
    bool suggestions_;
    StructureOptions structure_options_;
    CueOptions cue_options_;
    LoopOptions loop_options_;
};

/// Analyses audio that is in memory.
[[nodiscard]] Result<TrackAnalysis> analyze(const formats::PcmAudio& audio, const TrackAnalysisOptions& options = {});

/// Decodes and analyses an audio file. It needs dc_media (FFmpeg); without it, it fails with
/// unsupported.
[[nodiscard]] Result<TrackAnalysis> analyze_file(const std::filesystem::path& file,
                                                 const TrackAnalysisOptions& options = {});

/// The result of an album analysis.
struct AlbumAnalysis {
    std::vector<TrackAnalysis> tracks;     ///< The tracks, in the order of the files.
    std::optional<ReplayGain> album_gain;  ///< The album gain. No value when all tracks are silent.
};

/// Decodes and analyses the files of an album, and calculates the album gain. It needs dc_media
/// (FFmpeg). It stops at the first file that fails. The options must have loudness.
[[nodiscard]] Result<AlbumAnalysis> analyze_album(std::span<const std::filesystem::path> files,
                                                  const TrackAnalysisOptions& options = {});

}  // namespace dc::analysis
