// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The log of the alarms of a channel in a database: when each alarm started and ended, and who answered it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/alarm.hpp>
#include <deckcast/broadcast/schedule.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

using AlarmId = s64;  ///< The key of an alarm.

/// One alarm of the log.
struct Alarm {
    AlarmId id{0};                       ///< The key.
    ChannelId channel{0};                ///< The channel.
    AlarmKind kind{AlarmKind::silence};  ///< The kind.
    std::string source;                  ///< What the program measured.
    s64 starts_ms{0};                    ///< The start, UTC.
    s64 ends_ms{0};                      ///< The end, UTC, or 0 while the alarm is on.
    std::string person;                  ///< The person who answered. Empty when no person did.
    s64 answered_ms{0};                  ///< The time of the answer, UTC, or 0.
    std::string note;                    ///< What the person wrote about it.

    /// Tells if the alarm is on.
    [[nodiscard]] bool open() const noexcept { return ends_ms == 0; }
    /// Tells if a person answered.
    [[nodiscard]] bool answered() const noexcept { return answered_ms != 0; }

    friend bool operator==(const Alarm&, const Alarm&) = default;
};

/// The alarms of the channels in one database. For one thread at a time, and not for the audio thread.
///
/// Each write records the entity "alarm" with the key of the alarm, so that a different program sees it soon. The log
/// stays when a person removes the channel, because a station must keep its records.
class AlarmLog final : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<AlarmLog>> open(const db::Config& config, std::string_view origin = {});

    /// Uses a connection that is already open.
    [[nodiscard]] static Result<std::unique_ptr<AlarmLog>> open(std::unique_ptr<db::Connection> connection,
                                                                std::string_view origin = {});

    /// Writes the change of a monitor. An alarm of the same kind and source that is already on does not start again,
    /// and an end without an alarm changes nothing. So a program that starts again continues the open alarm.
    /// @return True when the log changed. Then the program can tell people about it.
    [[nodiscard]] Result<bool> record(ChannelId channel, const AlarmChange& change);

    /// Writes who answered an alarm. The first person stays in the log: a second answer gives ErrorCode::conflict. An
    /// answer does not end the alarm, and a person can also answer an alarm that ended.
    /// @param alarm   The alarm.
    /// @param person  The name of the person. It must not be empty.
    /// @param now_ms  The time, UTC.
    /// @param note    What the person did, or nothing.
    [[nodiscard]] Result<void> answer(AlarmId alarm, std::string_view person, s64 now_ms, std::string_view note = {});

    /// Gives the alarms of a channel that are on, in the order of their start.
    [[nodiscard]] Result<std::vector<Alarm>> open_alarms(ChannelId channel);

    /// Gives the alarms of a channel that start in [from_ms, to_ms), in the order of their start.
    [[nodiscard]] Result<std::vector<Alarm>> alarms(ChannelId channel, s64 from_ms, s64 to_ms);

private:
    /// Takes the open connection and its change log. Use open().
    explicit AlarmLog(Opened opened);
};

}  // namespace dc::broadcast
