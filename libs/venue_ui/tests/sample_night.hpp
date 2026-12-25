// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A sample night and its window for the tests and the benchmarks of dc_venue_ui.

#include <deckcast/venue/night_store.hpp>
#include <deckcast/venue_ui/night_page.hpp>

#include "test_window.hpp"

#include <utility>

namespace dc::venue_ui::test {

inline constexpr s64 minute = 60'000;

/// 2026-12-25 19:00 UTC, a Friday.
inline constexpr s64 doors = 1'798'225'200'000;

/// Gives a time in minutes after the doors open.
constexpr s64 at(s64 minutes) noexcept {
    return doors + minutes * minute;
}

/// Adds a night with four blocks and three moments to a store, and gives its ID.
inline venue::NightId add_sample(venue::NightStore& store) {
    using venue::BlockKind;
    using venue::MomentKind;
    using venue::MomentState;
    const venue::NightId night = store.add_night({0, "Friday at The Anchor", "The Anchor", at(0), at(480)}).value();
    (void)store.add_block({0, night, BlockKind::doors, "", "", "Filler", at(0), at(60)});
    (void)store.add_block({0, night, BlockKind::karaoke, "vox", "Karaoke", "Jo", at(60), at(210)});
    (void)store.add_block({0, night, BlockKind::quiz, "vox", "Quiz", "Jo", at(210), at(230)});
    (void)store.add_block({0, night, BlockKind::dj_set, "floor", "DJ set", "Alex", at(230), at(480)});
    (void)store.add_moment({0, night, MomentKind::sign_up_open, "vox", "", at(60), MomentState::done});
    (void)store.add_moment({0, night, MomentKind::sign_up_close, "vox", "", at(190), MomentState::waiting});
    (void)store.add_moment({0, night, MomentKind::message, "", "Last orders", at(435), MomentState::waiting});
    return night;
}

/// A window with the page of the night.
class PageWindow : public app::test::TestWindow {
public:
    /// Opens the page of a program on a database, at a time in minutes after the doors open.
    PageWindow(const char* app, const db::Config& config, s64 minutes, ui::Theme theme, bool hours_24 = true)
        : TestWindow(std::move(theme), {1100, 720}),
          now(at(minutes)),
          page(root, column, queue.post(), std::move(venue::NightStore::open(config, app)).value(),
               {.app = app, .clock = VenueClock(TimeZone::utc(), hours_24), .now = [this] { return now; }}) {}

    /// Does what the program does each second, and waits for the answer of the database.
    void tick() {
        page.tick();
        settle();
        page.tick();
        settle();
    }

    /// Waits for the edits, and shows them.
    void settle() override {
        queue.settle(page.link());
        layout();
    }

    s64 now;
    NightPage page;
};

}  // namespace dc::venue_ui::test
