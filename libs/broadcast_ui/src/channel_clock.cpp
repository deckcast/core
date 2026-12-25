// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/channel_clock.hpp>

#include <deckcast/base/civil.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace dc::broadcast_ui {

namespace {

constexpr s64 day_s = 86'400;

/// Finds the zone of a channel, or gives UTC.
TimeZone zone_of(const broadcast::Channel& channel) {
    auto zone = TimeZone::find(channel.time_zone);
    return zone ? std::move(zone).value() : TimeZone::utc();
}

/// Writes seconds as "3:31" or "1:00:00". With all_parts, the hours are always there.
std::string clock_text(s64 seconds, bool all_parts) {
    std::array<char, 40> text{};
    const auto hours = static_cast<long long>(seconds / 3600);
    const int minutes = static_cast<int>(seconds / 60 % 60);
    const int rest = static_cast<int>(seconds % 60);
    if (hours > 0 || all_parts) {
        std::snprintf(text.data(), text.size(), "%lld:%02d:%02d", hours, minutes, rest);
    } else {
        std::snprintf(text.data(), text.size(), "%d:%02d", minutes, rest);
    }
    return text.data();
}

/// Writes a frame number as ":07".
std::string frame_text(s64 frame) {
    return (frame < 10 ? ":0" : ":") + std::to_string(frame);
}

/// Reads a whole number that is not negative.
std::optional<s64> read_number(std::string_view text) {
    s64 value = 0;
    const char* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    constexpr s64 most = 1'000'000;
    return error == std::errc{} && stop == end && value >= 0 && value <= most ? std::optional(value) : std::nullopt;
}

/// Reads the numbers between the colons. A part that is not a number gives an empty list.
std::vector<s64> read_parts(std::string_view text) {
    std::vector<s64> parts;
    for (usize from = 0; from <= text.size();) {
        const usize to = std::min(text.find(':', from), text.size());
        const auto number = read_number(text.substr(from, to - from));
        if (!number) {
            return {};
        }
        parts.push_back(*number);
        from = to + 1;
    }
    return parts;
}

}  // namespace

/// A rate of 1000 ticks is radio.
ChannelClock::ChannelClock(const broadcast::Channel& channel, const broadcast::TickRate& rate, bool hours_24)
    : wall_(zone_of(channel), hours_24 || rate != broadcast::TickRate{}),
      rate_(rate.valid() ? rate : broadcast::TickRate{}),
      frames_(rate_ != broadcast::TickRate{}) {}

/// A date that starts with a change of the clocks starts at the change.
s64 ChannelClock::day_start(s64 day) const {
    return zone().to_utc_s(day * day_s) * 1000;
}

/// The frame number starts again at 0 in each second of the clock.
std::string ChannelClock::start(s64 time_ms) const {
    std::string text = wall_.time_with_seconds(time_ms);
    if (frames_) {
        const s64 second_ms = civil::floor_div(time_ms, 1000) * 1000;
        text += frame_text(rate_.to_tick(time_ms) - rate_.to_tick(second_ms));
    }
    return text;
}

/// Counts whole frames, or rounds to seconds.
std::string ChannelClock::length(s64 length_ms) const {
    if (!frames_) {
        return clock_text((length_ms + 500) / 1000, false);
    }
    const s64 ticks = rate_.ticks(length_ms);
    const s64 seconds = ticks * rate_.den / rate_.num;
    return clock_text(seconds, true) +
           frame_text(ticks - civil::floor_div(seconds * rate_.num + rate_.den - 1, rate_.den));
}

/// Rounds to the unit that it writes.
std::string ChannelClock::difference(s64 difference_ms) const {
    const std::string sign = difference_ms < 0 ? "-" : "+";
    const s64 size_ms = std::llabs(difference_ms);
    if (frames_ && size_ms < 1000) {
        const s64 ticks = rate_.ticks(size_ms);
        return ticks == 0 ? "0" : sign + std::to_string(ticks) + " f";
    }
    const s64 seconds = (size_ms + 500) / 1000;
    if (seconds == 0) {
        return "0";
    }
    return sign + (seconds < 60 ? std::to_string(seconds) + " s" : clock_text(seconds, false));
}

/// The wall clock reads all but the frame.
std::optional<s64> ChannelClock::parse_start(std::string_view text, s64 day) const {
    if (!frames_ || std::ranges::count(text, ':') != 3) {
        return wall_.parse(text, day);
    }
    const usize last = text.rfind(':');
    const auto second = wall_.parse(text.substr(0, last), day);
    const auto frame = read_number(text.substr(last + 1));
    if (!second || !frame || *frame * rate_.den >= rate_.num) {
        return std::nullopt;
    }
    return rate_.to_ms(rate_.to_tick(*second) + *frame);
}

/// Four parts are permitted only with frames. Each part after the first one must be less than 60.
std::optional<s64> ChannelClock::parse_length(std::string_view text) const {
    std::vector<s64> parts = read_parts(text);
    s64 frame = 0;
    if (parts.size() == 4 && frames_) {
        frame = parts.back();
        parts.pop_back();
    }
    if (parts.empty() || parts.size() > 3 || frame * rate_.den >= rate_.num ||
        std::any_of(parts.begin() + 1, parts.end(), [](s64 part) { return part >= 60; })) {
        return std::nullopt;
    }
    s64 seconds = 0;
    for (const s64 part : parts) {
        seconds = seconds * 60 + part;
    }
    if (!frames_) {
        return seconds > 0 ? std::optional(seconds * 1000) : std::nullopt;
    }
    const s64 ticks = civil::floor_div(seconds * rate_.num + rate_.den - 1, rate_.den) + frame;
    return ticks > 0 ? std::optional(rate_.to_ms(ticks)) : std::nullopt;
}

}  // namespace dc::broadcast_ui
