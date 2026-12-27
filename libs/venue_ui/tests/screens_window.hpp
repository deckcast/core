// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A window with the page of the screens, for the tests and the benchmarks of dc_venue_ui.

#include <deckcast/venue_ui/screens_page.hpp>

#include "room_fixture.hpp"
#include "test_window.hpp"

#include <chrono>
#include <initializer_list>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace dc::venue_ui::test {

/// What a screen can show in Vox.
inline std::vector<venue_screens::ScreenShow> vox_shows() {
    using enum venue_screens::ScreenShow;
    return {song, lyrics, video, name, black};
}

/// What a screen can show in Floor.
inline std::vector<venue_screens::ScreenShow> floor_shows() {
    using enum venue_screens::ScreenShow;
    return {video, name, black};
}

/// A window with the page of the screens. The page has no network.
class ScreensWindow : public app::test::TestWindow {
public:
    /// Opens the page of a program. The first choice is the choice of a new screen.
    ScreensWindow(const db::Config& config, std::vector<venue_screens::ScreenShow> shows, ui::Theme theme,
                  ui::Size size = {1100, 760})
        : TestWindow(std::move(theme), size),
          room(config, {shows.front(), {}}),
          page(root, column, queue.post(), *room.screens, {std::move(shows), [this] { return now; }}) {
        tick();
    }

    /// Does what the program does each second, and waits for the answer.
    void tick() {
        page.tick();
        settle();
    }

    /// Waits for the changes, and shows them.
    void settle() override {
        queue.settle(page.link());
        layout();
    }

    /// Pairs screens with no use of the page. They stay in the network and show their pictures.
    void pair(std::initializer_list<const char*> names) {
        for (const char* name : names) {
            transports_.push_back(room.connect(room.pair(name)));
        }
        report();
    }

    /// Tells the program that each screen shows its newest picture.
    void report() {
        for (usize i = 0; i < transports_.size(); ++i) {
            client::ScreenState state;
            state.width = 1920;
            state.height = 1080;
            state.temperature = 52.4;
            for (const std::string& message : transports_[i]->sent.wait(1)) {
                const auto read = client::read_screen_message(message);
                if (const auto* layout = read ? std::get_if<client::ScreenLayout>(&read.value()) : nullptr) {
                    state.layout = layout->number;
                }
            }
            room.web->live_message(room.sessions[i], client::to_message(state));
            // The server reads the message on a different thread.
            for (int n = 0; n < 1000 && !room.desk.screens().value().at(i).current; ++n) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        tick();
    }

    s64 now{1000};
    venue_screens::test::Room room;
    ScreensPage page;

private:
    std::vector<std::shared_ptr<server::test::FakeTransport>> transports_;
};

}  // namespace dc::venue_ui::test
