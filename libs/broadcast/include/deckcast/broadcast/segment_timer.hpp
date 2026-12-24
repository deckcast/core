// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The studio clock and the segment timer, and the text forms of times.

#include <deckcast/base/types.hpp>

#include <chrono>
#include <string>

namespace dc::broadcast {

/// Counts down one segment of a show, for example a talk break of 2 minutes. Times are in ms on any
/// clock that only goes forward; the caller gives the time, so the timer is easy to test.
class SegmentTimer {
public:
    /// Starts a segment with a name and a planned length.
    void start(std::string label, s64 planned_ms, s64 now_ms);

    /// Stops the segment. The timer then shows no segment.
    void stop() noexcept { running_ = false; }

    /// Tells if a segment runs.
    [[nodiscard]] bool running() const noexcept { return running_; }

    /// Gives the name of the segment.
    [[nodiscard]] const std::string& label() const noexcept { return label_; }

    /// Gives the planned length of the segment.
    [[nodiscard]] s64 planned_ms() const noexcept { return planned_ms_; }

    /// Gives the time since the segment started. 0 when no segment runs.
    [[nodiscard]] s64 elapsed_ms(s64 now_ms) const noexcept;

    /// Gives the time that is left. A negative value is the overrun.
    [[nodiscard]] s64 remaining_ms(s64 now_ms) const noexcept;

    /// Tells if the segment runs longer than planned.
    [[nodiscard]] bool overrun(s64 now_ms) const noexcept { return running_ && remaining_ms(now_ms) < 0; }

private:
    std::string label_;
    s64 planned_ms_{0};
    s64 started_ms_{0};
    bool running_{false};
};

/// The number of ms in one day.
inline constexpr s64 day_ms = 24LL * 60 * 60 * 1000;

/// Gives the local time of day of a time point, in ms after midnight.
[[nodiscard]] s64 local_ms_of_day(std::chrono::system_clock::time_point time);

/// Gives the time until the next full hour, from a time of day in ms.
[[nodiscard]] s64 ms_to_top_of_hour(s64 ms_of_day) noexcept;

/// Writes a time of day as "HH:MM:SS".
[[nodiscard]] std::string format_clock(s64 ms_of_day);

}  // namespace dc::broadcast
