// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The shared shape of the in-place audio processors, as a C++20 concept, and helpers that run processors over
/// audio. The concept has no virtual functions, so the calls on the audio thread stay direct and can be inlined.
/// All helpers are real-time safe when the processors are.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <concepts>
#include <ranges>
#include <span>

namespace dc::dsp {

/// A processor that changes interleaved samples in place. It has reset(), which clears its state, and
/// process(samples, channels). Biquad, ThreeBandEq, Compressor, MultibandCompressor and Dither satisfy it.
template <typename P>
concept InPlaceProcessor = requires(P& processor, std::span<f32> samples, usize channels) {
    { processor.reset() } noexcept;
    { processor.process(samples, channels) } noexcept;
};

/// A range of in-place processors, for example a std::array or a std::vector of Biquad filters.
template <typename Range>
concept InPlaceProcessorRange = std::ranges::range<Range> && InPlaceProcessor<std::ranges::range_value_t<Range>>;

/// Runs each processor over the block, in order.
template <InPlaceProcessor... Processors>
void process_chain(std::span<f32> block, usize channels, Processors&... processors) noexcept {
    (processors.process(block, channels), ...);
}

/// Runs each processor of a range over the block, in order.
template <InPlaceProcessorRange Range>
void process_each(Range& processors, std::span<f32> block, usize channels) noexcept {
    for (auto& processor : processors) {
        processor.process(block, channels);
    }
}

/// Clears the state of each processor of a range.
template <InPlaceProcessorRange Range>
void reset_each(Range& processors) noexcept {
    for (auto& processor : processors) {
        processor.reset();
    }
}

/// Cuts interleaved samples into blocks of up to block_frames frames and calls the function with each block. The last
/// block can be shorter. A block_frames or channels of 0 calls the function once with all the samples.
template <std::invocable<std::span<f32>> Function>
void for_each_block(std::span<f32> samples, usize channels, usize block_frames, Function&& function) {
    const usize step = block_frames * channels;
    if (step == 0) {
        function(samples);
        return;
    }
    for (usize at = 0; at < samples.size(); at += step) {
        function(samples.subspan(at, std::min(step, samples.size() - at)));
    }
}

}  // namespace dc::dsp
