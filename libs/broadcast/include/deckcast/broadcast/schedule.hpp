// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The schedule of a radio or TV channel: the shows, the times when they repeat, and the changes of single events.
/// These parts have no database and no clock, so that the rules are easy to test.
///
/// The plan keeps local times, because a show at 07:00 stays at 07:00 when the clocks change. The instances of the
/// shows have UTC times in milliseconds since 1970, because a program plays them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::broadcast {

using ShowId = s64;        ///< The key of a show.
using ShowTimeId = s64;    ///< The key of a show time.
using ShowChangeId = s64;  ///< The key of a show change.

/// The longest show time, in seconds: 7 days.
inline constexpr s64 max_show_s = 7 * 86'400;

/// The kind of a channel. The values are in the database: do not change them.
enum class ChannelKind : u8 {
    radio = 0,  ///< Audio, for example from Air.
    tv = 1,     ///< Video, for example from Roll.
};

/// One radio or TV channel.
struct Channel {
    ChannelId id{0};                       ///< The key. 0 for a new channel.
    ChannelKind kind{ChannelKind::radio};  ///< Radio or TV.
    std::string name;                      ///< The name.
    std::string time_zone{"UTC"};          ///< The zone of all the local times, for example "Europe/London".
};

/// A show, for example "Breakfast". It has no time: a show can have many show times.
struct Show {
    ShowId id{0};                ///< The key. 0 for a new show.
    ChannelId channel{0};        ///< The channel. It does not change.
    std::string title;           ///< The title.
    std::string host;            ///< The presenters.
    std::string description;     ///< The text for the listeners.
    u32 color{0};                ///< The color in the calendar, as 0xRRGGBB.
    ClockwheelId clockwheel{0};  ///< The clockwheel of the hours of the show. 0 uses the clockwheel of the channel.
};

/// A time of a show: one event, or a series of events with a repeat rule.
struct ShowTime {
    ShowTimeId id{0};       ///< The key. 0 for a new show time.
    ShowId show{0};         ///< The show. It does not change.
    s64 starts_local_s{0};  ///< The first start, as local time in seconds since 1970.
    s64 length_s{3600};     ///< The length on the clock. See ShowInstance::ends_ms.
    std::string rule;       ///< The RRULE (see parse_repeat_rule()). Empty for one event.
    int priority{0};        ///< The show with the highest priority is on air when two shows overlap.
};

/// What a show change does. The values are in the database: do not change them.
enum class ShowChangeKind : u8 {
    cancelled = 0,  ///< The event does not occur.
    changed = 1,    ///< The event has a different time, title or host.
};

/// A change of one event of a show time, for example a holiday or a guest host.
struct ShowChange {
    ShowChangeId id{0};                              ///< The key. 0 for a new change.
    ShowTimeId show_time{0};                         ///< The show time. It does not change.
    s64 original_local_s{0};                         ///< The start of the event before the change, as local time.
    ShowChangeKind kind{ShowChangeKind::cancelled};  ///< What the change does.
    s64 starts_local_s{0};                           ///< The new start, as local time. Only for changed.
    s64 length_s{0};                                 ///< The new length. Only for changed.
    std::string title;                               ///< The new title. Empty keeps the title of the show.
    std::string host;                                ///< The new presenters. Empty keeps the presenters of the show.
};

/// One event of a show: a show at a real time.
struct ShowInstance {
    ShowId show{0};           ///< The show.
    ShowTimeId show_time{0};  ///< The show time.
    ShowChangeId change{0};   ///< The change of this event, or 0.
    s64 original_local_s{0};  ///< The start before a change, as local time. It names the event in its series.
    s64 starts_ms{0};         ///< The start, UTC.
    /// The end, UTC. It is the time on the clock at the end of the length. Thus a show from 00:00 to 06:00 always
    /// ends at 06:00, and is 5 or 7 hours long on the two days when the clocks change.
    s64 ends_ms{0};
    int priority{0};    ///< The priority of the show time.
    std::string title;  ///< The title of the change or of the show.
    std::string host;   ///< The presenters of the change or of the show.
};

/// The kind of a schedule problem.
enum class ProblemKind : u8 {
    gap,      ///< No show is planned. Automation fills it.
    overlap,  ///< Two shows with the same priority have the same time.
};

/// A part of the schedule that a person must look at.
struct ScheduleProblem {
    ProblemKind kind{ProblemKind::gap};  ///< What is wrong.
    s64 from_ms{0};                      ///< The start, UTC.
    s64 to_ms{0};                        ///< The end, UTC.
    ShowTimeId first{0};                 ///< The earlier of two shows that overlap. 0 for a gap.
    ShowTimeId second{0};                ///< The later of two shows that overlap. 0 for a gap.
};

/// The full plan of one channel.
struct ChannelPlan {
    Channel channel;                      ///< The channel.
    std::vector<Show> shows;              ///< The shows.
    std::vector<ShowTime> times;          ///< The show times of all the shows.
    std::vector<ShowChange> changes;      ///< The changes of all the show times.
    ChannelRules rules;                   ///< The settings for the automation.
    std::vector<Clockwheel> clockwheels;  ///< The clockwheels.

    /// Gives the events that have a part in [from_ms, to_ms), in the order of their start. An event that the clock
    /// change removes completely (for example 01:00 to 02:00 in London in March) does not occur. A zone or a rule that
    /// is not valid gives an error.
    [[nodiscard]] Result<std::vector<ShowInstance>> instances(s64 from_ms, s64 to_ms) const;

    /// Gives the changes that no longer have an event, because a person changed the show time after them. instances()
    /// ignores these changes.
    [[nodiscard]] Result<std::vector<ShowChange>> lost_changes() const;
};

/// Gives the show that is on air at a time, or null. The highest priority wins, then the later start, then the higher
/// key. Thus all the programs find the same show.
[[nodiscard]] const ShowInstance* on_air(std::span<const ShowInstance> instances, s64 now_ms) noexcept;

/// Finds the gaps and the overlaps in [from_ms, to_ms). The instances must be in the order of instances(). A show that
/// covers a show with a lower priority is not a problem.
[[nodiscard]] std::vector<ScheduleProblem> find_problems(std::span<const ShowInstance> instances, s64 from_ms,
                                                         s64 to_ms);

}  // namespace dc::broadcast
