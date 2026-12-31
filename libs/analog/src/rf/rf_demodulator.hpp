// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The first stage of the decode of a LaserDisc: it changes the radio signal to the video signal, the two sound signals
/// and the signal of the digital track. The stage works on blocks that do not depend on each other, so many threads can
/// do it at the same time.
///
/// Each block goes to the frequency domain one time. All the filters are multiplications there, and each output has its
/// own inverse transform of the smallest size that holds its band.

#include <deckcast/analog/capture.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/fft.hpp>

#include <array>
#include <complex>
#include <memory>
#include <span>
#include <vector>

namespace dc::analog::detail {

/// The numbers of the LaserDisc standard of one television system, in hertz and seconds.
struct DiscStandard {
    VideoSystem system{VideoSystem::ntsc};
    f64 line_rate{0.0};               ///< The lines in a second.
    f64 blanking{0.0};                ///< The frequency of the blanking level.
    f64 white{0.0};                   ///< The frequency of white.
    f64 sync{0.0};                    ///< The level of the synchronisation pulses, when blanking is 0 and white is 1.
    f64 emphasis_1{0.0};              ///< The time constant of the zero of the video pre-emphasis.
    f64 emphasis_2{0.0};              ///< The time constant of the pole of the video pre-emphasis.
    std::array<f64, 4> radio_band{};  ///< The band of the video carrier: stop, pass, pass, stop.
    f64 video_pass{0.0};              ///< The end of the pass band of the video.
    f64 video_stop{0.0};              ///< The start of the stop band of the video.
    std::array<f64, 2> sound{};       ///< The carriers of the sound channels.
    /// The delay that the video has on the disc, in nanoseconds, at each frequency in MHz.
    std::array<std::array<f64, 2>, 7> delay{};
};

/// Gives the standard for NTSC (IEC 60857) or PAL (IEC 60856).
[[nodiscard]] const DiscStandard& disc_standard(VideoSystem system) noexcept;

/// The sizes of a block. The sample rates of the outputs are parts of the rate of the capture.
struct BlockShape {
    static constexpr usize input = 8192;             ///< The samples of a block.
    static constexpr usize guard = 512;              ///< The samples at each end that the filters make useless.
    static constexpr usize net = input - 2 * guard;  ///< The useful samples of a block.
    static constexpr usize video_step = 2;           ///< The samples of the capture for one sample of the video.
    static constexpr usize sync_step = 8;            ///< The same for the synchronisation signal.
    static constexpr usize sound_step = 32;          ///< The same for the sound.
    static constexpr usize digital_step = 4;         ///< The same for the digital track.
};

/// The filters for one system, one sample rate and one amount of detail. Many threads can read them.
struct RfFilters {
    /// Makes the filters.
    /// @param standard  The numbers of the system.
    /// @param rate      The samples of the capture in a second.
    /// @param detail    The boost of the fine detail: the gain at the frequency of the colour subcarrier is
    ///                  1 + detail. It corrects the loss of the optics, which is larger near the centre of a disc.
    RfFilters(const DiscStandard& standard, f64 rate, f64 detail);

    f64 rate{0.0};
    std::vector<f32> radio;                  ///< The gain of the video carrier at each bin.
    std::vector<std::complex<f32>> video;    ///< The de-emphasis and the low-pass of the video.
    std::vector<f32> sync;                   ///< The low-pass of the synchronisation signal, with the scale.
    std::array<usize, 2> sound_bin{};        ///< The bin at the middle of each sound band.
    std::vector<f32> sound;                  ///< The gain of the bins around sound_bin.
    std::array<f32, 2> sound_offset{};       ///< The difference of the carrier from sound_bin, as a level.
    std::vector<std::complex<f32>> digital;  ///< The equaliser of the digital track.
    std::complex<f32> turn;                  ///< Moves the blanking frequency to 0.
    f32 video_scale{0.0F};                   ///< Changes the angle between two samples to a level.
    f32 sound_scale{0.0F};                   ///< The same for the sound: 1 is a deviation of 100 kHz.
};

/// A part of the video where the carrier was too weak, in samples of RfChunk::video.
struct WeakSpan {
    u64 start{0};
    u64 end{0};
};

/// The result for a number of blocks. The first sample of each signal is at the time start of the capture.
struct RfChunk {
    u64 start{0};                           ///< The first sample of the capture.
    std::vector<f32> video;                 ///< The video: blanking is 0 and white is 1.
    std::vector<f32> sync;                  ///< The video without detail, for the synchronisation pulses.
    std::array<std::vector<f32>, 2> sound;  ///< The sound before the de-emphasis: 1 is a deviation of 100 kHz.
    std::vector<f32> digital;               ///< The signal of the digital track.
    std::vector<WeakSpan> weak;             ///< The weak parts of the carrier.
};

/// Changes blocks of a capture. Each thread has its own object.
class RfDemodulator {
public:
    /// Makes the transforms.
    [[nodiscard]] static Result<std::unique_ptr<RfDemodulator>> create();

    /// Changes a group of blocks.
    /// @param samples  The samples of the capture: guard samples, then blocks × net samples, then guard samples.
    /// @param start    The place in the capture of the first sample after the guard.
    /// @param filters  The filters.
    /// @param out      Gets the signals. Its memory is used again.
    void run(std::span<const f32> samples, u64 start, const RfFilters& filters, RfChunk& out);

private:
    /// Keeps the transforms.
    RfDemodulator(dsp::RealFft radio, dsp::ComplexInverseFft carrier, dsp::RealFft video, dsp::RealFft sync,
                  dsp::ComplexInverseFft sound, dsp::RealFft digital);

    /// Makes the video and the synchronisation signal of the block in bins_.
    void run_video(const RfFilters& filters, usize block, RfChunk& out);
    /// Makes the sound signals of the block in bins_.
    void run_sound(const RfFilters& filters, usize block, RfChunk& out);
    /// Makes the signal of the digital track of the block in bins_.
    void run_digital(const RfFilters& filters, usize block, RfChunk& out);
    /// Finds the weak parts of the carrier.
    void find_weak(RfChunk& out);

    dsp::RealFft radio_fft_;
    dsp::ComplexInverseFft carrier_fft_;
    dsp::RealFft video_fft_;
    dsp::RealFft sync_fft_;
    dsp::ComplexInverseFft sound_fft_;
    dsp::RealFft digital_fft_;
    std::vector<std::complex<f32>> bins_;
    std::vector<std::complex<f32>> video_bins_;
    std::vector<std::complex<f32>> part_bins_;
    std::vector<f32> signal_;
    std::vector<f32> power_;   // The power of the carrier for each video sample, with some samples at each end.
    std::vector<u8> unusual_;  // The groups of video samples that can have a weak part.
};

}  // namespace dc::analog::detail
