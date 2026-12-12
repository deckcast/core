// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An sRGB color with an alpha channel.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstdint>

namespace dc::ui {

/// An sRGB color. The alpha channel is not premultiplied.
struct Color {
    u8 r{0};    ///< Red.
    u8 g{0};    ///< Green.
    u8 b{0};    ///< Blue.
    u8 a{255};  ///< Alpha. 0 is transparent and 255 is opaque.

    /// Makes an opaque color from a 0xRRGGBB value, as in the brand palette.
    static constexpr Color hex(u32 rgb) noexcept {
        return {static_cast<u8>((rgb >> 16) & 0xFF), static_cast<u8>((rgb >> 8) & 0xFF), static_cast<u8>(rgb & 0xFF),
                255};
    }

    /// Gives the same color with a new alpha. The value is from 0 to 1.
    [[nodiscard]] constexpr Color with_alpha(f32 alpha) const noexcept {
        const f32 clamped = std::clamp(alpha, 0.0f, 1.0f);
        return {r, g, b, static_cast<u8>(clamped * 255.0f + 0.5f)};
    }

    /// Gives the color between a and b. t = 0 gives a and t = 1 gives b.
    static constexpr Color mix(Color a, Color b, f32 t) noexcept {
        const f32 k = std::clamp(t, 0.0f, 1.0f);
        auto lerp = [k](u8 x, u8 y) {
            return static_cast<u8>(static_cast<f32>(x) + (static_cast<f32>(y) - static_cast<f32>(x)) * k + 0.5f);
        };
        return {lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), lerp(a.a, b.a)};
    }

    /// Compares two colors.
    friend constexpr bool operator==(Color x, Color y) noexcept = default;
};

}  // namespace dc::ui
