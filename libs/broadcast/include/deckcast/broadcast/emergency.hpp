// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The emergency alerts: their states, their priority and the rules for the air. The library does not receive and does
/// not make the official signals. A certified device does that, and the program or the server reads it.

#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>

#include <span>
#include <string>
#include <string_view>

namespace dc::broadcast {

using AlertId = s64;  ///< The key of an alert.

/// How important an alert is. A larger value goes first. The values are in the database: do not change them.
enum class AlertLevel : u8 {
    test = 0,      ///< A test of the alert system.
    advisory = 1,  ///< Something to know, with no danger for life.
    watch = 2,     ///< A danger is possible.
    warning = 3,   ///< A danger is here or comes soon.
    national = 4,  ///< An alert of the national government. It stops each other alert.
};

/// The number of alert levels.
inline constexpr usize alert_level_count = 5;

/// Gives the name of a level in English, for logs and reports.
[[nodiscard]] std::string_view name_of(AlertLevel level) noexcept;

/// Where an alert is on the way to the air. The values are in the database: do not change them.
enum class AlertState : u8 {
    waiting = 0,    ///< A person must examine it.
    approved = 1,   ///< It can go on air.
    on_air = 2,     ///< It is on air.
    aired = 3,      ///< It was on air.
    refused = 4,    ///< A person decided not to send it.
    cancelled = 5,  ///< The sender took it back.
};

/// The number of alert states.
inline constexpr usize alert_state_count = 6;

/// Gives the name of a state in English, for logs and reports.
[[nodiscard]] std::string_view name_of(AlertState state) noexcept;

/// Tells if an alert can go from one state to a different state.
[[nodiscard]] bool can_change(AlertState from, AlertState to) noexcept;

/// The rules of a channel for new alerts.
struct AlertRules {
    /// An alert of this level or a higher one goes on air without a person. The law of the country can require it.
    AlertLevel auto_level{AlertLevel::warning};

    /// Gives the first state of a new alert.
    [[nodiscard]] AlertState first_state(AlertLevel level) const noexcept {
        return level >= auto_level ? AlertState::approved : AlertState::waiting;
    }
};

/// One alert.
struct Alert {
    AlertId id{0};                          ///< The key.
    ChannelId channel{0};                   ///< The channel.
    std::string outside_id;                 ///< The key of the sender, so that a second copy does not go on air.
    AlertLevel level{AlertLevel::warning};  ///< How important it is.
    std::string event;                      ///< What happens, for example "Tornado warning" or a code.
    std::string area;                       ///< The places.
    std::string text;                       ///< The text for the presenter or the screen.
    std::string file;                       ///< The audio, or empty.
    s64 received_ms{0};                     ///< The time when it came, UTC.
    s64 expires_ms{0};                      ///< It does not start after this time, UTC.
    AlertState state{AlertState::waiting};  ///< Where it is.
    s64 starts_ms{0};                       ///< The start on air, UTC, or 0.
    s64 ends_ms{0};                         ///< The end on air, UTC, or 0.
    std::string person;                     ///< The person who made the last change. Empty for a program.
    s64 changed_ms{0};                      ///< The time of the last change, UTC, or 0.

    friend bool operator==(const Alert&, const Alert&) = default;
};

/// Selects the alert that must start now.
///
/// The highest level goes first, and then the oldest alert. While an alert is on air, only a national alert can start,
/// and only when the alert on air is not national. Then the program ends the alert on air first.
/// @param alerts  The open alerts of one channel (see AlertLog::open_alerts()), in any order.
/// @param now_ms  The time, UTC.
/// @return An alert of the list, or null.
[[nodiscard]] const Alert* next_alert(std::span<const Alert> alerts, s64 now_ms) noexcept;

}  // namespace dc::broadcast
