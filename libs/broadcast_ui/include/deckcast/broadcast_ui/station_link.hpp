// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link of the screens to the plans and the day logs of the channels. One link serves all the pages of a window. It
/// reads and writes on a worker thread, so that a slow network does not stop the window.

#include <deckcast/app/page.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/day_log.hpp>
#include <deckcast/broadcast/plan_store.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast/schedule.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/db/store_link.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace dc::broadcast_ui {

/// The library of a program as the rundown needs it. It does not change: a program makes a new one after a change.
using Library = std::shared_ptr<const std::vector<broadcast::MediaItem>>;

/// The stores of a station.
struct Station {
    std::unique_ptr<broadcast::PlanStore> plans;  ///< The plans of the channels.
    std::unique_ptr<broadcast::DayLog> log;       ///< The rundowns and the as-run logs. Its connection has the changes.

    /// Opens both stores in one database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<Station>> open(const db::Config& config, std::string_view origin);
};

/// The channel and the day that the screens show.
struct StationSelection {
    broadcast::ChannelId channel{0};                  ///< The channel, or 0 for the first one.
    std::optional<s64> day;                           ///< The local date in days since 1970. No value is today.
    std::vector<broadcast::RundownProblem> problems;  ///< The problems of the last change of the rundown.
};

/// All that the screens of a station show.
struct StationView {
    std::vector<broadcast::Channel> channels;         ///< All the channels.
    broadcast::ChannelPlan plan;                      ///< The plan of the channel. Its key is 0 when there is none.
    bool zone_known{true};                            ///< This computer knows the time zone of the channel.
    s64 day{0};                                       ///< The local date of the rundown and the log.
    s64 from_ms{0};                                   ///< The start of the day, UTC.
    s64 to_ms{0};                                     ///< The end of the day, UTC.
    std::vector<broadcast::RundownItem> rundown;      ///< The items that start on the day.
    std::vector<broadcast::RundownProblem> problems;  ///< The problems of the last change of the rundown.
    std::vector<broadcast::AsRunEntry> as_run;        ///< The entries of the log that start on the day.

    /// Tells if there is a channel.
    [[nodiscard]] bool has_channel() const noexcept { return plan.channel.id != 0; }
    /// Gives a clockwheel, or nullptr.
    [[nodiscard]] const broadcast::Clockwheel* clockwheel(broadcast::ClockwheelId id) const noexcept;
    /// Gives a show, or nullptr.
    [[nodiscard]] const broadcast::Show* show(broadcast::ShowId id) const noexcept;
};

/// Changes the items of a rundown. It gives the index of the first item that needs a new time.
using RundownChange = std::function<Result<usize>(std::vector<broadcast::RundownItem>&)>;

/// Reads the view of one channel and one day, looks for changes of other programs, and does the changes of this program
/// in the order of the calls. Destroy the link before the pages.
class StationLink final : public db::StoreLink<Station, StationSelection, StationView> {
    using Base = db::StoreLink<Station, StationSelection, StationView>;

public:
    /// Uses stores that no other part of the program uses. now gives the present time in milliseconds since 1970.
    /// library gives the library of the program, or nullptr. Any thread can call both.
    StationLink(std::unique_ptr<Station> station, app::Post post, std::function<s64()> now,
                std::function<Library()> library);
    /// Waits for the worker thread.
    ~StationLink();

    /// Shows a channel.
    void show_channel(broadcast::ChannelId channel);
    /// Shows a local date, or today when there is no value.
    void show_day(std::optional<s64> day);

    /// Makes the rundown of the day on the screen. On the present day, the hours that started do not change.
    void make_rundown(OnError failed);
    /// Changes the rundown of the day on the screen, gives the items after the change new times, and saves it.
    void edit_rundown(RundownChange change, OnError failed);

    /// Gives the library of the program, or an empty library.
    [[nodiscard]] Library library() const;
    /// Gives the present time.
    [[nodiscard]] s64 now() const { return now_(); }

protected:
    /// Gives the connection of the log.
    [[nodiscard]] db::Connection& connection_of(Station& station) override { return station.log->connection(); }
    /// Gives true for a channel, a rundown and a log.
    [[nodiscard]] bool concerns(const db::Change& change) const override;
    /// Reads the plan and the day.
    [[nodiscard]] Result<StationView> read(Station& station, StationSelection& selection, s64 now_ms) override;

private:
    std::function<s64()> now_;
    std::function<Library()> library_;
};

}  // namespace dc::broadcast_ui
