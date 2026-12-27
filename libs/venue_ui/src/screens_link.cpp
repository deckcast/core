// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/screens_link.hpp>

#include <memory>
#include <utility>

namespace dc::venue_ui {

/// A refresh time of 0 reads the view at each poll, because a screen can go off without a change in the database.
ScreensLink::ScreensLink(venue_screens::RoomScreens& screens, app::Post post, std::function<s64()> now)
    : Base(std::make_unique<RoomScreensRef>(screens), std::move(post), std::move(now), 0) {}

/// Waits here, because the work uses the virtual functions.
ScreensLink::~ScreensLink() {
    stop_worker();
}

/// Hides the reference and the selection.
void ScreensLink::edit(Edit change, OnError failed) {
    Base::edit([change = std::move(change)](RoomScreensRef& store, std::monostate&) { return change(store.screens); },
               std::move(failed));
}

/// Also ends the messages whose time is over.
Result<venue_screens::RoomView> ScreensLink::read(RoomScreensRef& store, std::monostate& /*selection*/, s64 now_ms) {
    return store.screens.view(now_ms);
}

}  // namespace dc::venue_ui
