// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An sRGB color with an alpha channel.

#include <algorithm>
#include <cstdint>

namespace dc::ui {

/// An sRGB color. The alpha channel is not premultiplied.
struct Color {
    std::uint8_t r{0};    ///< Red.
    std::uint8_t g{0};    ///< Green.
    std::uint8_t b{0};    ///< Blue.
    std::uint8_t a{255};  ///< Alpha. 0 is transparent and 255 is opaque.

    /// Makes an opaque color from a 0xRRGGBB value, as in the brand palette.
    static constexpr Color hex(std::uint32_t rgb) noexcept {
        return {static_cast<std::uint8_t>((rgb >> 16) & 0xFF), static_cast<std::uint8_t>((rgb >> 8) & 0xFF),
                static_cast<std::uint8_t>(rgb & 0xFF), 255};
    }

    /// Gives the same color with a new alpha. The value is from 0 to 1.
    [[nodiscard]] constexpr Color with_alpha(float alpha) const noexcept {
        const float clamped = std::clamp(alpha, 0.0f, 1.0f);
        return {r, g, b, static_cast<std::uint8_t>(clamped * 255.0f + 0.5f)};
    }

    /// Gives the color between a and b. t = 0 gives a and t = 1 gives b.
    static constexpr Color mix(Color a, Color b, float t) noexcept {
        const float k = std::clamp(t, 0.0f, 1.0f);
        auto lerp = [k](std::uint8_t x, std::uint8_t y) {
            return static_cast<std::uint8_t>(static_cast<float>(x) +
                                             (static_cast<float>(y) - static_cast<float>(x)) * k + 0.5f);
        };
        return {lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), lerp(a.a, b.a)};
    }

    /// Compares two colors.
    friend constexpr bool operator==(Color x, Color y) noexcept = default;
};

}  // namespace dc::ui
