// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page of the night: the time line, the fixed moments and the handover. Floor and Vox show the same page.

#include <deckcast/app/form.hpp>
#include <deckcast/app/page.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/venue/night.hpp>
#include <deckcast/venue_ui/night_link.hpp>
#include <deckcast/venue_ui/night_text.hpp>
#include <deckcast/venue_ui/night_timeline.hpp>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dc::venue_ui {

/// What a person can do now about the change to the other program.
struct HandoverStatus {
    /// The action of the main button.
    enum class Action : u8 {
        none,       ///< There is no block of a different program.
        hand_over,  ///< This program has the room and can give it away.
        take_over,  ///< The other program has the room, and this program can take it.
    };
    Action action{Action::none};  ///< The action.
    venue::BlockId from{0};       ///< The block that stops.
    venue::BlockId to{0};         ///< The block that starts.
    venue::HandoverId open{0};    ///< The open handover, or 0.
    std::string text;             ///< One sentence for the person.
    std::string button;           ///< The text of the main button. Empty when there is no action.
};

/// Finds what a person can do in one program, for example "vox". The page and a hot key of the program can use it.
[[nodiscard]] HandoverStatus handover_status(const venue::NightPlan& plan, s64 now_ms, std::string_view app);

/// Gives the change of the store for the main button. start and first_item are for the action hand_over.
[[nodiscard]] NightLink::Edit handover_edit(const HandoverStatus& status, venue::HandoverStart start,
                                            std::string first_item, s64 now_ms);

/// The page of the night.
///
/// The program calls tick() each second. It plays its own sound: it reads the open handover in the function of
/// link().on_view(), fades, and sends HandoverEvent::release or HandoverEvent::start with link().edit().
class NightPage final : public app::Page {
public:
    /// What the program gives to the page.
    struct Options {
        std::string app;           ///< The name of the program in the plan, for example "vox".
        VenueClock clock{};        ///< The clock of the venue.
        std::function<s64()> now;  ///< Gives the present time in milliseconds since 1970. Any thread can call it.
    };

    /// Builds the page in a column. The store must be for this page only.
    NightPage(ui::Root& root, ui::Stack& column, app::Post post, std::unique_ptr<venue::NightStore> store,
              Options options);

    /// Looks for changes of other programs and moves the present time.
    void tick();

    /// Gives the link to the database, for the changes of the program.
    [[nodiscard]] NightLink& link() noexcept { return link_; }
    /// Gives the view on the screen.
    [[nodiscard]] const NightView& view() const noexcept { return view_; }

    /// Opens the dialog for a night. A night with the ID 0 is new.
    void edit_night(venue::Night night);
    /// Opens the dialog for a block. A block with the ID 0 is new.
    void edit_block(venue::NightBlock block);
    /// Opens the dialog for a moment. A moment with the ID 0 is new.
    void edit_moment(venue::NightMoment moment);
    /// Opens the dialog that repeats the night.
    void edit_repeat();

private:
    /// Builds the panel with the time line and its buttons.
    void build_head(ui::Stack& column);
    /// Builds the panel with the moments.
    void build_moments(ui::Stack& row);
    /// Builds the panel with the handover.
    void build_handover(ui::Stack& row);

    /// Shows a new view.
    void show_view(const NightView& view);
    /// Shows the parts that change with the time.
    void show_time();
    /// Does the main action of the handover panel.
    void do_handover();
    /// Opens a dialog in the window.
    void open(std::unique_ptr<app::FormDialog> dialog);
    /// Gives a new block that starts at the end of the last one.
    [[nodiscard]] venue::NightBlock new_block() const;

    Options options_;
    NightView view_;
    std::string problem_;  ///< The problem of the plan that the notice shows.

    ui::Dropdown* nights_{nullptr};
    NightTimeline* timeline_{nullptr};
    ui::Label* status_{nullptr};
    std::vector<ui::Button*> night_buttons_;  ///< The buttons that need a night.
    ui::Table* moments_{nullptr};
    std::shared_ptr<ui::StringTableModel> moment_rows_;
    ui::Label* handover_text_{nullptr};
    ui::Dropdown* handover_start_{nullptr};
    ui::TextField* first_item_{nullptr};
    ui::Button* handover_button_{nullptr};
    ui::Button* cancel_button_{nullptr};

    NightLink link_;  ///< The last member, so that it stops first.
};

}  // namespace dc::venue_ui
