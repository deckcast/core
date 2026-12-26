// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/alarm.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::broadcast {

/// The order is the order of the enum.
std::string_view name_of(AlarmKind kind) noexcept {
    static constexpr std::array<std::string_view, alarm_kind_count> names{"silence", "loudness", "black picture",
                                                                          "frozen picture", "lost link"};
    const auto index = static_cast<usize>(kind);
    return index < names.size() ? names[index] : "unknown";
}

/// Sets only the smallest value.
AlarmRule AlarmRule::silence(f64 min_lufs, s64 hold_ms) noexcept {
    return {.kind = AlarmKind::silence, .min = min_lufs, .hold_ms = hold_ms};
}

/// Ignores values below the absolute gate of ITU-R BS.1770.
AlarmRule AlarmRule::loudness(f64 target_lufs, f64 tolerance, s64 hold_ms) noexcept {
    return {.kind = AlarmKind::loudness,
            .min = target_lufs - tolerance,
            .max = target_lufs + tolerance,
            .ignore = -70,
            .hold_ms = hold_ms,
            .clear_ms = 10'000};
}

/// Sets only the smallest value.
AlarmRule AlarmRule::black_picture(f64 min_brightness, s64 hold_ms) noexcept {
    return {.kind = AlarmKind::black_picture, .min = min_brightness, .hold_ms = hold_ms};
}

/// One changed picture is sufficient to end the alarm soon.
AlarmRule AlarmRule::frozen_picture(f64 min_change, s64 hold_ms) noexcept {
    return {.kind = AlarmKind::frozen_picture, .min = min_change, .hold_ms = hold_ms, .clear_ms = 1'000};
}

/// A program can report only the changes of a connection, so an old value is permitted.
AlarmRule AlarmRule::lost_link(s64 hold_ms) noexcept {
    return {.kind = AlarmKind::lost_link, .min = 1, .hold_ms = hold_ms, .stale_ms = 0};
}

/// Keeps the rule and the name.
AlarmMonitor::AlarmMonitor(AlarmRule rule, std::string source) : rule_(rule), source_(std::move(source)) {}

/// Finds the present condition first, and then how long it has been so.
std::optional<AlarmChange> AlarmMonitor::update(s64 now_ms, std::optional<f64> value) {
    // A step of the clock to an earlier time must not make a condition that starts later than now.
    last_value_ms_ = std::min(last_value_ms_.value_or(now_ms), now_ms);
    since_ms_ = std::min(since_ms_, now_ms);

    std::optional<bool> wrong = wrong_;
    s64 start_ms = now_ms;
    if (value) {
        last_value_ms_ = now_ms;
        if (*value < rule_.ignore) {
            wrong_.reset();
            return std::nullopt;
        }
        wrong = !(*value >= rule_.min && *value <= rule_.max);
    } else if (rule_.stale_ms > 0 && now_ms - *last_value_ms_ >= rule_.stale_ms) {
        wrong = true;
        start_ms = *last_value_ms_;
    }
    if (!wrong) {
        return std::nullopt;
    }
    if (wrong != wrong_) {
        wrong_ = wrong;
        since_ms_ = start_ms;
    }
    if (reported_ == wrong_ || now_ms - since_ms_ < (*wrong ? rule_.hold_ms : rule_.clear_ms)) {
        return std::nullopt;
    }
    reported_ = wrong_;
    return AlarmChange{rule_.kind, source_, *wrong, since_ms_};
}

}  // namespace dc::broadcast
