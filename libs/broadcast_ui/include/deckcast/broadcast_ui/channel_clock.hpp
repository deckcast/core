// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The times of a channel as people read and type them: radio has seconds, and TV has frames.

#include <deckcast/app/wall_clock.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/schedule.hpp>
#include <deckcast/broadcast/tick_rate.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace dc::broadcast_ui {

/// Writes and reads times in the zone and with the frame rate of a channel.
class ChannelClock {
public:
    /// Makes a clock in UTC for radio.
    ChannelClock() = default;

    /// Makes the clock of a channel, with 24 hours or with AM and PM. A TV channel always has 24 hours. When this
    /// computer does not know the zone, the clock uses UTC.
    ChannelClock(const broadcast::Channel& channel, const broadcast::TickRate& rate, bool hours_24 = true);

    /// Gives the clock for the times of day without seconds.
    [[nodiscard]] const app::WallClock& wall() const noexcept { return wall_; }
    /// Gives the time zone.
    [[nodiscard]] const TimeZone& zone() const noexcept { return wall_.zone(); }
    /// Tells if the times have frames.
    [[nodiscard]] bool frames() const noexcept { return frames_; }

    /// Gives the local date of a time, in days since 1970.
    [[nodiscard]] s64 day(s64 time_ms) const { return wall_.day(time_ms); }
    /// Gives the time of the start of a local date.
    [[nodiscard]] s64 day_start(s64 day) const;

    /// Gives a start, for example "14:03:27", or "14:03:27:12" with the frame.
    [[nodiscard]] std::string start(s64 time_ms) const;
    /// Gives a length, for example "3:31" or "1:00:00". With frames, it always has four parts: "0:03:31:12".
    [[nodiscard]] std::string length(s64 length_ms) const;
    /// Gives a difference, for example "0", "+6 s" or "-1:24". Below one second, TV gives frames: "+3 f".
    [[nodiscard]] std::string difference(s64 difference_ms) const;

    /// Reads a start on a local date. It reads all the texts that start() gives, and times without seconds or frames.
    [[nodiscard]] std::optional<s64> parse_start(std::string_view text, s64 day) const;
    /// Reads a length: "45" (seconds), "3:31", "1:00:00", or "0:03:31:12" with frames. The length must be more than 0.
    [[nodiscard]] std::optional<s64> parse_length(std::string_view text) const;

private:
    app::WallClock wall_;
    broadcast::TickRate rate_;
    bool frames_{false};
};

}  // namespace dc::broadcast_ui
