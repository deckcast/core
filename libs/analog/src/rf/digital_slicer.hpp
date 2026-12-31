// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Changes the signal of the digital track of a LaserDisc to the lengths between its changes (T-values), which
/// EfmDecoder decodes.

#include <deckcast/base/types.hpp>

#include <deque>
#include <vector>

#include "bit_detector.hpp"
#include "rf_demodulator.hpp"

namespace dc::analog::detail {

/// Finds the changes of the signal and follows the bit clock. One thread uses it, in the order of the capture.
class DigitalSlicer {
public:
    /// Makes a slicer.
    /// @param video_rate  The samples of the video in a second.
    explicit DigitalSlicer(f64 video_rate);

    /// Adds the signal of the next chunk.
    void push(const RfChunk& chunk);

    /// Adds the T-values before a time to a list, and gives their number.
    /// @param end  The time in video samples.
    /// @param out  Gets the T-values. The values that are there stay.
    u32 take(f64 end, std::vector<u8>& out);

    /// Gives the mean error of the places of the changes, in bits. A signal without a digital track has about 0.29.
    [[nodiscard]] f64 jitter() const noexcept;

private:
    /// Adds the bits before a change of the signal, and corrects the clock.
    void add_change(f64 place);
    /// Gives the next bits of the clock to the detector.
    void add_bits(f64 count);
    /// Adds a group of bits from the detector.
    /// @param time  The end of the newest sample of the detector, in video samples.
    void add_group(f64 time);
    /// Adds the bits of run_ to the list as one T-value.
    /// @param time  The end of the run, in video samples.
    /// @return  The number of these bits that are a part of the next run.
    u32 add_run(f64 time);

    /// A length with the time of its end.
    struct Mark {
        f64 time{0.0};
        u8 length{0};
    };

    // The places and the lengths are in samples of signal_.
    f64 usual_bit_;            // The length of a bit at the correct speed.
    f64 bit_;                  // The length of a bit now.
    f64 edge_{0.0};            // The place of the last change on the bit clock.
    f64 origin_{0.0};          // The time of the first sample of signal_, in video samples.
    std::vector<f32> signal_;  // The last samples, with the low frequencies.
    usize next_{0};            // The next sample to examine.
    f32 low_{0.0F};            // The low frequencies that the disc does not have.
    f32 restore_{0.0F};        // The factor for a sample in low_.
    f32 leak_{0.0F};           // The part of low_ that stays after each sample.
    BitDetector detector_;
    bool last_{false};  // The last bit of the detector.
    u32 run_{0};        // The number of equal bits.
    f64 squares_{0.0};  // The sum of the squared errors of the changes.
    u64 changes_{0};
    std::deque<Mark> marks_;
};

}  // namespace dc::analog::detail
