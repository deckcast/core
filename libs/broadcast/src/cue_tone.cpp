// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/cue_tone.hpp>

#include <array>
#include <utility>

namespace dc::broadcast {

/// The digits are a table of 4 rows and 4 columns, and each row and each column has a frequency.
Result<std::vector<CueTone>> cue_tones(std::string_view digits, s64 on_ms, s64 off_ms) {
    static constexpr std::string_view table = "123A456B789C*0#D";
    static constexpr std::array<u16, 4> rows{697, 770, 852, 941};
    static constexpr std::array<u16, 4> columns{1209, 1336, 1477, 1633};
    if (on_ms <= 0 || off_ms < 0) {
        return fail(ErrorCode::invalid_argument, "The length of a cue tone is not correct.");
    }
    std::vector<CueTone> tones;
    tones.reserve(digits.size());
    s64 at_ms = 0;
    for (const char digit : digits) {
        const usize place = table.find(digit);
        if (place == std::string_view::npos) {
            return fail(ErrorCode::invalid_argument, "A cue tone has only the digits 0 to 9, A to D, * and #.");
        }
        tones.push_back({digit, rows[place / 4], columns[place % 4], at_ms, at_ms + on_ms});
        at_ms += on_ms + off_ms;
    }
    return tones;
}

/// The limit stops a detector that hears tones in music.
std::optional<std::string> CueToneReader::add(char digit, s64 now_ms) {
    constexpr usize max_digits = 32;
    auto done = advance(now_ms);
    if (digits_.size() < max_digits) {
        digits_.push_back(digit);
    }
    last_ms_ = now_ms;
    return done;
}

/// Without digits there is no sequence.
std::optional<std::string> CueToneReader::advance(s64 now_ms) {
    if (digits_.empty() || now_ms - last_ms_ < gap_ms_) {
        return std::nullopt;
    }
    return std::exchange(digits_, {});
}

}  // namespace dc::broadcast
