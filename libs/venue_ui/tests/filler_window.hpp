// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Windows with the pages of filler music and guest mode, for the tests of dc_venue_ui.

#include <deckcast/venue_ui/filler_page.hpp>
#include <deckcast/venue_ui/guest_mode_page.hpp>

#include "test_window.hpp"

#include <utility>
#include <vector>

namespace dc::venue_ui::test {

/// Gives a song for the pool.
inline venue::PoolSong song(s64 track, const char* title, const char* artist) {
    venue::PoolSong result;
    result.track = track;
    result.title = title;
    result.artist = artist;
    result.length_ms = 200'000;
    return result;
}

/// Gives a small pool.
inline venue::SongPool sample_pool() {
    return venue::SongPool({song(1, "Night Ferry", "Lumen Coast"), song(2, "Glasshouse", "Dunmore Social"),
                            song(3, "Late Shift", "Ana Ferro"), song(4, "Second Floor", "Mira Tal"),
                            song(5, "Breathe Out", "Lumen Coast"), song(6, "Copper Wire", "The Sundial Set")});
}

/// A window with the page of the filler music.
class FillerWindow : public app::test::TestWindow {
public:
    /// Opens the page with the default settings.
    explicit FillerWindow(ui::Theme theme)
        : TestWindow(std::move(theme), {1100, 720}),
          page(root, column, queue.post(), {},
               {.skip = [this] { ++skips; }, .save = [this](const FillerOptions& o) { saved.push_back(o); }}) {
        layout();
    }

    int skips{0};
    std::vector<FillerOptions> saved;
    FillerPage page;
};

/// A window with the page of the staff for guest mode.
class GuestModeWindow : public app::test::TestWindow {
public:
    /// Opens the page with the default settings.
    explicit GuestModeWindow(ui::Theme theme)
        : TestWindow(std::move(theme), {1100, 720}),
          page(root, column, queue.post(), {},
               {.start = [this] { ++starts; },
                .set_pin = [this] { ++pins; },
                .remove = [this](s64 track) { removed.push_back(track); },
                .save = [this](const GuestModeOptions& o) { saved.push_back(o); }}) {
        this->layout();
    }

    int starts{0};
    int pins{0};
    std::vector<s64> removed;
    std::vector<GuestModeOptions> saved;
    GuestModePage page;
};

/// A window with the screen of the guests.
class GuestWindow : public app::test::TestWindow {
public:
    /// Opens the screen with the sample pool.
    explicit GuestWindow(ui::Theme theme)
        : TestWindow(std::move(theme), {900, 640}),
          source(pool, log, {}, {}, 1),
          screen(root, column, queue.post(), {.pool = pool, .source = source, .now = [this] { return now; }}) {
        layout();
    }

    /// Selects a row of the list of songs.
    void select(usize row) {
        find<ui::Table>("Songs")->select(root.context(), row);
        layout();
    }

    s64 now{0};
    venue::SongPool pool{sample_pool()};
    venue::PlayLog log;
    venue::GuestSource source;
    GuestScreen screen;
};

}  // namespace dc::venue_ui::test
