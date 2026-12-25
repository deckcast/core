// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The guests of a live program: callers on the telephone, and people who connect with audio or video. The server or
/// the program makes the connection. The part here holds the states and the rules for who can go on air.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

using GuestId = s64;  ///< The key of a guest in one list.

/// How a guest connects.
enum class GuestKind : u8 {
    caller,  ///< A person on the telephone, whom the station does not know.
    audio,   ///< An invited guest with audio.
    video,   ///< An invited guest with audio and video.
};

/// Where a guest is on the way to the air.
enum class GuestState : u8 {
    invited,  ///< The guest is not connected.
    waiting,  ///< The guest is connected, and nobody has spoken to the guest.
    ready,    ///< A producer examined the connection, and the guest can go on air.
    on_air,   ///< The guest is on air.
};

/// Gives the name of a state in English.
[[nodiscard]] std::string_view name_of(GuestState state) noexcept;

/// The rules for the guests on air.
struct GuestRules {
    usize max_on_air{6};            ///< The largest number of guests on air at one time.
    bool callers_need_delay{true};  ///< A caller goes on air only when the broadcast delay is safe.
    s64 reconnect_ms{15'000};       ///< A guest on air who loses the connection has this time to come back.
};

/// One guest.
struct Guest {
    GuestId id{0};                          ///< The key. The list gives it.
    GuestKind kind{GuestKind::caller};      ///< How the guest connects.
    std::string line;                       ///< The connection, for example "Line 2". It is unique in the list.
    std::string name;                       ///< The name of the guest.
    std::string note;                       ///< For the presenter, for example the subject.
    GuestState state{GuestState::invited};  ///< Where the guest is.
    bool connected{false};                  ///< The connection is up. It can be down for a short time on air.
    s64 since_ms{0};                        ///< The time of the last change of the state, UTC.
    s64 lost_ms{0};                         ///< The time when a guest on air lost the connection, UTC, or 0.

    /// Tells if the program must mix the guest into its output.
    [[nodiscard]] bool audible() const noexcept { return state == GuestState::on_air && connected; }

    friend bool operator==(const Guest&, const Guest&) = default;
};

/// The guests of one channel, in the order in which they came. For one control thread.
class GuestList {
public:
    /// Starts without guests.
    explicit GuestList(const GuestRules& rules = {}) noexcept : rules_(rules) {}

    /// Adds a guest who is not connected. The function ignores the key and the state.
    /// @return The key. A line that is empty gives ErrorCode::invalid_argument, and one in use ErrorCode::conflict.
    [[nodiscard]] Result<GuestId> add(Guest guest, s64 now_ms);

    /// Removes a guest. A key that is not known does nothing.
    void remove(GuestId guest);

    /// Tells the list that a connection is up or down. A guest who comes back in time stays on air.
    [[nodiscard]] Result<void> set_connected(GuestId guest, bool connected, s64 now_ms);

    /// Tells that a producer examined a guest who waits.
    [[nodiscard]] Result<void> set_ready(GuestId guest, s64 now_ms);

    /// Puts a guest who is ready on air. The rules can refuse it with ErrorCode::conflict.
    /// @param guest       The guest.
    /// @param now_ms      The time, UTC.
    /// @param delay_safe  The result of DelayControl::safe(), or false without a delay.
    [[nodiscard]] Result<void> put_on_air(GuestId guest, s64 now_ms, bool delay_safe);

    /// Takes a guest off air. A guest without a connection is invited again.
    [[nodiscard]] Result<void> take_off_air(GuestId guest, s64 now_ms);

    /// Takes the guests off air whose connection is down for too long. Call it some times in each second.
    /// @return The guests who changed.
    std::vector<GuestId> advance(s64 now_ms);

    /// Gives the guests.
    [[nodiscard]] const std::vector<Guest>& guests() const noexcept { return guests_; }

    /// Gives the guest of a line, or null.
    [[nodiscard]] const Guest* find_line(std::string_view line) const noexcept;

private:
    /// Gives a guest with a state, or an error.
    [[nodiscard]] Result<Guest*> find(GuestId guest, std::optional<GuestState> state = std::nullopt);

    GuestRules rules_;
    std::vector<Guest> guests_;
    GuestId last_id_{0};
};

}  // namespace dc::broadcast
