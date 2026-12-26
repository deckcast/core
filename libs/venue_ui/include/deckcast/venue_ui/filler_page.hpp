// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page of the filler music: what plays between the singers, and its rules. Floor and Vox show the same page.

#include <deckcast/app/page.hpp>
#include <deckcast/base/settings_map.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/venue/mix_player.hpp>
#include <deckcast/venue/song_source.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace dc::venue_ui {

/// All the settings of the filler music.
struct FillerOptions {
    bool on{true};                ///< The filler music is on.
    venue::FillerSettings times;  ///< When it plays.
    venue::SongLimits limits;     ///< Which songs it plays.
    s64 lower_db{12};             ///< How much lower it is while the host talks, in decibels.
    s64 come_back_ms{2000};       ///< The time after the host talks, before the normal sound.

    /// Connects the settings to the settings of a program, below "filler".
    void bind(SettingsMap& map);
};

/// What the filler does now.
struct FillerView {
    std::optional<venue::PoolSong> song;  ///< The song that plays, or nothing.
    s64 rest_ms{0};                       ///< The time until the end of the song.
    venue::FillerState state;             ///< The state from venue::filler_state().
    std::string next_singer;              ///< The next singer and the song, or an empty text.
    usize pool_songs{0};                  ///< The number of songs in the pool.
};

/// Gives one sentence on the state of the filler, for example "No filler, because a singer has the stage."
[[nodiscard]] std::string filler_text(const FillerView& view, const FillerOptions& options);

/// The page of the filler music. The program plays the music, and calls show() each second and after each change.
class FillerPage final : public app::Page {
public:
    /// What the page asks the program to do.
    struct Actions {
        std::function<void()> skip;                      ///< Changes to the next filler song.
        std::function<void(const FillerOptions&)> save;  ///< Uses and saves the new settings.
    };

    /// Builds the page in a column with the present settings.
    FillerPage(ui::Root& root, ui::Stack& column, app::Post post, FillerOptions options, Actions actions);

    /// Shows what the filler does now.
    void show(const FillerView& view);

    /// Gives the settings on the page.
    [[nodiscard]] const FillerOptions& options() const noexcept { return options_; }

private:
    /// Builds the panel with the state and the buttons.
    void build_state(ui::Stack& column);
    /// Builds the panels with the settings.
    void build_settings(ui::Stack& row);
    /// Shows the state again, for example after a change of a setting.
    void refresh();

    FillerOptions options_;
    Actions actions_;
    FillerView view_;
    ui::Label* status_{nullptr};
    ui::Label* song_{nullptr};
    ui::Label* next_{nullptr};
    ui::Button* on_button_{nullptr};
    ui::Button* skip_button_{nullptr};
    bool told_host_{false};  ///< The notice for the host is on the screen.
};

}  // namespace dc::venue_ui
