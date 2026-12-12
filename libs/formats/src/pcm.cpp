// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/pcm.hpp>

#include <deckcast/base/types.hpp>

#include <cmath>

namespace dc::formats {

/// Gives the number of bytes of one sample in the format.
usize bytes_per_sample(SampleFormat format) noexcept {
    switch (format) {
        case SampleFormat::uint8:
        case SampleFormat::int8: return 1;
        case SampleFormat::int16: return 2;
        case SampleFormat::int24: return 3;
        case SampleFormat::int32:
        case SampleFormat::float32: return 4;
        case SampleFormat::float64: return 8;
    }
    return 0;
}

/// Converts one integer sample to float.
f32 int_to_float(s32 value, unsigned bits) noexcept {
    const f64 full_scale = std::ldexp(1.0, static_cast<int>(bits) - 1);
    return static_cast<f32>(static_cast<f64>(value) / full_scale);
}

/// Converts one float sample to an integer with the given bit depth.
s32 float_to_int(f32 value, unsigned bits) noexcept {
    const f64 full_scale = std::ldexp(1.0, static_cast<int>(bits) - 1);
    f64 scaled = std::nearbyint(static_cast<f64>(value) * full_scale);
    if (std::isnan(scaled)) {
        scaled = 0.0;
    }
    if (scaled > full_scale - 1.0) {
        scaled = full_scale - 1.0;
    } else if (scaled < -full_scale) {
        scaled = -full_scale;
    }
    return static_cast<s32>(scaled);
}

}  // namespace dc::formats
