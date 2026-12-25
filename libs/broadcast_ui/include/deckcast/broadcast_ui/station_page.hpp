// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base classes of the pages of a station: the channel at the top, the changes and their errors, and the day.

#include <deckcast/app/form.hpp>
#include <deckcast/app/page.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast_ui/channel_clock.hpp>
#include <deckcast/broadcast_ui/state_table.hpp>
#include <deckcast/broadcast_ui/station_fields.hpp>
#include <deckcast/broadcast_ui/station_link.hpp>
#include <deckcast/ui/ui.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::broadcast_ui {

/// What a program gives to all the pages.
struct PageOptions {
    bool hours_24{true};                                         ///< Radio times have 24 hours, or AM and PM.
    broadcast::ChannelKind kind{broadcast::ChannelKind::radio};  ///< The kind of a new channel.
};

/// The base class of a page. It shows the list of the channels, and hides the content while there is no channel.
///
/// The link must live longer than the calls to the page, and stop before the page is destroyed.
class StationPage : public app::Page {
public:
    /// Gives the view on the screen.
    [[nodiscard]] const StationView& view() const noexcept { return view_; }
    /// Looks for changes of other programs and moves the present time. Call it each second for the page on the screen.
    void tick();

    /// Opens the dialog for a channel. A channel with the key 0 is new.
    void edit_channel(broadcast::Channel channel);

protected:
    /// Builds the top of the page in a column.
    StationPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options);

    /// Starts to show the views. Call it at the end of the constructor of the derived class.
    void start();
    /// Shows a new view. The base class calls it only when there is a channel.
    virtual void show_view() = 0;
    /// Shows the parts that change with the time. The default does nothing.
    virtual void show_time(s64 now_ms);
    /// Forgets what the page prepared for a change that failed. The default does nothing.
    virtual void change_failed() {}

    /// Gives the column for the content of the derived class.
    [[nodiscard]] ui::Stack& content() const noexcept { return *content_; }
    /// Gives the row at the top, with the list of the channels on its left.
    [[nodiscard]] ui::Stack& top() const noexcept { return *top_; }
    /// Gives the clock of the channel.
    [[nodiscard]] const ChannelClock& clock() const noexcept { return clock_; }
    /// Gives the link.
    [[nodiscard]] StationLink& link() const noexcept { return link_; }
    /// Gives the options of the program.
    [[nodiscard]] const PageOptions& options() const noexcept { return options_; }

    /// Does a change. The page shows its error.
    void edit(StationLink::Edit change);
    /// Saves a row of the plan.
    template <class Row>
    void save(Row row) {
        edit([row = std::move(row)](Station& station, StationSelection&) -> Result<void> {
            auto saved = station.plans->save(row);
            return saved ? Result<void>{} : Result<void>{saved.error()};
        });
    }
    /// Removes a row of the plan with the rows below it.
    void remove(broadcast::PlanPart part, s64 id);
    /// Gives the function that shows the error of a change.
    [[nodiscard]] StationLink::OnError failed();

    /// Adds a button to a row and gives it.
    static ui::Button& add_button(ui::Stack& row, const char* text, std::function<void()> action,
                                  ui::ButtonKind kind = ui::ButtonKind::secondary);
    /// Adds a row of buttons to a column.
    static ui::Stack& add_row(ui::Stack& column);
    /// Adds a panel with an empty column to a widget, and gives the column.
    static ui::Stack& add_panel(ui::Stack& parent, const char* title, f32 flex);

private:
    /// Shows the channels and hides the content when there is none.
    void show_station(const StationView& view);

    PageOptions options_;
    StationLink& link_;
    StationView view_;
    ChannelClock clock_;
    bool zone_known_{true};
    usize shown_channel_{0};  ///< The place of the channel in the list.

    ui::Stack* top_{nullptr};
    ui::Dropdown* channels_{nullptr};
    ui::Button* change_channel_{nullptr};
    ui::Label* no_channel_{nullptr};
    ui::Stack* content_{nullptr};
};

/// The base class of a page that shows the day of the link.
class DayPage : public StationPage {
protected:
    /// Adds the buttons for the day to the top of the page.
    DayPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options);

    /// Shows the date. A derived class calls it first.
    void show_view() override;

private:
    DateSteps* steps_;
};

}  // namespace dc::broadcast_ui
