// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The code of the kernels. Each kernels_*.cpp includes this file and is compiled for one CpuLevel.
///
/// Do not call functions of other headers here, also not std::min or std::span. The linker keeps only one copy of such
/// an inline function, and this copy can have instructions that the processor does not have. For the same reason, all
/// the functions are in an unnamed namespace.

#include "kernels.hpp"

namespace dc::analog::detail {

namespace {

/// Gives the angle of a complex number with a largest error of about 2e-6 radian. It has no branches, so the compiler
/// can do many angles at the same time.
/// @param y  The imaginary part.
/// @param x  The real part.
inline f32 fast_angle(f32 y, f32 x) noexcept {
    constexpr f32 kPi = 3.14159265358979F;
    const f32 ax = x < 0.0F ? -x : x;
    const f32 ay = y < 0.0F ? -y : y;
    const f32 small = ax < ay ? ax : ay;
    const f32 large = (ax < ay ? ay : ax) + 1.0e-30F;
    const f32 t = small / large;
    const f32 s = t * t;
    // A polynomial for the arc tangent from 0 to 1 (Abramowitz and Stegun, 4.4.49).
    f32 p = 0.0028662257F;
    p = p * s - 0.0161657367F;
    p = p * s + 0.0429096138F;
    p = p * s - 0.0752896400F;
    p = p * s + 0.1065626393F;
    p = p * s - 0.1420889944F;
    p = p * s + 0.1999355085F;
    p = p * s - 0.3333314528F;
    p = p * s * t + t;
    p = ax < ay ? kPi / 2.0F - p : p;
    p = x < 0.0F ? kPi - p : p;
    return y < 0.0F ? -p : p;
}

/// See Kernels::phase_steps.
void phase_steps(const f32* in, const f32* turn, f32 scale, f32* out, usize count) noexcept {
    const f32 turn_re = turn[0];
    const f32 turn_im = turn[1];
    out[0] = 0.0F;
    for (usize i = 1; i < count; ++i) {
        const f32 a = in[2 * i];
        const f32 b = in[2 * i + 1];
        const f32 c = in[2 * i - 2];
        const f32 d = in[2 * i - 1];
        const f32 re = a * c + b * d;
        const f32 im = b * c - a * d;
        out[i] = scale * fast_angle(im * turn_re + re * turn_im, re * turn_re - im * turn_im);
    }
}

/// See Kernels::power.
void power(const f32* in, f32* out, usize count) noexcept {
    for (usize i = 0; i < count; ++i) {
        out[i] = in[2 * i] * in[2 * i] + in[2 * i + 1] * in[2 * i + 1];
    }
}

/// See Kernels::multiply.
void multiply(const f32* a, const f32* b, f32* out, usize count) noexcept {
    for (usize i = 0; i < count; ++i) {
        const f32 re = a[2 * i];
        const f32 im = a[2 * i + 1];
        out[2 * i] = re * b[2 * i] - im * b[2 * i + 1];
        out[2 * i + 1] = re * b[2 * i + 1] + im * b[2 * i];
    }
}

/// See Kernels::scale.
void scale(const f32* a, const f32* b, f32* out, usize count) noexcept {
    for (usize i = 0; i < count; ++i) {
        out[2 * i] = a[2 * i] * b[i];
        out[2 * i + 1] = a[2 * i + 1] * b[i];
    }
}

/// See Kernels::find_unusual.
void find_unusual(const f32* power, const f32* level, const f32* limits, usize groups, u8* out) noexcept {
    const f32 least_power = limits[0];
    const f32 least = limits[1];
    const f32 most = limits[2];
    for (usize group = 0; group < groups; ++group) {
        const f32* p = power + group * kUnusualGroup;
        const f32* v = level + group * kUnusualGroup;
        u32 unusual = 0;
        for (usize i = 0; i < kUnusualGroup; ++i) {
            const f32 sum =
                (p[i] + p[i + 1] + p[i + 2]) + (p[i + 3] + p[i + 4] + p[i + 5]) + (p[i + 6] + p[i + 7] + p[i + 8]);
            unusual |= static_cast<u32>(!(sum >= least_power)) | static_cast<u32>(!(v[i] > least)) |
                       static_cast<u32>(!(v[i] < most));
        }
        out[group] = static_cast<u8>(unusual);
    }
}

/// See Kernels::interpolate. Three groups of 4 products let the compiler use one vector register for the sum.
void interpolate(const f32* signal, const f32* table, f64 start, f64 step, f64 limit, f32* out, usize count) noexcept {
    constexpr usize kLanes = 4;
    for (usize i = 0; i < count; ++i) {
        f64 place = start + step * static_cast<f64>(i);
        place = place < 0.0 ? 0.0 : place;
        place = place > limit ? limit : place;
        const auto whole = static_cast<usize>(static_cast<s64>(place));
        const f64 part = (place - static_cast<f64>(static_cast<s64>(whole))) * static_cast<f64>(kInterpolationPlaces);
        const f32* factors = table + static_cast<usize>(static_cast<s64>(part + 0.5)) * kInterpolationTaps;
        const f32* from = signal + whole;
        f32 sums[kLanes];
        for (usize k = 0; k < kLanes; ++k) {
            sums[k] = from[k] * factors[k] + from[k + 4] * factors[k + 4] + from[k + 8] * factors[k + 8];
        }
        out[i] = (sums[0] + sums[2]) + (sums[1] + sums[3]);
    }
}

/// The functions of this version.
constexpr Kernels kVersion{&phase_steps, &power, &multiply, &scale, &find_unusual, &interpolate};

}  // namespace

}  // namespace dc::analog::detail
