// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The mastering chain for tracks and albums in memory: a high-pass filter, EQ (minimum or linear phase), a three-band
/// compressor, a gain to a loudness target, a look-ahead limiter and dither. It runs offline (not on
/// the audio thread): it allocates and processes the audio more than once.

#include <deckcast/base/result.hpp>
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/dsp/dynamics.hpp>
#include <deckcast/formats/pcm.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace dc::mastering {

/// One EQ filter.
struct EqBand {
    dsp::BiquadType type{dsp::BiquadType::peaking};  ///< The filter type.
    double freq_hz{1000.0};                          ///< The centre or corner frequency.
    double q{0.707};                                 ///< The quality factor.
    double gain_db{0.0};                             ///< The gain, for peaking and shelf filters.
};

/// How the chain applies the EQ filters.
enum class EqPhase {
    minimum,  ///< The biquad filters themselves: no delay, but the phase changes near each band.
    linear,   ///< One linear-phase FIR filter with the same magnitude response: no phase change, and no
              ///< delay in the output, but pre-ringing before sharp transients at strong, narrow bands.
};

/// The settings of the chain. The steps run in the order of the fields.
struct MasteringSettings {
    std::optional<double> high_pass_hz{30.0};  ///< A 2nd-order high-pass against rumble, or none.
    std::vector<EqBand> eq;                    ///< The EQ filters, in order.
    EqPhase eq_phase{EqPhase::minimum};        ///< How the chain applies the EQ filters.
    std::size_t linear_phase_taps{0};  ///< The length of the linear-phase EQ filter; 0 chooses from the lowest band.
    std::optional<dsp::MultibandSettings> multiband;  ///< The three-band compressor, or none.
    std::optional<double> target_lufs{-14.0};  ///< The integrated loudness of the output, or none for no gain change.
    double gain_db{0.0};                       ///< A fixed gain, used when target_lufs is none.
    dsp::LimiterSettings limiter{};            ///< The limiter. Its input_gain_db is not used: the chain sets it.
    std::optional<double> true_peak_ceiling_db{
        -1.0};  ///< The highest true peak in dBTP: the chain lowers the limiter ceiling to keep it. None to skip.
    std::optional<int> dither_bits{16};  ///< Dither to this bit depth (16 for CD), or none to keep float.
    dsp::NoiseShaping noise_shaping{dsp::NoiseShaping::lipshitz};  ///< The noise shaping of the dither.
    double tolerance_lu{0.1};                                      ///< The accepted difference from target_lufs.
    int max_passes{6};  ///< The most limiter passes to reach target_lufs and the true peak ceiling.
};

/// The measurements of a mastering run.
struct MasteringReport {
    double input_lufs{0.0};           ///< The integrated loudness of the input.
    double input_true_peak_db{0.0};   ///< The true peak of the input, in dBTP.
    double gain_db{0.0};              ///< The gain before the limiter.
    double output_lufs{0.0};          ///< The integrated loudness of the output.
    double output_true_peak_db{0.0};  ///< The true peak of the output, in dBTP.
    double peak_reduction_db{0.0};    ///< How much the limiter lowered the loudest sample peak, in dB.
    int passes{0};                    ///< The limiter passes that the gain search used.
    double limiter_ceiling_db{0.0};   ///< The sample peak ceiling that the limiter used in the last pass.
    bool target_reached{true};        ///< False when the passes could not reach target_lufs or the true peak ceiling.
};

/// Receives the progress, 0 to 1. Return false to cancel; the call then fails with conflict.
using MasteringProgress = std::function<bool(double)>;

/// Masters one track. The output has the sample rate, the channel count and the length of the input.
/// It fails with invalid_argument for audio without channels or with more than 8 channels, and for a
/// sample rate below 8 kHz. For a CD, give 44.1 kHz audio (resample it when you decode it).
[[nodiscard]] Result<formats::PcmAudio> master_track(const formats::PcmAudio& input, const MasteringSettings& settings,
                                                     MasteringReport* report = nullptr,
                                                     const MasteringProgress& progress = {});

/// Masters the tracks of an album with one gain for all tracks, so that the loudness differences
/// between the tracks stay. The album loudness is measured over all tracks. All tracks must have the
/// same sample rate and channel count. The report is for the whole album.
[[nodiscard]] Result<std::vector<formats::PcmAudio>> master_album(std::span<const formats::PcmAudio> tracks,
                                                                  const MasteringSettings& settings,
                                                                  MasteringReport* report = nullptr,
                                                                  const MasteringProgress& progress = {});

}  // namespace dc::mastering
