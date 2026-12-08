// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Small drawing helpers that several widgets share.

#include <deckcast/ui/font.hpp>
#include <deckcast/ui/geometry.hpp>

namespace dc::ui::detail {

/// Gives the baseline that centers a line of text on the height of a rectangle.
inline float baseline_in(const Rect& r, const TextRun& run) noexcept {
    return r.y + (r.height - run.height()) / 2 + run.ascent;
}

}  // namespace dc::ui::detail
