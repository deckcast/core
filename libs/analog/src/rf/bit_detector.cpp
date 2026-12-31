// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "bit_detector.hpp"

#include <algorithm>
#include <cmath>

namespace dc::analog::detail {

namespace {

/// The number of bits in a pattern. The sample belongs to the bit in the middle.
constexpr u32 kPatternBits = 5;
/// The newest bit of a path comes 2 bits after the bit in the middle of the pattern.
constexpr usize kPathDelay = BitDetector::kDelay + kPatternBits / 2;
constexpr u32 kPatternMask = (1U << kPatternBits) - 1U;
/// The factors that follow the size of the signal and the usual samples.
constexpr f32 kFollowSize = 0.002F;
constexpr f32 kFollowLevel = 0.002F;
/// The largest error of one sample. It keeps one bad place from changing the path too much.
constexpr f32 kLargestError = 1.5F;

/// A pattern, its usual sample, and the pattern before it. A number from 12 is the better one of a pair in kPairs.
struct Pattern {
    u32 bits;
    f32 level;
    u8 before;
};

/// The oldest bit is the highest bit. The samples are the medians of three discs, made equal for the two directions.
constexpr std::array<Pattern, 12> kPatterns = {{
    {0b00000U, -1.05F, 12},
    {0b00001U, -1.33F, 12},
    {0b00011U, -0.85F, 13},
    {0b00111U, 0.85F, 2},
    {0b01110U, 1.72F, 3},
    {0b01111U, 1.42F, 3},
    {0b10000U, -1.42F, 8},
    {0b10001U, -1.72F, 8},
    {0b11000U, -0.85F, 9},
    {0b11100U, 0.85F, 14},
    {0b11110U, 1.33F, 15},
    {0b11111U, 1.05F, 15},
}};

/// The pairs of patterns that continue in the same way. Only one of the two paths stays.
constexpr std::array<std::array<u8, 2>, 4> kPairs = {{{0, 6}, {1, 7}, {4, 10}, {5, 11}}};

/// Checks that each pattern continues the patterns before it.
/// @return  true if the table is correct.
constexpr bool table_is_correct() {
    const auto continues = [](usize before, const Pattern& pattern) {
        return ((kPatterns[before].bits << 1U) & kPatternMask) == (pattern.bits & ~1U);
    };
    for (const Pattern& pattern : kPatterns) {
        if (pattern.before < kPatterns.size()) {
            if (!continues(pattern.before, pattern)) {
                return false;
            }
            continue;
        }
        const auto& pair = kPairs[pattern.before - kPatterns.size()];
        if (!continues(pair[0], pattern) || !continues(pair[1], pattern)) {
            return false;
        }
    }
    return true;
}
static_assert(table_is_correct());

/// Makes the table from the bits to the place of the pattern. Bits that are not possible give the first pattern.
/// @return  The table.
constexpr std::array<u8, kPatternMask + 1> make_places() {
    std::array<u8, kPatternMask + 1> places{};
    for (usize i = 0; i < kPatterns.size(); ++i) {
        places[kPatterns[i].bits] = static_cast<u8>(i);
    }
    return places;
}
constexpr std::array<u8, kPatternMask + 1> kPlaces = make_places();

}  // namespace

/// Copies the usual samples from the table.
BitDetector::BitDetector() {
    static_assert(kStates == kPatterns.size());
    static_assert(kPathDelay + kGroup + kPatternBits <= 65);
    static_assert(kPathDelay + kGroup <= kRing);
    std::ranges::transform(kPatterns, levels_.begin(), &Pattern::level);
}

/// Extends the best path to each pattern by one bit.
bool BitDetector::push(f32 sample) noexcept {
    size_ += kFollowSize * (std::abs(sample) - size_);
    const f32 value = size_ > 0.0F ? sample / size_ : 0.0F;
    samples_[(place_ + count_) % kRing] = value;

    // The better path of each pair comes after the paths of the patterns.
    for (usize i = 0; i < kPairs.size(); ++i) {
        const auto [a, b] = kPairs[i];
        const bool second = costs_[b] < costs_[a];
        costs_[kStates + i] = second ? costs_[b] : costs_[a];
        paths_[kStates + i] = second ? paths_[b] : paths_[a];
    }
    std::array<f32, kStates> costs;
    std::array<u64, kStates> paths;
    for (usize i = 0; i < kStates; ++i) {
        costs[i] = costs_[kPatterns[i].before];
        paths[i] = paths_[kPatterns[i].before] << 1U | (kPatterns[i].bits & 1U);
    }
    for (usize i = 0; i < kStates; ++i) {
        const f32 error = value - levels_[i];
        const f32 square = error * error;
        costs_[i] = costs[i] + (square < kLargestError * kLargestError ? square : kLargestError * kLargestError);
        paths_[i] = paths[i];
    }
    if (++count_ < kGroup) {
        return false;
    }
    complete_group();
    return true;
}

/// Reads the oldest bits of the best path. Then these patterns correct their usual samples.
void BitDetector::complete_group() noexcept {
    const auto first = costs_.begin();
    const auto best = std::min_element(first, first + static_cast<std::ptrdiff_t>(kStates));
    const u64 path = paths_[static_cast<usize>(best - first)];
    const f32 least = *best;
    for (usize i = 0; i < kStates; ++i) {
        costs_[i] -= least;
    }
    bits_ = static_cast<u32>(path >> kPathDelay) & ((1U << kGroup) - 1U);
    place_ = (place_ + kGroup) % kRing;
    count_ = 0;
    // The pattern of a sample ends with the bit that came into the path at the same time.
    for (usize i = 0; i < kGroup; ++i) {
        f32& level = levels_[kPlaces[(path >> (kPathDelay + i)) & kPatternMask]];
        const f32 value = samples_[(place_ + 2 * kRing - 1 - kPathDelay - i) % kRing];
        level += kFollowLevel * std::clamp(value - level, -kLargestError, kLargestError);
    }
}

}  // namespace dc::analog::detail
