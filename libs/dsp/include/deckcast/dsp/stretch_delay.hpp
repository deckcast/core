// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A delay whose length changes without a change of the pitch: the broadcast delay of a live program. While the delay
/// becomes longer or shorter, it repeats or removes short parts of the sound where the wave is the same.

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/processor.hpp>

#include <atomic>
#include <span>
#include <vector>

namespace dc::dsp {

/// Delays interleaved audio in place. process() and reset() are for the audio thread, and they are real-time safe. The
/// control thread sets the length. dc::broadcast::DelayControl gives the length for a station.
///
/// The length follows the target in steps of 2.5 to 20 ms, so it can be up to 20 ms from the target while the target
/// moves, and up to 2.5 ms after that. A target of 0 gives exactly no delay.
class StretchDelay {
public:
    /// Makes a delay of 0. The constructor allocates the memory for the full delay.
    /// @param sample_rate  The frames in one second.
    /// @param channels     The channel count, 1 or more.
    /// @param max_frames   The longest delay.
    StretchDelay(f64 sample_rate, usize channels, usize max_frames);

    /// Sets the length that the delay must reach. The delay changes by one frame at most for each three frames of
    /// audio, so that the sound stays natural. A target that is more than 0.25 s shorter makes one jump. Control
    /// thread.
    void set_target(usize frames) noexcept;

    /// Removes the newest audio, which did not go out yet, and makes the target shorter by the same length. One write
    /// has the two values, so the audio thread never sees only one of them. Control thread.
    void dump(usize frames) noexcept;

    /// Gives the present length in frames. Any thread.
    [[nodiscard]] usize depth() const noexcept { return depth_.load(std::memory_order_relaxed); }

    /// Gives the longest delay in frames.
    [[nodiscard]] usize max_frames() const noexcept { return max_frames_; }

    /// Removes all the audio. The target stays.
    void reset() noexcept;

    /// Delays the audio. Audio with a different channel count does not change.
    void process(std::span<f32> interleaved, usize channels) noexcept;

private:
    /// Reads the length and the dumps that the control thread wrote.
    void take_orders() noexcept;

    /// Removes audio from the end of the buffer.
    void drop_newest(usize frames) noexcept;

    /// Delays at most block_frames_ frames.
    void process_block(std::span<f32> block) noexcept;

    /// Starts a jump to a different place when the length is wrong.
    void correct_length(usize block_frames) noexcept;

    /// Finds the jump of min_jump_ to longest frames where the sound before the two places is the most similar.
    /// @param longest  The longest jump.
    /// @param back     True for a jump to older audio, which makes the delay longer.
    [[nodiscard]] usize find_jump(usize longest, bool back) noexcept;

    /// Starts a crossfade from the present place to a different one.
    void jump_to(u64 place) noexcept;

    /// Gives the first sample of a frame in the buffer.
    [[nodiscard]] usize at(u64 frame) const noexcept { return static_cast<usize>(frame % capacity_) * channels_; }

    usize channels_;
    usize max_frames_;
    usize min_jump_;      ///< 2.5 ms.
    usize max_jump_;      ///< 20 ms.
    usize window_;        ///< The length that find_jump() compares: 10 ms.
    usize fade_frames_;   ///< The length of a crossfade: 10 ms.
    usize still_frames_;  ///< The target is complete when it does not move for this time.
    usize block_frames_;
    usize capacity_;            ///< The frames in the buffer: the delay, and the history for find_jump().
    std::vector<f32> buffer_;   ///< A ring of frames.
    std::vector<f32> compare_;  ///< The mono sound for find_jump().

    // The places count all the frames from the start, so that they never go back at the end of the ring.
    u64 write_{0};        ///< The place of the next input frame.
    u64 read_{0};         ///< The place of the next output frame.
    u64 fade_from_{0};    ///< The place of the old sound in a crossfade.
    usize fade_left_{0};  ///< The frames that are left in the crossfade.
    usize rest_{0};       ///< The frames until the next jump is possible.
    usize fade_in_{0};    ///< The input frames that are left in the fade after a dump.
    u64 oldest_{0};       ///< The first frame that the buffer still has.
    usize target_{0};
    usize still_{0};  ///< The time since the target moved.
    u32 dumped_{0};   ///< The sum of the dumps that are complete.

    std::atomic<u64> orders_{0};  ///< The sum of the dumps (high 32 bits) and the target (low 32 bits).
    std::atomic<usize> depth_{0};
};

static_assert(InPlaceProcessor<StretchDelay>, "StretchDelay must be an in-place processor");

}  // namespace dc::dsp
