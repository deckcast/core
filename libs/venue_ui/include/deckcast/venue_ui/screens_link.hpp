// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link of a page to the screens of the room. A pairing and the database are slow, so they run on a worker thread.

#include <deckcast/app/page.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/store_link.hpp>
#include <deckcast/venue_screens/room_screens.hpp>

#include <functional>
#include <utility>
#include <variant>

namespace dc::venue_ui {

/// Refers to the screens. The program owns them, because it also gives them the song that plays.
struct RoomScreensRef {
    venue_screens::RoomScreens& screens;  ///< The screens.
};

/// Reads the state of the screens at each poll, and does the changes of the page in the order of the calls.
class ScreensLink final : public db::StoreLink<RoomScreensRef, std::monostate, venue_screens::RoomView> {
    using Base = db::StoreLink<RoomScreensRef, std::monostate, venue_screens::RoomView>;

public:
    /// A change of the screens. It runs on the worker thread, thus it must not use the window.
    using Edit = std::function<Result<void>(venue_screens::RoomScreens&)>;

    /// Uses the screens, which must live longer. now gives the present time in milliseconds since 1970.
    ScreensLink(venue_screens::RoomScreens& screens, app::Post post, std::function<s64()> now);
    /// Waits for the worker thread.
    ~ScreensLink();

    /// Does a change, then reads the view again. failed gets the error of this change.
    void edit(Edit change, OnError failed = {});

protected:
    /// Gives the connection of the choices.
    [[nodiscard]] db::Connection& connection_of(RoomScreensRef& store) override { return store.screens.connection(); }
    /// Gives false, because each poll reads the view.
    [[nodiscard]] bool concerns(const db::Change& /*change*/) const override { return false; }
    /// Reads the view.
    [[nodiscard]] Result<venue_screens::RoomView> read(RoomScreensRef& store, std::monostate& selection,
                                                       s64 now_ms) override;
};

}  // namespace dc::venue_ui
