// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Moves audio from an input device to an output device. The two devices have different clocks, so one is always a
/// little faster. The buffer changes the speed by at most 0.3 % to stay at the same fill level.

#include <deckcast/audio/sink.hpp>
#include <deckcast/audio/source.hpp>
#include <deckcast/base/ring_buffer.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/gain.hpp>
#include <deckcast/dsp/processor.hpp>

#include <atomic>
#include <span>
#include <vector>

namespace dc::audio {

/// The settings of an InputBuffer.
struct InputBufferConfig {
    u32 sample_rate{48000};  ///< The rate of the input and of the output.
    usize first_channel{0};  ///< The first channel of the device to take.
    usize channels{1};       ///< The channels to take: 1 or 2.
    usize target_frames{
        1440};  ///< The frames to keep. This is the latency. Use 2 periods of the slower device or more.
};

/// A sink that keeps the audio, and a source that plays it. capture() is for the audio thread of the input, and
/// render() for the audio thread of the output. The two functions are real-time safe.
class InputBuffer final : public AudioSink, public AudioSource {
public:
    /// Makes an empty buffer. The constructor allocates the memory.
    explicit InputBuffer(const InputBufferConfig& config);

    /// Takes the channels of the settings from the audio of the device. A channel that the device does not have is
    /// silent.
    void capture(std::span<const f32> interleaved, usize channels) noexcept override;

    /// Gives the next audio. It is silent until the buffer has the target length. Mono audio goes to all the channels.
    /// Stereo audio goes to the first two channels, or to a mono output as the mean.
    void render(std::span<f32> interleaved, usize channels) noexcept override;

    /// Gives the number of times that the buffer was empty. Any thread.
    [[nodiscard]] u64 underruns() const noexcept { return underruns_.load(std::memory_order_relaxed); }

    /// Gives the number of times that the buffer was too full and lost audio. Any thread.
    [[nodiscard]] u64 overruns() const noexcept { return overruns_.load(std::memory_order_relaxed); }

    /// Gives the present speed: 1 is no change. Any thread.
    [[nodiscard]] f64 speed() const noexcept { return speed_.load(std::memory_order_relaxed); }

private:
    /// The most output frames in one step.
    static constexpr usize block_frames = 256;
    /// The frames that the interpolation needs from the last step.
    static constexpr usize history_frames = 3;

    /// Fills at most block_frames frames of the output.
    void render_block(std::span<f32> out, usize channels) noexcept;

    /// Waits for the target length when the buffer is empty, and removes audio when it is too full.
    /// @return True when the buffer can play.
    [[nodiscard]] bool prepare() noexcept;

    /// Sets the speed from the mean fill level.
    void set_speed(usize out_frames) noexcept;

    /// Fades the last frame to silence, so that a gap does not click.
    void render_gap(std::span<f32> out, usize channels) noexcept;

    /// Writes one frame to the output.
    static void put(const f32* frame, usize from, f32* out, usize to) noexcept;

    InputBufferConfig config_;
    RingBuffer<f32> ring_;
    std::vector<f32> picked_;  ///< The channels that capture() takes from the device.
    std::vector<f32> work_;    ///< The history and the new frames for the interpolation.
    f32 last_[2]{0.0F, 0.0F};  ///< The last frame, for a gap.
    f64 place_{0.0};           ///< The place between two input frames, from 0 to 1.
    f64 mean_fill_{0.0};
    dsp::GainRamp ramp_;
    bool playing_{false};
    std::atomic<f64> speed_{1.0};
    std::atomic<u64> underruns_{0};
    std::atomic<u64> overruns_{0};
};

}  // namespace dc::audio
