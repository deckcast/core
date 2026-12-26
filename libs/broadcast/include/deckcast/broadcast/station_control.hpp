// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Does the commands of a station. The base class has the code that is the same in Air and in Roll. A program derives a
/// class that knows its library and its own actions.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/command.hpp>
#include <deckcast/broadcast/delay.hpp>
#include <deckcast/broadcast/guests.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast/runner.hpp>

#include <string_view>

namespace dc::broadcast {

/// The parts of a program that the commands use. Each part must live as long as the StationControl.
struct StationParts {
    RundownRunner* runner{nullptr};  ///< Plays the rundown. Null when the program has none.
    DelayControl* delay{nullptr};    ///< The broadcast delay. Null when the program has none.
    GuestList* guests{nullptr};      ///< The guests. Null when the program has none.
};

/// Does the commands of one channel. For the control thread, together with its parts.
class StationControl {
public:
    StationControl(const StationControl&) = delete;
    StationControl& operator=(const StationControl&) = delete;

    /// The parts stay, because the program owns them.
    virtual ~StationControl();

    /// Does a command.
    /// @param command  The command. It must obey check().
    /// @param person   The person who did it, for the as-run log. Empty for a device.
    /// @param now_ms   The time, UTC.
    /// @return ErrorCode::unsupported when the program does not have the part, or the error of the part.
    [[nodiscard]] Result<void> run(const Command& command, std::string_view person, s64 now_ms);

protected:
    /// Takes the parts.
    explicit StationControl(const StationParts& parts) noexcept : parts_(parts) {}

    /// Finds an item in the library of the program.
    [[nodiscard]] virtual Result<MediaItem> find_media(MediaId media) = 0;

    /// Removes time from the end of the buffer of the player, after a dump. The base class does nothing.
    virtual void drop_delayed(s64 removed_ms);

    /// Sends a marker for CommandKind::break_start or CommandKind::break_end. The base class does not support it.
    [[nodiscard]] virtual Result<void> send_marker(const Command& command, s64 now_ms);

    /// Does a command of the kind CommandKind::custom. The base class does not support it.
    [[nodiscard]] virtual Result<void> run_custom(const Command& command, std::string_view person, s64 now_ms);

private:
    /// Does a command that starts an item.
    [[nodiscard]] Result<void> run_item(const Command& command, std::string_view person, s64 now_ms);

    /// Does a command of the delay.
    [[nodiscard]] Result<void> run_delay(CommandKind kind, s64 now_ms);

    /// Does a command for a guest.
    [[nodiscard]] Result<void> run_guest(const Command& command, s64 now_ms);

    StationParts parts_;
};

}  // namespace dc::broadcast
