// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The commands of a station: the actions that a button, a contact, a cue tone or a server can start. Air and Roll use
/// the same list, so that one trigger does the same in the two programs.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/rotation.hpp>

#include <string>
#include <string_view>

namespace dc::broadcast {

/// What a command does. The values are in the database: do not change them.
enum class CommandKind : u8 {
    next = 0,           ///< Cuts the item on air and starts the next one.
    play_media = 1,     ///< Starts an item of the library.
    play_source = 2,    ///< Puts a live source on air, for example a studio.
    show_graphic = 3,   ///< Shows a graphic over the item on air.
    start_delay = 4,    ///< Builds the broadcast delay.
    dump_delay = 5,     ///< Removes the newest part of the delay, before it goes on air.
    leave_delay = 6,    ///< Goes back to no delay.
    guest_on_air = 7,   ///< Puts a guest on air.
    guest_off_air = 8,  ///< Takes a guest off air.
    break_start = 9,    ///< Sends the marker for the start of an advert break.
    break_end = 10,     ///< Sends the marker for the end of an advert break.
    custom = 11,        ///< An action that only one program knows.
};

/// The number of command kinds.
inline constexpr usize command_kind_count = 12;

/// The largest number of bytes in the name of a command and in the input of a trigger. A cut name would find nothing.
inline constexpr usize max_command_name = 200;

/// The properties of a command kind.
struct CommandKindInfo {
    std::string_view name;   ///< The name in English, for logs and messages.
    bool needs_name{false};  ///< The command must have a name.
};

/// Gives the properties of a kind.
[[nodiscard]] const CommandKindInfo& info_of(CommandKind kind) noexcept;

/// One command.
struct Command {
    CommandKind kind{CommandKind::next};  ///< What it does.
    MediaId media{0};                     ///< The library item, for play_media.
    std::string name;  ///< The live source, the graphic template, the line of the guest or the custom action.
    s64 length_ms{0};  ///< The length of a source, a graphic or a break. 0 when it is open.

    friend bool operator==(const Command&, const Command&) = default;
};

/// Checks that a command has the values that its kind needs. Gives ErrorCode::invalid_argument when it does not.
[[nodiscard]] Result<void> check(const Command& command);

}  // namespace dc::broadcast
