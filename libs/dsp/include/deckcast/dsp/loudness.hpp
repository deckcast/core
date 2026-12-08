// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Loudness meter to EBU R128 and ITU-R BS.1770-4, with loudness range (EBU Tech 3342) and true peak.
/// It uses libebur128 (MIT).

#include <deckcast/base/result.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace dc::dsp {

/// The loudness of silence: negative infinity. The meter gives it when no block is above the
/// absolute gate (-70 LUFS).
inline constexpr double silence_lufs = -std::numeric_limits<double>::infinity();

/// The role of one input channel in the loudness sum (ITU-R BS.1770-4, table 3).
enum class LoudnessChannel {
    unused,          ///< The channel is not measured, for example an LFE channel.
    left,            ///< Front left. Weight 1.0.
    right,           ///< Front right. Weight 1.0.
    center,          ///< Front centre. Weight 1.0.
    left_surround,   ///< Left surround. Weight 1.41 (+1.5 dB).
    right_surround,  ///< Right surround. Weight 1.41 (+1.5 dB).
    dual_mono,       ///< A mono channel that plays on two speakers. It counts twice (+3 dB).
};

/// The settings of a LoudnessMeter.
struct LoudnessOptions {
    /// Measures the true peak (4 times oversampling below 96 kHz). It costs approximately half of
    /// the processing time. The sample peak is always measured.
    bool true_peak{true};

    /// The role of each channel. When it is empty, the meter uses this layout: 1 channel is
    /// left (or dual_mono when dual_mono is true), 2 channels are left and right, 3 to 5 channels
    /// are L, R, C, Ls and Rs, and 6 channels are L, R, C, LFE (unused), Ls and Rs, the WAV and
    /// FFmpeg order. More channels than 6 are unused.
    std::vector<LoudnessChannel> layout;

    /// With the default layout, measures a 1-channel input as dual mono. Use this when the mono
    /// audio plays on two speakers, for example for ReplayGain.
    bool dual_mono{false};

    /// Publishes readings for reading() each 100 ms of audio. Each publish calculates the
    /// momentary and short-term loudness again from 3 s of audio, which costs more than the
    /// measurement itself. Set it to false for file analysis.
    bool publish_readings{true};
};

/// The values that a LoudnessMeter publishes for other threads.
struct LoudnessReading {
    double momentary_lufs{silence_lufs};   ///< Loudness of the last 400 ms.
    double short_term_lufs{silence_lufs};  ///< Loudness of the last 3 s.
    double integrated_lufs{silence_lufs};  ///< Gated loudness of all audio since the start or the last reset.
    double true_peak{0.0};                 ///< Largest true peak of all channels, linear (1.0 is 0 dBTP).
};

/// Measures loudness. Use it as a live meter on the audio thread, or to analyse a file.
///
/// The meter keeps a histogram of block loudness, not a list of blocks. Thus its memory does not
/// grow with the length of the audio, and process() does not allocate memory.
///
/// Threads: one thread calls process() and the measurement functions. Other threads (for example
/// the UI) call only reading(), which reads atomic values.
class LoudnessMeter {
public:
    /// Makes a meter. It fails with invalid_argument when the sample rate, the channel count or
    /// the layout is not valid. Not real-time safe: it allocates memory.
    [[nodiscard]] static Result<LoudnessMeter> create(double sample_rate, std::size_t channels,
                                                      const LoudnessOptions& options = {});

    /// Releases the meter.
    ~LoudnessMeter();

    /// Moves a meter. The meter that was moved from can only be destroyed or assigned.
    LoudnessMeter(LoudnessMeter&& other) noexcept;

    /// Moves a meter into this one.
    LoudnessMeter& operator=(LoudnessMeter&& other) noexcept;

    LoudnessMeter(const LoudnessMeter&) = delete;
    LoudnessMeter& operator=(const LoudnessMeter&) = delete;

    /// Measures interleaved audio. A partial frame at the end is ignored. Real-time safe.
    void process(std::span<const float> interleaved) noexcept;

    /// Gives the loudness of the last 400 ms, in LUFS.
    [[nodiscard]] double momentary_lufs() const noexcept;

    /// Gives the loudness of the last 3 s, in LUFS.
    [[nodiscard]] double short_term_lufs() const noexcept;

    /// Gives the gated (integrated) loudness of all audio, in LUFS. silence_lufs for silence.
    [[nodiscard]] double integrated_lufs() const noexcept;

    /// Gives the loudness range (EBU Tech 3342), in LU. 0 for audio shorter than 3 s.
    [[nodiscard]] double loudness_range_lu() const noexcept;

    /// Gives the largest sample peak of all channels, linear (1.0 is 0 dBFS).
    [[nodiscard]] double sample_peak() const noexcept;

    /// Gives the largest true peak of all channels, linear. Without true peak in the options, it
    /// gives the sample peak.
    [[nodiscard]] double true_peak() const noexcept;

    /// Gives the values that process() published last. Any thread. process() publishes new
    /// values after each 100 ms of audio (10 times each second, as EBU Tech 3341 specifies).
    /// Without publish_readings in the options, it gives the values of a new meter.
    [[nodiscard]] LoudnessReading reading() const noexcept;

    /// Gives the frame count that process() measured.
    [[nodiscard]] std::uint64_t frames() const noexcept;

    /// Gives the sample rate.
    [[nodiscard]] double sample_rate() const noexcept;

    /// Gives the channel count.
    [[nodiscard]] std::size_t channels() const noexcept;

    /// Tells if the meter measures the true peak.
    [[nodiscard]] bool measures_true_peak() const noexcept;

    /// Starts the measurement again. Not real-time safe: it allocates memory. It fails only when
    /// no memory is available.
    [[nodiscard]] Result<void> reset();

    /// Gives the gated loudness of several meters together, for example the tracks of an album
    /// (album gain). Each meter must use the same options. Null pointers are not permitted.
    [[nodiscard]] static Result<double> integrated_lufs(std::span<const LoudnessMeter* const> meters);

private:
    struct State;

    /// Makes a meter from its state. Use create().
    explicit LoudnessMeter(std::unique_ptr<State> state) noexcept;

    std::unique_ptr<State> s_;
};

}  // namespace dc::dsp
