// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// DSD to PCM and PCM to DSD conversion, and DoP (DSD over PCM). DSD bytes have the first sample in bit 7, as
/// dc::formats::DsdAudio keeps them. See docs/specs/dsd.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <span>
#include <vector>

namespace dc::dsp {

/// Converts DSD to float PCM in two FIR stages: a low-pass at 100 kHz with decimation to 8 times
/// the base rate (352.8 or 384 kHz), then a low-pass for the output rate with decimation. Output
/// sample n is at input time n: the converter has no delay, so track cuts are exact. The gain is
/// +6 dB, so SACD 0 dB (50 % modulation) is PCM full scale. Not for the audio thread: make()
/// allocates.
class DsdToPcm {
public:
    /// Makes a converter. dsd_rate is a multiple of 2822400 (44.1 kHz family) or 3072000 (48 kHz
    /// family), up to DSD1024. out_rate is 1, 2, 4 or 8 times 44100 or 48000 in the same family.
    [[nodiscard]] static Result<DsdToPcm> make(u32 dsd_rate, u32 out_rate, usize channels);

    /// Converts bytes of each channel and appends interleaved samples to out. All channels must have
    /// the same number of bytes.
    void process(std::span<const std::span<const u8>> channels, std::vector<f32>& out);

    /// Pushes DSD silence through the filters and appends the last samples, so that out has
    /// ceil(input samples / ratio()) frames since the last reset.
    void finish(std::vector<f32>& out);

    /// Clears the filters and the counters.
    void reset();

    /// Gives the number of DSD samples for each output sample.
    [[nodiscard]] u32 ratio() const noexcept { return d1_ * r2_; }

    /// Gives the number of channels.
    [[nodiscard]] usize channels() const noexcept { return state_.size(); }

private:
    /// The filter state of one channel.
    struct Channel {
        std::vector<u8> bytes;  ///< The last DSD bytes, twice, so that a window is contiguous.
        usize byte_pos{0};      ///< The next write place in bytes.
        std::vector<f32> mid;   ///< The last stage-1 samples, twice.
        usize mid_pos{0};       ///< The next write place in mid.
    };

    /// Keeps the filter tables.
    DsdToPcm() = default;

    /// Adds one byte of each channel, runs stage 1 when a stage-1 sample is ready, and runs stage 2 for each output
    /// instant.
    void push_byte(std::span<const u8> bytes, std::vector<f32>& out);

    u32 m_{1};                // DSD bytes for each stage-1 sample.
    u32 d1_{8};               // DSD samples for each stage-1 sample.
    u32 r2_{8};               // Stage-1 samples for each output sample.
    usize groups_{0};         // Bytes in the stage-1 window.
    std::vector<f32> table_;  // groups_ × 256 sums of 8 taps.
    std::vector<f32> taps2_;  // The stage-2 taps.
    u64 delay_{0};            // The stage-1 index of output 0.
    std::vector<Channel> state_;
    u32 byte_phase_{0};       // Bytes since the last stage-1 sample.
    u64 mid_count_{0};        // Stage-1 samples since the reset.
    u64 bytes_in_{0};         // Bytes of each channel since the reset.
    u64 frames_out_{0};       // Output frames since the reset.
    std::vector<f32> frame_;  // One output frame.
};

/// The settings of a PcmToDsd converter.
struct PcmToDsdOptions {
    u32 order{7};             ///< The order of the modulator: 5 or 7. Order 7 has less noise below 20 kHz.
    f64 max_noise_gain{1.4};  ///< The largest gain of the noise transfer function, 1.2 to 2.0. Lower is more stable.
};

/// Converts float PCM to DSD with a one-bit sigma-delta modulator. The PCM goes up to 8 times the base rate (352.8 or
/// 384 kHz) through a linear-phase FIR low-pass, then up to the DSD rate by linear interpolation, then through the
/// modulator. DSD sample n is at input time n: the converter has no delay. The gain is -6 dB, so PCM full scale is
/// SACD 0 dB (50 % modulation), and DsdToPcm gives the PCM back. Input above full scale is clipped at +1.5 dB (59 %
/// modulation), where the modulator is still stable. SACD allows peaks up to 70 % modulation. Not for the audio thread:
/// make() allocates.
///
/// The noise transfer function (NTF) has its zeros spread over 0 to 20 kHz at the places that give the least noise
/// (the roots of the Legendre polynomial) and Butterworth poles, which keep its largest gain at max_noise_gain.
class PcmToDsd {
public:
    /// The largest modulator order.
    static constexpr u32 kMaxOrder = 7;

    /// Makes a converter. pcm_rate is 1, 2, 4 or 8 times 44100 or 48000. dsd_rate is DSD64 to DSD512 in the same
    /// family (2822400 × 1, 2, 4 or 8, or 3072000 × 1, 2, 4 or 8).
    [[nodiscard]] static Result<PcmToDsd> make(u32 pcm_rate, u32 dsd_rate, usize channels,
                                               PcmToDsdOptions options = {});

    /// Converts interleaved samples and appends the DSD bytes of each channel to out, which has one vector for each
    /// channel. The bytes come out late by the filter, so call finish() at the end.
    void process(std::span<const f32> interleaved, std::span<std::vector<u8>> out);

    /// Pushes silence through the filter and appends the last bytes, so that each channel has input frames ×
    /// ratio() / 8 bytes since the last reset.
    void finish(std::span<std::vector<u8>> out);

    /// Clears the filter, the modulator and the counters.
    void reset();

    /// Gives the number of DSD samples for each PCM sample.
    [[nodiscard]] u32 ratio() const noexcept { return l1_ * l2_; }

    /// Gives the number of times that the modulator was unstable and was reset. It is 0 for normal audio.
    [[nodiscard]] u64 modulator_resets() const noexcept { return resets_; }

    /// Gives the numerator of the noise transfer function: 1, b1, ... bN, for the powers of z^-1.
    [[nodiscard]] std::span<const f64> ntf_numerator() const noexcept { return {b_.data(), order_ + 1}; }

    /// Gives the denominator of the noise transfer function: 1, a1, ... aN, for the powers of z^-1.
    [[nodiscard]] std::span<const f64> ntf_denominator() const noexcept { return {a_.data(), order_ + 1}; }

private:
    /// The state of one channel.
    struct Channel {
        std::vector<f32> history;               ///< The last input samples, twice, so that a window is contiguous.
        usize pos{0};                           ///< The next write place in history.
        f64 last{0.0};                          ///< The last stage-1 sample, for the interpolation.
        std::array<f64, kMaxOrder> errors{};    ///< The last quantizer errors, newest first.
        std::array<f64, kMaxOrder> feedback{};  ///< The last values of the noise filter, newest first.
        u32 byte{0};                            ///< The bits of the byte being made.
        u32 bits{0};                            ///< The number of bits in byte.
    };

    /// Keeps the settings.
    PcmToDsd() = default;

    /// Adds one input frame, makes the stage-1 samples and the DSD samples that it completes.
    void push_frame(const f32* frame, std::span<std::vector<u8>> out);

    /// Runs the modulator of order N on count samples of a channel, from start by step, and appends the bytes.
    template <u32 N>
    void modulate(Channel& ch, f64 start, f64 step, u32 count, std::vector<u8>& out) noexcept;

    u32 l1_{1};                // Stage-1 samples for each input sample.
    u32 l2_{8};                // DSD samples for each stage-1 sample.
    usize taps_per_phase_{0};  // Taps of each stage-1 phase.
    std::vector<f32> phases_;  // The stage-1 taps, phase by phase, newest input first.
    u64 delay_{0};             // Stage-1 samples to drop at the start: the filter delay.
    u32 order_{7};
    std::array<f64, kMaxOrder + 1> b_{};  // NTF numerator.
    std::array<f64, kMaxOrder + 1> a_{};  // NTF denominator.
    std::array<f64, kMaxOrder> f_{};      // b - a, from z^-1: the filter of the past errors.
    std::vector<Channel> state_;
    u64 frames_in_{0};  // Input frames since the reset.
    u64 stage1_{0};     // Stage-1 samples made since the reset, with the dropped ones.
    u64 dsd_out_{0};    // DSD samples of each channel since the reset.
    u64 resets_{0};
};

/// Packs DSD into DoP 1.1 frames: each 24-bit sample has a marker byte (0x05, then 0xFA, in turns)
/// and 16 DSD bits, the older byte first. The samples are signed 24-bit values in s32. out must hold
/// (bytes / 2) × channels samples. marker_high tells which marker comes next, and is updated.
/// Gives the number of frames.
usize dop_pack(std::span<const std::span<const u8>> channels, std::span<s32> out, bool& marker_high) noexcept;

/// Unpacks DoP frames into DSD bytes of each channel. Gives ErrorCode::parse when a marker is wrong:
/// the stream is then not DoP.
[[nodiscard]] Result<void> dop_unpack(std::span<const s32> in, std::span<std::vector<u8>> channels);

}  // namespace dc::dsp
