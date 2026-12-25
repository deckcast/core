// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The emergency alerts of a channel in a database, with the times on air and the persons.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/emergency.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <memory>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// The alerts of the channels in one database. For one thread at a time, and not for the audio thread.
///
/// Each write records the entity "alert" with the key of the alert. The log stays when a person removes the channel,
/// because a station must keep its records.
class AlertLog final : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<AlertLog>> open(const db::Config& config, std::string_view origin = {});

    /// Uses a connection that is already open.
    [[nodiscard]] static Result<std::unique_ptr<AlertLog>> open(std::unique_ptr<db::Connection> connection,
                                                                std::string_view origin = {});

    /// Adds a new alert. The rules give its state. An alert with the same outside key as an earlier one gives the
    /// earlier alert and changes nothing, because two devices can receive the same alert.
    /// @param alert  The alert. The function ignores its key, state, person and times on air. It must have an event
    ///               and an expiry after the time when it came.
    /// @param rules  The rules of the channel.
    /// @return The alert as it is in the database. A text is cut after 2000 bytes.
    [[nodiscard]] Result<Alert> receive(const Alert& alert, const AlertRules& rules);

    /// Changes the state of an alert. The states AlertState::on_air and AlertState::aired also keep the time. A change
    /// that can_change() does not permit gives ErrorCode::conflict.
    /// @param alert   The alert.
    /// @param state   The new state.
    /// @param person  The name of the person, or empty for a program.
    /// @param now_ms  The time, UTC.
    [[nodiscard]] Result<void> change(AlertId alert, AlertState state, std::string_view person, s64 now_ms);

    /// Gives the alerts of a channel that wait, are approved or are on air, in the order in which they came. An alert
    /// that expired and was not on air is not in the list.
    [[nodiscard]] Result<std::vector<Alert>> open_alerts(ChannelId channel, s64 now_ms);

    /// Gives the alerts of a channel that came in [from_ms, to_ms), in the order in which they came.
    [[nodiscard]] Result<std::vector<Alert>> alerts(ChannelId channel, s64 from_ms, s64 to_ms);

private:
    /// Takes the open connection and its change log. Use open().
    explicit AlertLog(Opened opened);
};

}  // namespace dc::broadcast
