// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A window with the staff page of the phones, for the tests of dc_venue_ui.

#include <deckcast/venue/night_store.hpp>
#include <deckcast/venue_ui/guest_page.hpp>

#include "sample_night.hpp"
#include "test_window.hpp"

#include <string>
#include <utility>
#include <vector>

namespace dc::venue_ui::test {

/// Opens the two stores of the page.
inline GuestStores open_stores(const db::Config& config, const char* app) {
    return {std::move(venue::GuestStore::open(config, app)).value(),
            std::move(library::RequestStore::open(config, "floor", app)).value()};
}

/// A window with the page on a database that has the sample night.
class GuestPageWindow : public app::test::TestWindow {
public:
    /// Opens the page of Floor, and the stores of the web server.
    GuestPageWindow(const db::Config& config, ui::Theme theme)
        : TestWindow(std::move(theme), {1100, 760}),
          server(open_stores(config, "vox")),
          night(add_sample(*venue::NightStore::open(config, "vox").value())),
          page(root, column, queue.post(), open_stores(config, "floor"),
               {.clock = VenueClock(TimeZone::utc(), true),
                .now = [this] { return now; },
                .settings = {},
                .save = [this](const venue::GuestSettings& s) { saved.push_back(s); }}) {
        page.show_night(night);
        this->settle();
    }

    /// Adds a message of a phone, as the web page does.
    venue::GuestMessage send(const char* key, const char* name, const char* text,
                             venue::TextProblem problem = venue::TextProblem::none) {
        venue::GuestMessage message;
        message.night = night;
        message.phone = server.guests->visit(night, key).value().id;
        message.name = name;
        message.text = text;
        message.problem = problem;
        message.at_ms = now;
        message.id = server.guests->add_message(message).value();
        return message;
    }

    /// Looks for new messages, and waits for the answer.
    void tick() {
        page.tick();
        settle();
    }

    /// Waits for the edits, and shows them.
    void settle() override {
        queue.settle(page.link());
        layout();
    }

    /// Gives the table of the messages.
    ui::Table& table() { return *find<ui::Table>("Messages of the guests"); }

    /// Selects a row of the messages.
    void select(usize row) {
        table().select(root.context(), row);
        layout();
    }

    /// Gives the messages with a state in the database.
    std::vector<venue::GuestMessage> stored(venue::TextState state) {
        return server.guests->messages(night, state).value();
    }

    s64 now{at(120)};
    std::vector<venue::GuestSettings> saved;
    GuestStores server;
    venue::NightId night;
    GuestPage page;
};

}  // namespace dc::venue_ui::test
