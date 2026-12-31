// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Shows the approved messages of the guests on the screens, one after the other.

#include <deckcast/base/types.hpp>
#include <deckcast/venue_ui/guest_page.hpp>

#include <functional>
#include <optional>
#include <vector>

namespace dc::venue_ui {

/// The time of one message on the screens: 20 seconds.
inline constexpr s64 message_show_ms = 20'000;

/// Gives each approved message its time on the screens, in the order of the approvals. A message that the staff takes
/// off goes away at once. For the UI thread.
class MessageRota {
public:
    /// Shows a message until a time in milliseconds since 1970.
    using Show = std::function<void(const venue::GuestMessage& message, s64 ends_ms)>;
    /// Removes the message that shows now.
    using Hide = std::function<void()>;

    /// Keeps the functions.
    MessageRota(Show show, Hide hide) : show_(std::move(show)), hide_(std::move(hide)) {}

    /// Uses a new list of the messages. The approved messages in the first list of a night do not show, because they
    /// were on the screens before the program started.
    void update(const GuestInbox& inbox, s64 now_ms);

    /// Keeps the messages back while the quiz is on the screens, or lets them go on. A message that shows goes away,
    /// and gets its full time later.
    void set_held(bool held, s64 now_ms);

    /// Shows the next message when the time of the last one is over. Call it each second.
    void tick(s64 now_ms);

private:
    /// The message on the screens.
    struct Current {
        venue::GuestMessage message;
        s64 ends_ms{0};
    };

    Show show_;
    Hide hide_;
    venue::NightId night_{0};
    std::vector<venue::GuestMessageId> seen_;   ///< The approved messages that were in a list.
    std::vector<venue::GuestMessage> waiting_;  ///< The messages that did not show yet, the next one first.
    std::optional<Current> current_;
    bool held_{false};
};

}  // namespace dc::venue_ui
