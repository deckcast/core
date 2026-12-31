// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The inner loops of the decoder. kernels.inl has the code. The build compiles it one time for each CpuLevel, and
/// kernels() gives the best version for the processor. All versions give the same results.

#include <deckcast/base/cpu.hpp>
#include <deckcast/base/types.hpp>

namespace dc::analog::detail {

/// The points of the filter of Kernels::interpolate.
inline constexpr usize kInterpolationTaps = 12;
/// The places between two samples that the table of this filter has.
inline constexpr usize kInterpolationPlaces = 1024;
/// The samples of one result of Kernels::find_unusual.
inline constexpr usize kUnusualGroup = 32;

/// The functions of one version. A complex number is two floats: the real part, then the imaginary part. The input and
/// the output of a function must not overlap.
struct Kernels {
    /// Measures the angle between each complex sample and the sample before it. The first result is 0.
    /// @param in     count complex samples.
    /// @param turn   A complex number of size 1 that turns each result, to move the middle frequency to 0.
    /// @param scale  The factor for the angle in radians.
    /// @param out    Gets count values.
    /// @param count  The number of samples.
    void (*phase_steps)(const f32* in, const f32* turn, f32 scale, f32* out, usize count) noexcept;

    /// Calculates the squared size of complex samples.
    /// @param in     count complex samples.
    /// @param out    Gets count values.
    /// @param count  The number of samples.
    void (*power)(const f32* in, f32* out, usize count) noexcept;

    /// Multiplies complex numbers.
    /// @param a      count complex numbers.
    /// @param b      count complex numbers.
    /// @param out    Gets count complex numbers.
    /// @param count  The number of complex numbers.
    void (*multiply)(const f32* a, const f32* b, f32* out, usize count) noexcept;

    /// Multiplies complex numbers with real numbers.
    /// @param a      count complex numbers.
    /// @param b      count real numbers.
    /// @param out    Gets count complex numbers.
    /// @param count  The number of complex numbers.
    void (*scale)(const f32* a, const f32* b, f32* out, usize count) noexcept;

    /// Finds the groups of kUnusualGroup samples that have a level out of a range, or a weak part of the carrier. A
    /// carrier is weak at a sample if the sum of the power from 4 samples before to 4 samples after is too small.
    /// @param power   The power of the carrier, with 4 more values before the first group and after the last group.
    /// @param level   The level of the video.
    /// @param limits  The smallest sum of the power, the smallest level and the largest level.
    /// @param groups  The number of groups.
    /// @param out     Gets 1 for each group that has such a sample, and 0 for the others.
    void (*find_unusual)(const f32* power, const f32* level, const f32* limits, usize groups, u8* out) noexcept;

    /// Reads a signal at places with an equal distance.
    /// @param signal  The signal.
    /// @param table   kInterpolationPlaces + 1 filters with kInterpolationTaps factors.
    /// @param start   The first place. The filter uses the sample at the place and the 11 samples after it.
    /// @param step    The distance of the places.
    /// @param limit   The largest place. The smallest is 0.
    /// @param out     Gets count values.
    /// @param count   The number of places.
    void (*interpolate)(const f32* signal, const f32* table, f64 start, f64 step, f64 limit, f32* out,
                        usize count) noexcept;
};

/// Gives the version for a level. A level that the build does not have gives the version before it.
/// @param level  The level.
[[nodiscard]] const Kernels& kernels(CpuLevel level = cpu_level()) noexcept;

/// The versions. A version that the build does not have is not declared here.
extern const Kernels kKernelsBase;
#if defined(DC_ANALOG_X86_KERNELS)
extern const Kernels kKernelsAvx2;
extern const Kernels kKernelsAvx512;
#endif

}  // namespace dc::analog::detail
