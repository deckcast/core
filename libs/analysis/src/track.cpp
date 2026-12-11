// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/track.hpp>

#include <deckcast/dsp/denormal.hpp>

#ifdef DC_ANALYSIS_HAS_MEDIA
#include <deckcast/media/decoder.hpp>
#endif

#include <algorithm>
#include <memory>
#include <utility>

namespace dc::analysis {

namespace {

/// The frame count of each block that analyze() and analyze_file() give to the analyser.
constexpr std::size_t block_frames = 4096;

#ifdef DC_ANALYSIS_HAS_MEDIA
/// Decodes a file into an analyser that is kept alive, for album analysis.
Result<std::unique_ptr<TrackAnalyzer>> analyze_into(const std::filesystem::path& file,
                                                    const TrackAnalysisOptions& options) {
    auto decoder = media::Decoder::open(file);
    if (!decoder) {
        return decoder.error();
    }
    media::Decoder& d = *decoder.value();
    auto analyzer = TrackAnalyzer::create(d.sample_rate(), d.channels(), options);
    if (!analyzer) {
        return analyzer.error();
    }
    auto result = std::make_unique<TrackAnalyzer>(std::move(analyzer).value());
    if (const auto duration = d.info().duration_s) {
        result->reserve(static_cast<std::uint64_t>(*duration * d.sample_rate()));
    }
    std::vector<float> block(block_frames * d.channels());
    for (;;) {
        auto frames = d.read(block);
        if (!frames) {
            return frames.error();
        }
        if (frames.value() == 0) {
            break;
        }
        result->add(std::span<const float>(block).first(frames.value() * d.channels()));
    }
    return result;
}
#endif

}  // namespace

/// Makes an analyser with a loudness meter and a waveform builder as the options ask.
Result<TrackAnalyzer> TrackAnalyzer::create(double sample_rate, std::size_t channels,
                                            const TrackAnalysisOptions& options) {
    std::optional<dsp::LoudnessMeter> meter;
    if (options.loudness) {
        dsp::LoudnessOptions lo;
        lo.true_peak = options.true_peak;
        lo.dual_mono = options.mono_as_dual_mono;
        lo.publish_readings = false;
        auto made = dsp::LoudnessMeter::create(sample_rate, channels, lo);
        if (!made) {
            return made.error();
        }
        meter.emplace(std::move(made).value());
    } else if (sample_rate <= 0.0 || channels == 0) {
        return fail(ErrorCode::invalid_argument, "The sample rate and the channel count must be more than 0.");
    }
    std::optional<WaveformBuilder> waveform;
    if (options.waveform) {
        waveform.emplace(sample_rate, channels, options.waveform_options);
    }
    std::optional<TempoAnalyzer> tempo;
    if (options.tempo) {
        tempo.emplace(sample_rate, channels, options.tempo_options);
    }
    std::optional<KeyAnalyzer> key;
    if (options.key) {
        key.emplace(sample_rate, channels, options.key_options);
    }
    std::optional<VocalAnalyzer> vocals;
    if (options.vocals) {
        vocals.emplace(sample_rate, channels, options.vocal_options);
    }
    return TrackAnalyzer(sample_rate, channels, std::move(meter), std::move(waveform), std::move(tempo), std::move(key),
                         std::move(vocals), options);
}

/// Makes an analyser from its parts.
TrackAnalyzer::TrackAnalyzer(double sample_rate, std::size_t channels, std::optional<dsp::LoudnessMeter> meter,
                             std::optional<WaveformBuilder> waveform, std::optional<TempoAnalyzer> tempo,
                             std::optional<KeyAnalyzer> key, std::optional<VocalAnalyzer> vocals,
                             const TrackAnalysisOptions& options)
    : sample_rate_(sample_rate),
      channels_(channels),
      meter_(std::move(meter)),
      waveform_(std::move(waveform)),
      tempo_(std::move(tempo)),
      key_(std::move(key)),
      vocals_(std::move(vocals)),
      suggestions_(options.suggestions),
      structure_options_(options.structure_options),
      cue_options_(options.cue_options),
      loop_options_(options.loop_options) {}

/// Reserves memory for audio of a known length.
void TrackAnalyzer::reserve(std::uint64_t total_frames) {
    if (waveform_) {
        waveform_->reserve(total_frames);
    }
}

/// Analyses a block of interleaved audio.
void TrackAnalyzer::add(std::span<const float> interleaved) {
    const dsp::DenormalGuard guard;
    const std::size_t frames = interleaved.size() / channels_;
    const auto whole = interleaved.first(frames * channels_);
    if (meter_) {
        meter_->process(whole);
    }
    if (waveform_) {
        waveform_->add(whole);
    }
    if (tempo_) {
        tempo_->add(whole);
    }
    if (key_) {
        key_->add(whole);
    }
    if (vocals_) {
        vocals_->add(whole);
    }
    frames_ += frames;
}

/// Gives the result of the analysis.
TrackAnalysis TrackAnalyzer::finish() {
    TrackAnalysis result;
    result.sample_rate = sample_rate_;
    result.channels = channels_;
    result.frames = frames_;
    if (meter_) {
        LoudnessSummary loudness;
        loudness.integrated_lufs = meter_->integrated_lufs();
        loudness.loudness_range_lu = meter_->loudness_range_lu();
        loudness.sample_peak = meter_->sample_peak();
        loudness.true_peak = meter_->true_peak();
        result.loudness = loudness;
        result.replay_gain = track_replaygain(*meter_);
    }
    if (waveform_) {
        result.waveform = waveform_->finish();
    }
    if (tempo_) {
        result.tempo = tempo_->finish();
    }
    if (key_) {
        result.key = key_->finish();
    }
    if (vocals_) {
        result.vocals = vocals_->finish();
    }
    if (suggestions_ && result.waveform) {
        if (result.tempo) {
            result.structure = analyze_structure(*result.waveform, result.tempo->grid, structure_options_);
        }
        const TrackStructure* structure = result.structure ? &*result.structure : nullptr;
        const VocalActivity* vocals = result.vocals ? &*result.vocals : nullptr;
        result.cues = suggest_cues(*result.waveform, structure, vocals, cue_options_);
        if (structure != nullptr) {
            result.loops = suggest_loops(*structure, vocals, loop_options_);
        }
    }
    return result;
}

/// Gives the loudness meter.
const dsp::LoudnessMeter* TrackAnalyzer::loudness_meter() const noexcept {
    return meter_ ? &*meter_ : nullptr;
}

/// Analyses audio that is in memory, in blocks.
Result<TrackAnalysis> analyze(const formats::PcmAudio& audio, const TrackAnalysisOptions& options) {
    auto analyzer = TrackAnalyzer::create(audio.sample_rate, audio.channels, options);
    if (!analyzer) {
        return analyzer.error();
    }
    TrackAnalyzer& a = analyzer.value();
    a.reserve(audio.frames());
    const std::span<const float> all(audio.samples);
    const std::size_t step = block_frames * audio.channels;
    for (std::size_t at = 0; at < all.size(); at += step) {
        a.add(all.subspan(at, std::min(step, all.size() - at)));
    }
    return a.finish();
}

/// Decodes and analyses an audio file.
Result<TrackAnalysis> analyze_file(const std::filesystem::path& file, const TrackAnalysisOptions& options) {
#ifdef DC_ANALYSIS_HAS_MEDIA
    auto analyzer = analyze_into(file, options);
    if (!analyzer) {
        return analyzer.error();
    }
    return analyzer.value()->finish();
#else
    static_cast<void>(file);
    static_cast<void>(options);
    return fail(ErrorCode::unsupported, "This build has no dc_media (FFmpeg) to decode files.");
#endif
}

/// Decodes and analyses the files of an album, and calculates the album gain.
Result<AlbumAnalysis> analyze_album(std::span<const std::filesystem::path> files, const TrackAnalysisOptions& options) {
#ifdef DC_ANALYSIS_HAS_MEDIA
    if (!options.loudness) {
        return fail(ErrorCode::invalid_argument, "Album analysis needs loudness in the options.");
    }
    std::vector<std::unique_ptr<TrackAnalyzer>> analyzers;
    AlbumAnalysis album;
    for (const auto& file : files) {
        auto analyzer = analyze_into(file, options);
        if (!analyzer) {
            return analyzer.error();
        }
        album.tracks.push_back(analyzer.value()->finish());
        analyzers.push_back(std::move(analyzer).value());
    }
    std::vector<const dsp::LoudnessMeter*> meters;
    meters.reserve(analyzers.size());
    for (const auto& a : analyzers) {
        meters.push_back(a->loudness_meter());
    }
    auto gain = album_replaygain(meters);
    if (!gain) {
        return gain.error();
    }
    album.album_gain = gain.value();
    return album;
#else
    static_cast<void>(files);
    static_cast<void>(options);
    return fail(ErrorCode::unsupported, "This build has no dc_media (FFmpeg) to decode files.");
#endif
}

}  // namespace dc::analysis
