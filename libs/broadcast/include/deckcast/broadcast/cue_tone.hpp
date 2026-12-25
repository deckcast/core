// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The cue tones: sequences of telephone tones (DTMF) in the audio of a network. A local station starts its adverts
/// when it hears its sequence. The part here has the times and the digits. The program makes and finds the tones.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// One tone: the sum of two sine waves (ITU-T Q.23).
struct CueTone {
    char digit{'0'};   ///< One of 0 to 9, A to D, * and #.
    u16 low_hz{0};     ///< The frequency of the lower wave.
    u16 high_hz{0};    ///< The frequency of the higher wave.
    s64 starts_ms{0};  ///< The start after the start of the sequence.
    s64 ends_ms{0};    ///< The end after the start of the sequence.

    friend bool operator==(const CueTone&, const CueTone&) = default;
};

/// Gives the tones of a sequence.
/// @param digits  The digits, for example "123*". A digit that does not exist gives ErrorCode::invalid_argument.
/// @param on_ms   The length of a tone.
/// @param off_ms  The time between two tones.
[[nodiscard]] Result<std::vector<CueTone>> cue_tones(std::string_view digits, s64 on_ms = 50, s64 off_ms = 50);

/// Puts the digits that a program hears into sequences. Give the sequence to a TriggerMap as TriggerSource::cue_tone.
class CueToneReader {
public:
    /// Sets the time without a digit that ends a sequence.
    explicit CueToneReader(s64 gap_ms = 500) noexcept : gap_ms_(gap_ms) {}

    /// Adds a digit at the end of its tone. A digit after 32 digits is ignored.
    /// @return The sequence before it, when the time between the two was too long and advance() did not come.
    [[nodiscard]] std::optional<std::string> add(char digit, s64 now_ms);

    /// Gives the sequence when it is complete. Call it some times in each second.
    [[nodiscard]] std::optional<std::string> advance(s64 now_ms);

private:
    s64 gap_ms_;
    std::string digits_;
    s64 last_ms_{0};
};

}  // namespace dc::broadcast
