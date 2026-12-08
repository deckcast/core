// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal: cuts interleaved audio into overlapping mono frames for spectral analysis.

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

namespace dc::analysis::detail {

/// Mixes interleaved audio to mono and gives frames of a fixed length that start each "hop" samples.
class MonoFramer {
public:
    /// Makes a framer for a channel count, a frame length and a hop length.
    MonoFramer(std::size_t channels, std::size_t frame, std::size_t hop)
        : channels_(std::max<std::size_t>(channels, 1)), frame_(frame), hop_(std::max<std::size_t>(hop, 1)) {}

    /// Adds interleaved audio and calls on_frame(std::span<const float>) for each complete frame.
    template <typename Fn>
    void add(std::span<const float> interleaved, Fn&& on_frame) {
        const std::size_t frames = interleaved.size() / channels_;
        const float scale = 1.0F / static_cast<float>(channels_);
        for (std::size_t f = 0; f < frames; ++f) {
            float sum = 0.0F;
            for (std::size_t c = 0; c < channels_; ++c) {
                sum += interleaved[f * channels_ + c];
            }
            buffer_.push_back(sum * scale);
        }
        while (buffer_.size() - start_ >= frame_) {
            on_frame(std::span<const float>(buffer_).subspan(start_, frame_));
            start_ += hop_;
        }
        // Remove the used samples when they are most of the buffer, so the buffer stays small.
        if (start_ > 0 && start_ >= buffer_.size() / 2) {
            const std::size_t used = std::min(start_, buffer_.size());
            buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(used));
            start_ -= used;
        }
    }

private:
    std::size_t channels_;
    std::size_t frame_;
    std::size_t hop_;
    std::vector<float> buffer_;
    std::size_t start_{0};
};

}  // namespace dc::analysis::detail
