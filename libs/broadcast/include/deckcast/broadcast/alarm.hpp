// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The alarms of a station: the rules, and the monitor that finds out when something is wrong on air. The program
/// measures its own output, for example with dc::dsp::LoudnessMeter, and gives the values to a monitor.

#include <deckcast/base/types.hpp>

#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace dc::broadcast {

/// What an alarm tells. The values are in the database: do not change them.
enum class AlarmKind : u8 {
    silence = 0,         ///< The sound is too quiet to hear.
    loudness = 1,        ///< The loudness is not near its target.
    black_picture = 2,   ///< The picture is black.
    frozen_picture = 3,  ///< The picture does not change.
    lost_link = 4,       ///< A connection, for example to a stream server or to a device, is down.
};

/// The number of alarm kinds.
inline constexpr usize alarm_kind_count = 5;

/// Gives the name of a kind in English, for logs and reports.
[[nodiscard]] std::string_view name_of(AlarmKind kind) noexcept;

/// When an alarm starts and ends. All the kinds work in the same way, so the differences are only values, and no class
/// for each kind is necessary. A value from min to max is good.
struct AlarmRule {
    AlarmKind kind{AlarmKind::silence};                 ///< The kind of the alarm.
    f64 min{-std::numeric_limits<f64>::infinity()};     ///< The smallest good value.
    f64 max{std::numeric_limits<f64>::infinity()};      ///< The largest good value.
    f64 ignore{-std::numeric_limits<f64>::infinity()};  ///< A smaller value says nothing, good or bad.
    s64 hold_ms{10'000};                                ///< The alarm starts when it is wrong for this time.
    s64 clear_ms{5'000};                                ///< The alarm ends when it is good for this time.
    s64 stale_ms{10'000};                               ///< No value for this time is also wrong. 0 permits it.

    /// Makes a rule for the loudness in LUFS (or the level in dBFS) of a program that must not be silent.
    [[nodiscard]] static AlarmRule silence(f64 min_lufs = -50, s64 hold_ms = 10'000) noexcept;

    /// Makes a rule for the short-term loudness. Silence does not start this alarm, because it has its own.
    /// @param target_lufs  The target, for example -23 (EBU R 128) or -24 (ATSC A/85).
    /// @param tolerance    The permitted difference in LU, up and down.
    /// @param hold_ms      The time before the alarm starts.
    [[nodiscard]] static AlarmRule loudness(f64 target_lufs, f64 tolerance = 6, s64 hold_ms = 30'000) noexcept;

    /// Makes a rule for the mean brightness of the picture, from 0 to 1.
    [[nodiscard]] static AlarmRule black_picture(f64 min_brightness = 0.02, s64 hold_ms = 10'000) noexcept;

    /// Makes a rule for the mean difference between two pictures, from 0 to 1.
    [[nodiscard]] static AlarmRule frozen_picture(f64 min_change = 0.0005, s64 hold_ms = 20'000) noexcept;

    /// Makes a rule for a connection. The value is 1 when it is up, and 0 when it is down.
    [[nodiscard]] static AlarmRule lost_link(s64 hold_ms = 5'000) noexcept;
};

/// The start or the end of an alarm.
struct AlarmChange {
    AlarmKind kind{AlarmKind::silence};  ///< The kind.
    std::string source;                  ///< What the program measures, for example "Main output".
    bool raised{true};                   ///< True for the start, and false for the end.
    s64 at_ms{0};                        ///< The time, UTC, when the bad or the good values began.

    friend bool operator==(const AlarmChange&, const AlarmChange&) = default;
};

/// Applies a rule to the values of one source. A program has one monitor for each rule and source.
///
/// Use it on a control thread, never on the audio thread: the audio thread gives its meter values through an atomic or
/// a queue. The times are UTC in milliseconds, and the caller supplies them.
class AlarmMonitor {
public:
    /// Starts without a result: the source is not good and not bad until the values tell it.
    AlarmMonitor(AlarmRule rule, std::string source);

    /// Gives a value to the monitor. Call it some times in each second. A value that is not a number is bad.
    ///
    /// The first good time also gives an end, so that an alarm that was open before a restart of the program ends in
    /// the AlarmLog.
    /// @param now_ms  The time.
    /// @param value   The value, or nothing when the source has no new value.
    /// @return The start or the end of the alarm, one time for each.
    [[nodiscard]] std::optional<AlarmChange> update(s64 now_ms, std::optional<f64> value);

    /// Tells if the alarm is on.
    [[nodiscard]] bool raised() const noexcept { return reported_.value_or(false); }

    /// Gives the rule.
    [[nodiscard]] const AlarmRule& rule() const noexcept { return rule_; }

    /// Gives the name of the source.
    [[nodiscard]] const std::string& source() const noexcept { return source_; }

private:
    AlarmRule rule_;
    std::string source_;
    std::optional<s64> last_value_ms_;  ///< The time of the last value, or of the first call.
    std::optional<bool> wrong_;         ///< The present condition.
    s64 since_ms_{0};                   ///< The start of the present condition.
    std::optional<bool> reported_;      ///< The last condition that the caller got.
};

}  // namespace dc::broadcast
