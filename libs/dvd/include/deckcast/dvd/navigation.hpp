// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The navigation of a DVD-Video project as a player does it (Dub milestone 7, step 4): the arrow keys move between
/// buttons, Enter follows the link of a button, and the end actions and timeouts run. The preview of the editor
/// drives a Player and draws what it shows. The rules come from the mechanics sheet of the dub-re-dvda reference
/// design: an arrow key moves to the nearest button whose centre lies in that direction (the distance along the
/// direction plus two times the distance across it), a pressed button shows the activated colour set for 0.25 s,
/// and a menu whose end action is not loop runs it after the timeout without a key.

#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>

#include <array>
#include <random>
#include <vector>

namespace dc::dvd {

/// An arrow key of the remote control.
enum class Direction {
    up,     ///< Up.
    down,   ///< Down.
    left,   ///< Left.
    right,  ///< Right.
};

/// Gives the button that an arrow key moves to from a button of a page: the neighbour that the button names, else
/// the nearest button whose centre lies in that direction. It gives 0 when no button lies there, and the first
/// button when from is 0 or not a button of the page.
[[nodiscard]] u64 next_button(const MenuPage& page, u64 from, Direction direction);

/// Gives the ids of the buttons of a page in z-order.
[[nodiscard]] std::vector<u64> page_buttons(const MenuPage& page);

/// The time that a pressed button shows the activated colour set: 0.25 s.
inline constexpr s64 kActivatedTime = kTicksPerSecond / 4;

/// What the player shows.
enum class PlayerMode {
    stopped,  ///< Nothing (after stop, or when the project has no menu and no title).
    menu,     ///< A page of a menu.
    title,    ///< A title (or a title of a playlist).
};

/// The state of the player.
struct PlayerState {
    PlayerMode mode{PlayerMode::stopped};  ///< What the player shows.
    u64 menu{0};                           ///< The menu (mode menu).
    u32 page{0};                           ///< The page of the menu (mode menu).
    u64 selected{0};                       ///< The selected button (mode menu), or 0.
    bool activated{false};                 ///< The selected button shows the activated colours.
    u64 title{0};                          ///< The title (mode title).
    s64 time{0};                           ///< The time in the title or in the menu, in ticks.
    u64 playlist{0};                       ///< The playlist (mode title from a playlist), or 0.
    usize playlist_index{0};               ///< The index of the title in the playlist.
    /// Compares all fields.
    friend bool operator==(const PlayerState&, const PlayerState&) = default;
};

/// A DVD player for the preview: it follows links, runs end actions and timeouts, and keeps the menu history. The
/// project must live longer than the player and must not change while the player runs (make a new player after a
/// change).
class Player {
public:
    /// Keeps the project. The player is stopped.
    explicit Player(const Project& project) noexcept : project_(&project) {}

    /// Runs the first play: its link, else the first menu, else the first title.
    void start();
    /// Gives the state.
    [[nodiscard]] const PlayerState& state() const noexcept { return state_; }
    /// Moves the selection with an arrow key. The selection stays when no button lies in that direction.
    void press(Direction direction);
    /// Selects a button of the page (as a mouse does). It does nothing for an id that is not a button of the page.
    void select(u64 button);
    /// Presses Enter: the button shows the activated colours, and its link runs when the time passes kActivatedTime.
    void activate();
    /// Goes to the menu with the button that leads to the shown menu, or to the title menu (the first menu).
    void menu_key();
    /// Moves the time on. Titles run their end action at their length, menus at their length (unless the end action
    /// is loop, which starts the menu again, or stop, which holds the last frame) or after the timeout without a key.
    /// length is the length of the shown title or menu in ticks; 0 means not known (the end comes from end_of_title()).
    void advance(s64 ticks, s64 length);
    /// Tells the player that the shown title has ended (the preview knows the length of its video).
    void end_of_title();
    /// Follows a link from the shown part.
    void follow(const Link& link);
    /// Gives the script registers r0 to r13. They keep their values until start().
    [[nodiscard]] const std::array<u16, kScriptRegisters>& registers() const noexcept { return registers_; }
    /// Gives a system register (SPRM) as a script reads it. The preview knows s4 (the title number: the titles,
    /// then the playlists, from 1), s7 (the chapter number of the title, from 1) and s8 (the selected button, from 1,
    /// times 1024). The other system registers read 0.
    [[nodiscard]] u16 system_register(u8 number) const;

private:
    /// Runs the commands of a script. A script that ends without a jump shows the last menu page again; a start
    /// script lets its menu show.
    void run_script(u64 script, bool start);
    /// Gives the value of an operand.
    [[nodiscard]] u16 value_of(const Operand& operand) const;
    /// Tells if a condition is true.
    [[nodiscard]] bool holds(const Condition& condition) const;
    /// Shows a page of a menu and selects its first button.
    void show_menu(u64 menu, u32 page);
    /// Plays a title from a time.
    void play_title(u64 title, s64 time);
    /// Gives the menu with a button that links to a menu, or 0.
    [[nodiscard]] u64 parent_of(u64 menu) const;

    const Project* project_;
    PlayerState state_;
    std::vector<u64> history_;  ///< The menus that were shown, the last one at the back.
    s64 idle_{0};               ///< The ticks since the last key in a menu.
    s64 activated_for_{0};      ///< The ticks since Enter, while a button shows the activated colours.
    std::array<u16, kScriptRegisters> registers_{};  ///< The script registers.
    u64 last_menu_{0};                               ///< The last menu page that was shown (the GPRM 0 of the disc).
    u32 last_page_{0};                               ///< The page of last_menu_.
    int depth_{0};                                   ///< The scripts and menus that run inside each other now.
    std::minstd_rand random_{1};                     ///< The random numbers of the scripts (the same on each run).
};

}  // namespace dc::dvd
