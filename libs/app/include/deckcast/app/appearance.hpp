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

/// The choice of a user between dark and light.
enum class ModeChoice {
    system,  ///< The mode of the system, also when the user changes it while the program runs.
    dark,    ///< Always dark.
    light,   ///< Always light.
};

/// Gives the choice for a fixed mode.
[[nodiscard]] constexpr ModeChoice choice_of(ui::Mode mode) noexcept {
    return mode == ui::Mode::dark ? ModeChoice::dark : ModeChoice::light;
}

/// The look of a program. The frame saves it in the settings folder of the program.
struct Appearance {
    ModeChoice mode{ModeChoice::system};        ///< Dark, light, or the mode of the system.
    ui::Product accent{ui::Product::deckcast};  ///< The product whose color the program uses as its accent.
    u32 size_percent{100};                      ///< The size of all text and controls. 100 is the normal size.

    /// Compares all choices.
    friend bool operator==(const Appearance&, const Appearance&) noexcept = default;
};

}  // namespace dc::app
