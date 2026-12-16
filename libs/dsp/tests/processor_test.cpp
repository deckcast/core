// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/dsp/gain.hpp>
#include <deckcast/dsp/processor.hpp>

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace dc::dsp {
namespace {

/// A processor that adds a value to each sample and counts its calls.
struct AddValue {
    f32 value{0.0F};  ///< The value that process() adds.
    usize calls{0};   ///< The count of process() calls.
    usize resets{0};  ///< The count of reset() calls.

    /// Clears the call count.
    void reset() noexcept { ++resets; }

    /// Adds the value to each sample.
    void process(std::span<f32> samples, usize /*channels*/) noexcept {
        ++calls;
        for (f32& sample : samples) {
            sample += value;
        }
    }
};

static_assert(InPlaceProcessor<AddValue>);
static_assert(!InPlaceProcessor<GainRamp>, "GainRamp::reset() takes a gain");

/// A chain runs each processor once, in order.
TEST(Processor, ChainRunsEachProcessor) {
    AddValue first{1.0F};
    AddValue second{2.0F};
    std::vector<f32> samples(8, 0.0F);
    process_chain(samples, 2, first, second);
    for (f32 sample : samples) {
        EXPECT_FLOAT_EQ(sample, 3.0F);
    }
    EXPECT_EQ(first.calls, 1U);
    EXPECT_EQ(second.calls, 1U);
}

/// process_each() and reset_each() reach each processor of a range.
TEST(Processor, EachReachesAllProcessors) {
    std::array<AddValue, 3> processors{AddValue{1.0F}, AddValue{1.0F}, AddValue{1.0F}};
    std::vector<f32> samples(4, 0.0F);
    process_each(processors, samples, 2);
    reset_each(processors);
    EXPECT_FLOAT_EQ(samples[0], 3.0F);
    for (const auto& processor : processors) {
        EXPECT_EQ(processor.calls, 1U);
        EXPECT_EQ(processor.resets, 1U);
    }
}

/// for_each_block() cuts the samples into whole frames, with a short last block.
TEST(Processor, CutsBlocks) {
    std::vector<f32> samples(10 * 2, 0.0F);
    std::vector<usize> sizes;
    for_each_block(samples, 2, 4, [&](std::span<f32> block) { sizes.push_back(block.size()); });
    EXPECT_EQ(sizes, (std::vector<usize>{8, 8, 4}));

    sizes.clear();
    for_each_block(samples, 2, 0, [&](std::span<f32> block) { sizes.push_back(block.size()); });
    EXPECT_EQ(sizes, (std::vector<usize>{20}));
}

/// Block processing of a biquad gives the same output as one call over all the samples.
TEST(Processor, BlocksMatchOneCall) {
    const auto coeffs = make_biquad(BiquadType::lowpass, 48000.0, 1000.0, 0.707, 0.0);
    Biquad whole;
    Biquad blocks;
    whole.set(coeffs);
    blocks.set(coeffs);
    std::vector<f32> a(1000 * 2);
    for (usize i = 0; i < a.size(); ++i) {
        a[i] = (i % 7 == 0) ? 0.5F : -0.25F;
    }
    auto b = a;
    whole.process(a, 2);
    for_each_block(b, 2, 64, [&](std::span<f32> block) { process_chain(block, 2, blocks); });
    for (usize i = 0; i < a.size(); ++i) {
        EXPECT_FLOAT_EQ(a[i], b[i]) << i;
    }
}

}  // namespace
}  // namespace dc::dsp
