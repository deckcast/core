// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The interface between the rundown and the part that selects the adverts of a break.

#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/rotation.hpp>

#include <optional>

namespace dc::broadcast {

/// Selects the adverts for the breaks of a rundown. See RundownMaker::set_spots().
class SpotPicker {
public:
    SpotPicker(const SpotPicker&) = delete;
    SpotPicker& operator=(const SpotPicker&) = delete;
    /// Frees the picker.
    virtual ~SpotPicker() = default;

    /// Gives the next advert of a break, and counts it as planned.
    /// @param at_ms    The start of the advert, UTC.
    /// @param free_ms  The time that is left in the break. The advert must not be longer.
    /// @return The library item, or nothing when no advert is due.
    [[nodiscard]] virtual std::optional<MediaId> pick(s64 at_ms, s64 free_ms) = 0;

protected:
    /// Only a derived class can make one.
    SpotPicker() = default;
};

}  // namespace dc::broadcast
