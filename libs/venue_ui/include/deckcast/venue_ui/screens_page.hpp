// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page of the screens of the room: the staff adds a screen with its code, selects what each one shows, and sends
/// messages.

#include <deckcast/app/page.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/venue_screens/room_screens.hpp>
#include <deckcast/venue_ui/screens_link.hpp>

#include <functional>
#include <string>
#include <vector>

namespace dc::venue_ui {

class ScreenTile;

/// Gives the name of a choice for people, for example "Video and lyrics".
[[nodiscard]] const char* name_of(venue_screens::ScreenShow show) noexcept;

/// Gives the state of a screen in one line, for example "Live · 1920×1080 · 52 °C".
[[nodiscard]] std::string state_text(const server::ScreenInfo& screen);

/// The page of the screens.
class ScreensPage final : public app::Page {
public:
    /// What the program gives to the page.
    struct Options {
        std::vector<venue_screens::ScreenShow> shows;  ///< What a screen can show in this program.
        std::function<s64()> now;                      ///< Gives the present time in milliseconds since 1970.
    };

    /// Builds the page in a column. The screens must live longer than the page.
    ScreensPage(ui::Root& root, ui::Stack& column, app::Post post, venue_screens::RoomScreens& screens,
                Options options);

    /// Reads the state of the screens. The program calls it each second, also when a different page shows, because it
    /// ends the messages too.
    void tick() { link_.poll(); }

    /// Gives the last view.
    [[nodiscard]] const venue_screens::RoomView& view() const noexcept { return view_; }
    /// Gives the link, so that a test can wait for it.
    [[nodiscard]] ScreensLink& link() noexcept { return link_; }

private:
    /// Builds the panel with the pictures.
    void build_screens(ui::Stack& column);
    /// Builds the panel with the message.
    void build_message(ui::Stack& row);
    /// Builds the panel with the name of the venue and the video.
    void build_room(ui::Stack& row);
    /// Shows a new view.
    void show_view(const venue_screens::RoomView& view);
    /// Makes the tiles again when the list of the screens is different.
    void update_tiles();
    /// Shows a problem of a change.
    void show_failure(const Error& error);

    /// Asks for the code and the name of a new screen. problem is the reason why the last try failed.
    void add_screen(const std::string& code = {}, const std::string& name = {}, const std::string& problem = {});
    /// Changes what a screen shows and its layout, or removes it. An empty name changes all the screens.
    void change_screen(const std::string& name);
    /// Sends the message on the page.
    void send_message();
    /// Saves the panel of the room.
    void save_room();

    /// Tells if a screen of this program can show a song.
    [[nodiscard]] bool has_songs() const;
    /// Gives the choices for a screen, with the present one also when this program does not offer it.
    [[nodiscard]] std::vector<venue_screens::ScreenShow> shows_with(venue_screens::ScreenShow present) const;

    Options options_;
    ScreensLink link_;
    venue_screens::RoomView view_;
    std::string new_name_;  ///< The name of the screen that the worker thread pairs now.

    ui::Label* hint_{nullptr};
    ui::Grid* grid_{nullptr};
    std::vector<ScreenTile*> tiles_;
    std::vector<ui::Button*> screen_buttons_;  ///< The buttons that need a screen.
    ui::Button* black_{nullptr};
    ui::Button* test_{nullptr};

    ui::TextField* message_{nullptr};
    ui::TextField* message_detail_{nullptr};
    ui::Dropdown* message_screen_{nullptr};
    ui::Dropdown* message_time_{nullptr};
    ui::Button* message_end_{nullptr};

    ui::TextField* venue_{nullptr};
    ui::TextField* video_{nullptr};
    ui::TextField* backup_{nullptr};
    ui::Label* video_problem_{nullptr};
};

}  // namespace dc::venue_ui
