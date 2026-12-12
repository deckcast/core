// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// MIDI learn: find the control that a person moves, and how it sends its values.

#include <deckcast/base/types.hpp>
#include <deckcast/control/midi.hpp>
#include <deckcast/control/preset.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace dc::control {

/// A control that the learner found.
struct LearnedControl {
    ControlId control;                      ///< The physical control.
    Encoding encoding{Encoding::absolute};  ///< How it sends its values.

    /// Compares two results.
    friend constexpr bool operator==(const LearnedControl&, const LearnedControl&) = default;
};

/// Finds the control that a person moves. Give it the messages of the device while the person
/// presses a button, moves a fader or a knob, or turns an encoder in both directions.
///
/// - A note is a button at once.
/// - Pitch bend and channel pressure are absolute at once.
/// - CC n (0 to 31) followed by CC n + 32 is a 14-bit control.
/// - CC 99 and 98 followed by data entry is an NRPN.
/// - A CC is a button when it gives only 0 and 127 (or another value of 64 or more and 0).
/// - A CC is an encoder when it gives the same value again, with values near 1 and 127 (two's
///   complement), near 63 and 65 (binary offset), or near 1 and 65 (sign and magnitude).
/// - Other CCs are absolute.
class ControlLearner {
public:
    /// Reads one message. Messages of other controls after the first control are ignored.
    void add(const MidiMessage& message);

    /// Gives the control when the learner is sure, else no value.
    [[nodiscard]] std::optional<LearnedControl> result() const;

    /// Gives the best guess from the messages so far, or no value when there was no control.
    [[nodiscard]] std::optional<LearnedControl> finish() const;

    /// Forgets all messages.
    void reset() noexcept;

private:
    /// Classifies the values of a 7-bit CC. Tells if the result is sure.
    [[nodiscard]] Encoding classify(bool& sure) const;

    std::optional<ControlId> control_;  ///< The control so far.
    std::optional<Encoding> fixed_;     ///< The encoding when the kind fixes it.
    std::vector<u8> values_;            ///< The values of a 7-bit CC.
    int nrpn_msb_{-1};
    int nrpn_lsb_{-1};
    int nrpn_channel_{-1};
};

}  // namespace dc::control
