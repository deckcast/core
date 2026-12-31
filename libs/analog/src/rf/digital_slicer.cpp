// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "digital_slicer.hpp"

#include <algorithm>
#include <cmath>
#include <span>

namespace dc::analog::detail {

namespace {

/// The bits of the digital track in a second: 7350 frames with 588 bits.
constexpr f64 kBitRate = 4.3218e6;
/// The disc has a high-pass filter with this time constant (Amendment 2 of both standards, clause 13.1).
constexpr f64 kHighPass = 75.0e-6;
/// The time constant of the filter that keeps the middle level at 0.
constexpr f64 kCentre = 400.0e-6;
/// The parts of an error that change the place and the speed of the bit clock.
constexpr f64 kPlaceGain = 0.05;
constexpr f64 kSpeedGain = 0.0006;
/// The largest change of the speed.
constexpr f64 kSpeedRange = 0.02;
/// The lengths of a run in EFM, in bits.
constexpr u32 kShortest = 3;
constexpr u32 kLongest = 11;
/// After this number of bits without a change, the clock continues alone.
constexpr f64 kLongestWait = 16.0;
/// The samples that stay before the next sample: the longest wait and the interpolation.
constexpr usize kKeep = 64;
/// The video samples for each sample of the digital track.
constexpr f64 kStep = static_cast<f64>(BlockShape::digital_step) / static_cast<f64>(BlockShape::video_step);

/// Interpolates between the second and the third of 4 samples with the cubic curve through all 4.
/// @param v  The samples.
/// @param t  The place after the second sample, 0 to 1.
/// @return  The value.
f32 cubic(std::span<const f32, 4> v, f32 t) {
    const f32 a = t + 1.0F;
    const f32 b = t - 1.0F;
    const f32 c = t - 2.0F;
    return (v[3] * a * t * b - v[0] * t * b * c) / 6.0F + (v[1] * a * b * c - v[2] * a * t * c) / 2.0F;
}

}  // namespace

/// Starts with the correct speed.
DigitalSlicer::DigitalSlicer(f64 video_rate) : usual_bit_(video_rate / kBitRate / kStep), bit_(usual_bit_) {
    const f64 rate = video_rate * static_cast<f64>(BlockShape::video_step) / static_cast<f64>(BlockShape::digital_step);
    restore_ = static_cast<f32>(1.0 / (kHighPass * rate));
    leak_ = static_cast<f32>(std::exp(-1.0 / (kCentre * rate)));
}

/// Adds the low frequencies that the high-pass filter of the disc removed, then finds the changes with a straight line
/// between two samples. The clock follows the changes, and the detector gets a sample for each bit between them.
void DigitalSlicer::push(const RfChunk& chunk) {
    if (signal_.empty()) {
        origin_ = static_cast<f64>(chunk.start) / static_cast<f64>(BlockShape::video_step);
        signal_.assign(kKeep, 0.0F);
        next_ = kKeep;
        edge_ = static_cast<f64>(kKeep);
        origin_ -= static_cast<f64>(kKeep) * kStep;
    }
    for (const f32 value : chunk.digital) {
        low_ = low_ * leak_ + value * restore_;
        signal_.push_back(value + low_);
    }
    // The interpolation of a bit before a change can use 2 samples after it.
    const usize end = signal_.size() - 2;
    for (; next_ < end; ++next_) {
        const f32 before = signal_[next_ - 1];
        const f32 now = signal_[next_];
        if ((now < 0.0F) != (before < 0.0F)) {
            add_change(static_cast<f64>(next_) - 1.0 + static_cast<f64>(before / (before - now)));
        } else if (static_cast<f64>(next_) - edge_ > kLongestWait * bit_) {
            add_bits(static_cast<f64>(kLongest));
        }
    }
    const usize old = next_ - kKeep;
    signal_.erase(signal_.begin(), signal_.begin() + static_cast<std::ptrdiff_t>(old));
    next_ = kKeep;
    edge_ -= static_cast<f64>(old);
    origin_ += static_cast<f64>(old) * kStep;
}

/// Finds the whole number of bits, then moves the clock a small part of the error.
void DigitalSlicer::add_change(f64 place) {
    const f64 exact = (place - edge_) / bit_;
    const f64 length = std::max(std::round(exact), 0.0);
    const f64 error = std::clamp(exact - length, -0.5, 0.5);
    squares_ += error * error;
    ++changes_;
    add_bits(length);
    edge_ += kPlaceGain * error * bit_;
    bit_ = std::clamp(bit_ * (1.0 + kSpeedGain * error), usual_bit_ * (1.0 - kSpeedRange),
                      usual_bit_ * (1.0 + kSpeedRange));
}

/// Interpolates the signal in the middle of each bit with a cubic curve through 4 samples.
void DigitalSlicer::add_bits(f64 count) {
    for (f64 i = 0.5; i < count; i += 1.0) {
        const f64 place = edge_ + i * bit_;
        const auto first = static_cast<usize>(place);
        const auto part = static_cast<f32>(place - static_cast<f64>(first));
        if (detector_.push(cubic(std::span(signal_).subspan(first - 1).first<4>(), part))) {
            add_group(origin_ + (edge_ + (i + 0.5) * bit_) * kStep);
        }
    }
    edge_ += count * bit_;
}

/// Finds the ends of the runs in the bits of the detector.
void DigitalSlicer::add_group(f64 time) {
    for (usize i = BitDetector::kGroup; i-- > 0;) {
        const bool bit = ((detector_.bits() >> i) & 1U) != 0;
        if (bit != last_) {
            const auto age = static_cast<f64>(BitDetector::kDelay + i + 1);
            run_ = add_run(time - age * bit_ * kStep);
            last_ = bit;
        }
        ++run_;
    }
}

/// The detector does not know the longest run. A run of 12 bits is usually a part of the frame sync (11 and 11), with
/// its start or its end one bit away from the correct place.
u32 DigitalSlicer::add_run(f64 time) {
    u32 rest = 0;
    if (run_ == kLongest + 1) {
        if (!marks_.empty() && marks_.back().length == kLongest - 1) {
            ++marks_.back().length;
        } else {
            rest = 1;
        }
    }
    marks_.push_back({time, static_cast<u8>(std::clamp(run_, kShortest, kLongest))});
    return rest;
}

/// Moves the T-values from the queue.
u32 DigitalSlicer::take(f64 end, std::vector<u8>& out) {
    u32 count = 0;
    while (!marks_.empty() && marks_.front().time < end) {
        out.push_back(marks_.front().length);
        marks_.pop_front();
        ++count;
    }
    return count;
}

/// Gives the root of the mean squared error.
f64 DigitalSlicer::jitter() const noexcept {
    return changes_ == 0 ? 1.0 : std::sqrt(squares_ / static_cast<f64>(changes_));
}

}  // namespace dc::analog::detail
