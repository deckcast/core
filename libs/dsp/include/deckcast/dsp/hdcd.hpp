// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The HDCD decoder: it finds the HDCD control codes in the low bit of 16-bit CD audio, and applies the peak
/// extension and the gain that they select. The output is 32-bit, 6 dB below the input level when no code is active.
///
/// The decoder is written from a clean-room description of the format, not from the code of other decoders (see
/// docs/modules/dsp.md). Its output is the same, bit for bit, as the output of the FFmpeg hdcd filter on the test
/// vectors of that description. Processing is real-time safe.

#include <deckcast/base/types.hpp>

#include <array>
#include <span>

namespace dc::dsp {

/// The settings of an HdcdDecoder.
struct HdcdOptions {
    u32 code_detect_ms{2000};       ///< The time that a control code stays active without a new code, 100 to 60000 ms.
    bool process_stereo{true};      ///< True: in stereo, the gain changes only when both channels select the same gain.
    bool force_peak_extend{false};  ///< True: apply peak extension to all samples. For tests and for bad discs.
};

/// The counters of one channel of an HdcdDecoder.
struct HdcdChannelStats {
    u32 packets_a{0};             ///< Valid format A codes.
    u32 packets_b{0};             ///< Valid format B codes.
    u32 syncs{0};                 ///< Sync words found, valid or not.
    u32 peak_extend{0};           ///< Valid codes with peak extension.
    u32 transient_filter{0};      ///< Valid codes with the transient filter bit.
    u32 almost_a{0};              ///< Format A codes with a reserved bit set (rejected).
    u32 check_failed{0};          ///< Format B codes with a wrong check byte (rejected).
    s32 expirations{-1};          ///< The number of times the code timer ran out, or -1 when no valid code was found.
    std::array<u32, 16> gains{};  ///< Valid codes for each gain index (0 to -7.5 dB in 0.5 dB steps).
};

/// How peak extension was used.
enum class HdcdPeakExtend : u8 {
    never,         ///< No valid code had peak extension.
    permanent,     ///< All valid codes of each channel had peak extension.
    intermittent,  ///< Some valid codes had peak extension.
};

/// The summary of what an HdcdDecoder found.
struct HdcdReport {
    bool detected{false};  ///< True when all channels had an active code at the same time.
    bool format_a{false};  ///< True when a valid format A code was found.
    bool format_b{false};  ///< True when a valid format B code was found. A and B together is likely an error.
    u32 packets{0};        ///< The valid codes of all channels.
    HdcdPeakExtend peak_extend{HdcdPeakExtend::never};  ///< The use of peak extension.
    f32 max_gain_db{0.0F};         ///< The largest attenuation that a valid code selected, 0 to -7.5 dB.
    bool transient_filter{false};  ///< True when a valid code had the transient filter bit. It has no effect.
    u32 errors{0};                 ///< The rejected codes of all channels.
};

/// Decodes HDCD audio. Feed the 16-bit samples of a track in order. The decoder keeps the state between calls, so
/// the blocks can have any size.
class HdcdDecoder {
public:
    /// The largest number of channels.
    static constexpr u32 kMaxChannels = 2;

    /// Makes a decoder for 1 or 2 channels at a sample rate.
    HdcdDecoder(u32 sample_rate, u32 channels, HdcdOptions options = {}) noexcept;

    /// Clears the state and the counters, for a new track.
    void reset() noexcept;

    /// Decodes interleaved 16-bit samples to interleaved 32-bit samples. The spans must have the same size, a
    /// multiple of the channel count.
    void process(std::span<const s16> input, std::span<s32> output) noexcept;

    /// Gives the counters of a channel.
    [[nodiscard]] const HdcdChannelStats& stats(u32 channel) const noexcept { return channels_[channel].stats; }

    /// Gives the summary of all channels.
    [[nodiscard]] HdcdReport report() const noexcept;

    /// Gives the gain coefficient for an attenuation in 1/256 dB (0 to 1920), as a fraction scaled by 2^23.
    [[nodiscard]] static u32 gain_coefficient(u32 attenuation) noexcept;

    /// Gives the peak-extended 32-bit level of a 16-bit magnitude from 22913 to 32768.
    [[nodiscard]] static u32 peak_extend_level(u32 magnitude) noexcept;

private:
    /// The state of one channel.
    struct Channel {
        u32 history{0};        ///< The last raw low bits, the newest in bit 0.
        u32 window{0};         ///< The last 32 descrambled bits, the newest in bit 0.
        u32 bits{0};           ///< The bits taken in since the reset, up to 32.
        u32 payload_left{0};   ///< The payload bits still to read, or 0 while the decoder looks for a sync word.
        bool format_b{false};  ///< The format of the payload being read.
        u8 control{0};       ///< The active control: gain index in bits 0-3, peak extension in bit 4, filter in bit 5.
        u32 timer{0};        ///< The samples until the control expires, or 0 when no code is active.
        u32 attenuation{0};  ///< The present attenuation in 1/256 dB.
        HdcdChannelStats stats;  ///< The counters.
    };

    /// Takes in the low bit of one sample of a channel and updates its control.
    void take_bit(Channel& ch, s32 sample) const noexcept;

    /// Applies peak extension and the gain to one sample.
    [[nodiscard]] static s32 decode_sample(Channel& ch, s32 sample, u32 target, bool peak_extend) noexcept;

    std::array<Channel, kMaxChannels> channels_{};
    u32 channel_count_;
    u32 timeout_;
    HdcdOptions options_;
    u32 shared_target_{0};
    bool detected_{false};
};

}  // namespace dc::dsp
