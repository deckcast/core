// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/segment_timer.hpp>

#include <cstdio>
#include <ctime>
#include <utility>

namespace dc::broadcast {

/// Keeps the name, the planned length and the start time.
void SegmentTimer::start(std::string label, s64 planned_ms, s64 now_ms) {
    label_ = std::move(label);
    planned_ms_ = planned_ms;
    started_ms_ = now_ms;
    running_ = true;
}

/// Gives now minus the start, or 0.
s64 SegmentTimer::elapsed_ms(s64 now_ms) const noexcept {
    return running_ ? now_ms - started_ms_ : 0;
}

/// Gives the planned length minus the elapsed time.
s64 SegmentTimer::remaining_ms(s64 now_ms) const noexcept {
    return running_ ? planned_ms_ - elapsed_ms(now_ms) : 0;
}

/// Uses the local time zone of the computer.
s64 local_ms_of_day(std::chrono::system_clock::time_point time) {
    const std::time_t seconds = std::chrono::system_clock::to_time_t(time);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count() % 1000;
    return ((static_cast<s64>(local.tm_hour) * 60 + local.tm_min) * 60 + local.tm_sec) * 1000 + (ms < 0 ? 0 : ms);
}

/// Gives the time to the next multiple of one hour.
s64 ms_to_top_of_hour(s64 ms_of_day) noexcept {
    constexpr s64 hour = 60LL * 60 * 1000;
    const s64 into = ((ms_of_day % hour) + hour) % hour;
    return hour - into;
}

/// Writes hours, minutes and seconds with two digits each.
std::string format_clock(s64 ms_of_day) {
    const s64 s = (((ms_of_day % day_ms) + day_ms) % day_ms) / 1000;
    char text[16];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", static_cast<int>(s / 3600), static_cast<int>(s / 60 % 60),
                  static_cast<int>(s % 60));
    return text;
}

}  // namespace dc::broadcast
