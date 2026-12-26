// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The two screens of guest mode: the page on which the staff sets the limits, and the screen on which the guests
/// select the songs.

#include <deckcast/app/page.hpp>
#include <deckcast/base/settings_map.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/venue/song_source.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::venue_ui {

/// All the settings of guest mode.
struct GuestModeOptions {
    venue::SongLimits limits{.no_repeat_ms = 7'200'000, .longest_ms = 420'000};  ///< Which songs can play.
    venue::GuestLimits guest;                                                    ///< The limit of each guest.
    bool with_plan{true};                                                        ///< Start with a jukebox block.
    s64 max_volume{70};                                                          ///< The highest volume in percent.

    /// Connects the settings to the settings of a program, below "guest_mode".
    void bind(SettingsMap& map);
};

/// The page of the staff. The program locks the screen with app::MainWindow::lock_screen() in Actions::start.
class GuestModePage final : public app::Page {
public:
    /// What the page asks the program to do.
    struct Actions {
        std::function<void()> start;                        ///< Locks the screen and shows the GuestScreen.
        std::function<void()> set_pin;                      ///< Opens the settings page of the PIN.
        std::function<void(s64)> remove;                    ///< Removes a track from the list of the guests.
        std::function<void(const GuestModeOptions&)> save;  ///< Uses and saves the new settings.
    };

    /// Builds the page in a column with the present settings.
    GuestModePage(ui::Root& root, ui::Stack& column, app::Post post, GuestModeOptions options, Actions actions);

    /// Shows the list of the guests. Without a PIN or without songs, guest mode cannot start.
    void show(const std::vector<venue::GuestPick>& waiting, bool has_pin, usize pool_songs);

    /// Gives the settings on the page.
    [[nodiscard]] const GuestModeOptions& options() const noexcept { return options_; }

private:
    /// Builds the panel with the start button and the panel with the list.
    void build_list(ui::Stack& column);
    /// Builds the panel with the limits.
    void build_limits(ui::Stack& column);
    /// Turns on the button that removes a song when a row is selected.
    void selection_changed();

    GuestModeOptions options_;
    Actions actions_;
    std::vector<s64> tracks_;  ///< The tracks of the rows.
    std::shared_ptr<ui::StringTableModel> rows_;
    ui::Table* table_{nullptr};
    ui::Label* status_{nullptr};
    ui::Button* start_button_{nullptr};
    ui::Button* pin_button_{nullptr};
    ui::Button* remove_button_{nullptr};
};

/// Gives the answer to a guest as a sentence, for example "Your song is in the list."
[[nodiscard]] const char* answer_text(venue::PickAnswer answer) noexcept;

/// The screen of the guests, with a search and large buttons. It has no way to a different part of the program.
class GuestScreen final : public app::Page {
public:
    /// What the program gives to the screen. The pool must not change while the screen exists.
    struct Options {
        const venue::SongPool& pool;  ///< The songs that the guests can select.
        venue::GuestSource& source;   ///< The list of the guests.
        std::string guest{"screen"};  ///< The guest for the limits. All persons at one screen are one guest.
        std::function<s64()> now;     ///< Gives the present time in milliseconds since 1970.
    };

    /// The largest number of songs that a search shows.
    static constexpr usize max_rows = 200;

    /// Builds the screen in a column.
    GuestScreen(ui::Root& root, ui::Stack& column, app::Post post, Options options);

    /// Shows the song that plays, the songs that wait, and how many songs the guest can select.
    void show(const std::optional<venue::PoolSong>& playing);

    /// Shows the songs with all the words of a text in the title or the artist.
    void search(std::string_view text);

private:
    /// One song with the text for the search.
    struct Entry {
        const venue::PoolSong* song;  ///< The song in the pool.
        std::string key;              ///< The title and the artist in lower case.
    };

    /// Adds the selected song to the list.
    void pick();
    /// Shows the number of songs that the guest can select, and the songs that wait.
    void refresh();

    Options options_;
    std::vector<Entry> entries_;                 ///< All the songs, in the order of their titles.
    std::vector<const venue::PoolSong*> found_;  ///< The songs of the rows.
    std::optional<venue::PoolSong> playing_;
    std::shared_ptr<ui::StringTableModel> rows_;
    ui::Label* left_{nullptr};
    ui::TextField* search_{nullptr};
    ui::Table* table_{nullptr};
    ui::Button* pick_button_{nullptr};
    ui::Label* now_playing_{nullptr};
    ui::Label* next_{nullptr};
};

}  // namespace dc::venue_ui
