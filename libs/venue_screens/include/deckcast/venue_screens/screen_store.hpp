// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The choices for the screens in the database of the program, so that the screens show the same after a restart.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/venue_screens/screen_show.hpp>

#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace dc::venue_screens {

/// What the staff writes for all the screens.
struct RoomSettings {
    std::string name;    ///< The name of the venue.
    std::string video;   ///< The video of the room: a file of this computer, or the address of a stream.
    std::string backup;  ///< The video that plays while the first one is lost. A file or an address.

    /// Compares all members.
    [[nodiscard]] bool operator==(const RoomSettings&) const = default;
};

/// The choices, by the name of their screen. A screen that is paired again gets a new ID, but it keeps its name.
using ScreenChoices = std::map<std::string, ScreenChoice, std::less<>>;

/// Keeps the choices and the settings of the room. Each program has a database of its own for its screens, because
/// Floor and Vox control different screens. For one thread at a time.
class ScreenStore final : public db::ChangeTracked {
public:
    /// Takes an open connection and makes or updates the tables. The origin names the program, for example "vox".
    [[nodiscard]] static Result<std::unique_ptr<ScreenStore>> open(std::unique_ptr<db::Connection> connection,
                                                                   std::string_view origin);

    /// Reads all the choices. A value that this version does not know gives the default.
    [[nodiscard]] Result<ScreenChoices> choices();

    /// Writes the choice of a screen.
    [[nodiscard]] Result<void> save(const std::string& screen, const ScreenChoice& choice);

    /// Forgets a screen. An unknown name is not an error.
    [[nodiscard]] Result<void> forget(const std::string& screen);

    /// Reads the settings of the room. They are empty before the first save.
    [[nodiscard]] Result<RoomSettings> room();

    /// Writes the settings of the room.
    [[nodiscard]] Result<void> save_room(const RoomSettings& room);

private:
    /// Keeps the open connection.
    explicit ScreenStore(Opened opened) noexcept;

    /// Replaces the rows with a key by one new row, and records the change, in one transaction. An empty insert only
    /// removes the rows.
    [[nodiscard]] Result<void> replace(std::string_view remove, const std::string& key, std::string_view insert,
                                       std::initializer_list<db::Value> values, std::string_view entity);
};

}  // namespace dc::venue_screens
