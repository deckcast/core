// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <random>
#include <vector>

#include "rf/bit_detector.hpp"
#include "rf/kernels.hpp"

namespace dc::analog::detail {
namespace {

/// Gives random numbers.
/// @param count  The number.
/// @param range  The largest size.
std::vector<f32> random_values(usize count, f32 range) {
    std::mt19937 random(11);
    std::uniform_real_distribution<f32> one(-range, range);
    std::vector<f32> out(count);
    for (f32& value : out) {
        value = one(random);
    }
    return out;
}

/// The results of all kernels for the same input.
struct KernelResults {
    std::vector<f32> phase, power, product, scaled, row;
    std::vector<u8> unusual;
    bool operator==(const KernelResults&) const = default;
};

/// Runs all kernels of a version. The sizes are not a multiple of the size of a vector register.
KernelResults run_kernels(const Kernels& k) {
    constexpr usize kCount = 1027;
    const std::vector<f32> a = random_values(2 * kCount + 64, 1.0F);
    const std::vector<f32> b = random_values(3 * kCount, 2.0F);
    const std::vector<f32> table = random_values((kInterpolationPlaces + 1) * kInterpolationTaps, 0.3F);
    KernelResults out;
    out.phase.resize(kCount);
    const std::array<f32, 2> turn{0.6F, 0.8F};
    k.phase_steps(a.data(), turn.data(), 1.5F, out.phase.data(), kCount);
    out.power.resize(kCount);
    k.power(a.data(), out.power.data(), kCount);
    out.product.resize(2 * kCount);
    k.multiply(a.data(), b.data(), out.product.data(), kCount);
    out.scaled.resize(2 * kCount);
    k.scale(a.data(), b.data(), out.scaled.data(), kCount);
    out.unusual.resize(kCount / kUnusualGroup);
    const std::array<f32, 3> limits{2.0F, -1.98F, 1.98F};
    k.find_unusual(out.power.data(), b.data(), limits.data(), out.unusual.size() - 1, out.unusual.data());
    out.row.resize(910);
    k.interpolate(a.data(), table.data(), -3.0, 1.37, 1000.0, out.row.data(), out.row.size());
    return out;
}

/// Tests that each version that the processor has gives exactly the same numbers.
TEST(KernelsTest, AllVersionsAreEqual) {
    const KernelResults base = run_kernels(kernels(CpuLevel::base));
    for (const CpuLevel level : {CpuLevel::avx2, CpuLevel::avx512}) {
        if (level <= cpu_level()) {
            EXPECT_TRUE(run_kernels(kernels(level)) == base) << static_cast<int>(level);
        }
    }
}

/// Tests the angle in all directions.
TEST(KernelsTest, MeasuresAngles) {
    constexpr usize kCount = 721;
    std::vector<f32> in(2 * kCount);
    std::vector<f64> expected(kCount);
    f64 angle = 0.0;
    for (usize i = 0; i < kCount; ++i) {
        expected[i] = (static_cast<f64>(i) - 360.0) / 361.0 * std::numbers::pi;
        angle += expected[i];
        in[2 * i] = static_cast<f32>(3.0 * std::cos(angle));
        in[2 * i + 1] = static_cast<f32>(3.0 * std::sin(angle));
    }
    std::vector<f32> out(kCount);
    const std::array<f32, 2> no_turn{1.0F, 0.0F};
    kernels().phase_steps(in.data(), no_turn.data(), 1.0F, out.data(), kCount);
    EXPECT_EQ(out[0], 0.0F);
    for (usize i = 1; i < kCount; ++i) {
        EXPECT_NEAR(out[i], expected[i], 5.0e-6) << i;
    }
}

/// Tests that only the groups with a weak part or a wrong level are marked.
TEST(KernelsTest, FindsUnusualGroups) {
    std::vector<f32> power(4 * kUnusualGroup + 8, 1.0F);
    std::vector<f32> level(4 * kUnusualGroup, 0.5F);
    const std::array<f32, 3> limits{4.5F, -1.0F, 1.0F};
    std::fill_n(power.begin() + kUnusualGroup + 10, 6, 0.0F);
    level[3 * kUnusualGroup - 1] = 1.5F;
    std::array<u8, 4> out{};
    kernels().find_unusual(power.data(), level.data(), limits.data(), out.size(), out.data());
    EXPECT_EQ(out, (std::array<u8, 4>{0, 1, 1, 0}));
}

/// Tests that the detector finds bits that the optics mixed and that have noise. A simple comparison with 0 has many
/// errors with the same signal.
TEST(BitDetectorTest, FindsMixedBits) {
    std::mt19937 random(4);
    std::normal_distribution<f32> noise(0.0F, 0.2F);
    std::vector<f32> bits;
    f32 level = 1.0F;
    while (bits.size() < 40000) {
        bits.insert(bits.end(), 3 + random() % 9, level);
        level = -level;
    }
    BitDetector detector;
    std::vector<bool> found;
    usize simple_errors = 0;
    for (usize i = 2; i + 2 < bits.size(); ++i) {
        const f32 sample = 0.40F * bits[i] + 0.27F * (bits[i - 1] + bits[i + 1]) + 0.03F * (bits[i - 2] + bits[i + 2]);
        const f32 value = 7.0F * (sample + noise(random));
        simple_errors += (value > 0.0F) != (bits[i] > 0.0F) ? 1U : 0U;
        if (detector.push(value)) {
            for (usize k = BitDetector::kGroup; k-- > 0;) {
                found.push_back(((detector.bits() >> k) & 1U) != 0);
            }
        }
    }
    // The first group has results that are older than the first sample.
    usize errors = 0;
    for (usize i = 4000; i < found.size(); ++i) {
        errors += found[i] != (bits[2 + i - BitDetector::kDelay] > 0.0F) ? 1U : 0U;
    }
    EXPECT_GT(simple_errors, 100U);
    EXPECT_LT(errors, simple_errors / 5);
}

}  // namespace
}  // namespace dc::analog::detail
