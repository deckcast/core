// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal: cuts interleaved audio into overlapping mono frames for spectral analysis.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

namespace dc::analysis::detail {

/// Mixes interleaved audio to mono and gives frames of a fixed length that start each "hop" samples.
class MonoFramer {
public:
    /// Makes a framer for a channel count, a frame length and a hop length.
    MonoFramer(usize channels, usize frame, usize hop)
        : channels_(std::max<usize>(channels, 1)), frame_(frame), hop_(std::max<usize>(hop, 1)) {}

    /// Adds interleaved audio and calls on_frame(std::span<const float>) for each complete frame.
    template <typename Fn>
    void add(std::span<const f32> interleaved, Fn&& on_frame) {
        const usize frames = interleaved.size() / channels_;
        const f32 scale = 1.0F / static_cast<f32>(channels_);
        for (usize f = 0; f < frames; ++f) {
            f32 sum = 0.0F;
            for (usize c = 0; c < channels_; ++c) {
                sum += interleaved[f * channels_ + c];
            }
            buffer_.push_back(sum * scale);
        }
        while (buffer_.size() - start_ >= frame_) {
            on_frame(std::span<const f32>(buffer_).subspan(start_, frame_));
            start_ += hop_;
        }
        // Remove the used samples when they are most of the buffer, so the buffer stays small.
        if (start_ > 0 && start_ >= buffer_.size() / 2) {
            const usize used = std::min(start_, buffer_.size());
            buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<ssize>(used));
            start_ -= used;
        }
    }

private:
    usize channels_;
    usize frame_;
    usize hop_;
    std::vector<f32> buffer_;
    usize start_{0};
};

}  // namespace dc::analysis::detail
