// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The choices of a user for the look of a program.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/theme.hpp>

namespace dc::app {

/// The smallest and the largest size of the content, in percent.
inline constexpr u32 kMinSizePercent = 50;
inline constexpr u32 kMaxSizePercent = 300;

/// The look of a program. The frame saves it in the settings folder of the program.
struct Appearance {
    ui::Mode mode{ui::Mode::dark};              ///< Dark or light.
    ui::Product accent{ui::Product::deckcast};  ///< The product whose color the program uses as its accent.
    u32 size_percent{100};                      ///< The size of all text and controls. 100 is the normal size.

    /// Compares all choices.
    friend bool operator==(const Appearance&, const Appearance&) noexcept = default;
};

}  // namespace dc::app
