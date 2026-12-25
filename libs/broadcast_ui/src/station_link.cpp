// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/station_link.hpp>

#include <deckcast/base/time_zone.hpp>
#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/broadcast/rundown_edit.hpp>
#include <deckcast/broadcast_ui/channel_clock.hpp>

#include <algorithm>
#include <utility>

namespace dc::broadcast_ui {

using broadcast::RundownItem;
using broadcast::RundownProblem;
using broadcast::RundownProblemKind;

namespace {

/// The time after which the view is read again without a change, because the present day changes at midnight.
constexpr s64 refresh_ms = 60'000;

constexpr s64 hour_ms = 3'600'000;

/// Finds a row by its key, or gives nullptr.
template <class Row>
const Row* find_row(const std::vector<Row>& rows, s64 id) noexcept {
    const auto found = std::ranges::find(rows, id, &Row::id);
    return found == rows.end() ? nullptr : &*found;
}

/// One day of a channel, for a change of its rundown on the worker thread.
class RundownDay {
public:
    /// Reads the plan of the selected channel and finds the times of the day.
    [[nodiscard]] static Result<RundownDay> open(Station& station, const StationSelection& selection, s64 now_ms) {
        auto plan = station.plans->plan(selection.channel);
        if (!plan) {
            return plan.error();
        }
        return RundownDay(station, std::move(plan).value(), selection.day, now_ms);
    }

    /// Gives the items that start in a time.
    [[nodiscard]] Result<std::vector<RundownItem>> items(s64 from, s64 to) const {
        return station_.log->rundown(plan.channel.id, from, to);
    }

    /// Gives new times to the items from an index, and saves the time from a start to the end of the day. A first item
    /// that is soft starts at first_ms. The songs that have no time become problems.
    [[nodiscard]] Result<void> save(std::vector<RundownItem> all, usize first, s64 from, s64 first_ms,
                                    const Library& library, std::vector<RundownProblem>& problems) const {
        // The rundown of the next day can start only after the last item of this one.
        const auto next = items(to_ms, to_ms + hour_ms);
        if (!next) {
            return next.error();
        }
        const bool hard_end = !next.value().empty();
        auto done = broadcast::retime(std::move(all), first, plan.rules.rate, *library,
                                      {first_ms, hard_end ? next.value().front().starts_ms : to_ms, hard_end});
        if (!done) {
            return done.error();
        }
        for (const RundownItem& item : done.value().left_out) {
            problems.push_back({RundownProblemKind::no_time, item.starts_ms, item.starts_ms, item.title});
        }
        return station_.log->save(plan.channel.id, {from, to_ms, std::move(done.value().items), {}});
    }

    broadcast::ChannelPlan plan;  ///< The plan of the channel.
    s64 from_ms;                  ///< The start of the day.
    s64 to_ms;                    ///< The end of the day.

private:
    /// Finds the start and the end of the day.
    RundownDay(Station& station, broadcast::ChannelPlan channel_plan, std::optional<s64> selected, s64 now_ms)
        : plan(std::move(channel_plan)), station_(station) {
        const ChannelClock clock(plan.channel, plan.rules.rate);
        const s64 day = selected.value_or(clock.day(now_ms));
        from_ms = clock.day_start(day);
        to_ms = clock.day_start(day + 1);
    }

    Station& station_;
};

/// Records the plays before a time, for the separation rules. The plan is there also when the program did not run.
Result<void> record_plays(broadcast::RundownMaker& maker, const RundownDay& day, s64 before_ms) {
    const s64 longest = std::max(hour_ms, day.plan.rules.separation.longest_ms());
    const auto items = day.items(before_ms - longest, before_ms);
    if (!items) {
        return items.error();
    }
    maker.record(items.value());
    return {};
}

}  // namespace

/// The two stores need two connections, because each one owns its connection.
Result<std::unique_ptr<Station>> Station::open(const db::Config& config, std::string_view origin) {
    auto plans = broadcast::LocalPlanStore::open(config, origin);
    if (!plans) {
        return plans.error();
    }
    auto log = broadcast::DayLog::open(config, origin);
    if (!log) {
        return log.error();
    }
    auto station = std::make_unique<Station>();
    station->plans = std::move(plans).value();
    station->log = std::move(log).value();
    return station;
}

/// Looks in the plan.
const broadcast::Clockwheel* StationView::clockwheel(broadcast::ClockwheelId id) const noexcept {
    return find_row(plan.clockwheels, id);
}

/// Looks in the plan.
const broadcast::Show* StationView::show(broadcast::ShowId id) const noexcept {
    return find_row(plan.shows, id);
}

/// Keeps the stores for the worker thread.
StationLink::StationLink(std::unique_ptr<Station> station, app::Post post, std::function<s64()> now,
                         std::function<Library()> library)
    : Base(std::move(station), std::move(post), now, refresh_ms), now_(std::move(now)), library_(std::move(library)) {}

/// Waits here, because the work uses the virtual functions.
StationLink::~StationLink() {
    stop_worker();
}

/// The problems are those of the old channel.
void StationLink::show_channel(broadcast::ChannelId channel) {
    edit([channel](Station&, StationSelection& selection) -> Result<void> {
        selection.channel = channel;
        selection.problems.clear();
        return {};
    });
}

/// The problems are those of the old day.
void StationLink::show_day(std::optional<s64> day) {
    edit([day](Station&, StationSelection& selection) -> Result<void> {
        selection.day = day;
        selection.problems.clear();
        return {};
    });
}

/// Starts at the next full hour when the present hour has a plan. The maker continues after the last item.
void StationLink::make_rundown(OnError failed) {
    edit(
        [this](Station& station, StationSelection& selection) -> Result<void> {
            const s64 now = now_();
            auto day = RundownDay::open(station, selection, now);
            if (!day) {
                return day.error();
            }
            const RundownDay& d = day.value();
            if (d.to_ms <= now) {
                return fail(ErrorCode::invalid_argument, "This day is over.");
            }
            s64 from = d.from_ms;
            if (from <= now) {
                const app::WallClock wall(ChannelClock(d.plan.channel, d.plan.rules.rate).zone());
                const s64 next_hour = wall.next_hour(now + 1);
                const auto present = d.items(d.from_ms, next_hour);
                if (!present) {
                    return present.error();
                }
                const bool planned = !present.value().empty() && present.value().back().ends_ms > now;
                from = planned ? next_hour : next_hour - hour_ms;
            }
            if (from >= d.to_ms) {
                return fail(ErrorCode::invalid_argument, "No full hour of this day is left.");
            }
            const Library media = library();
            broadcast::RundownMaker maker(d.plan, *media);
            if (auto recorded = record_plays(maker, d, from); !recorded) {
                return recorded;
            }
            auto made = maker.make(from, d.to_ms);
            if (!made) {
                return made.error();
            }
            auto problems = std::move(made.value().problems);
            auto items = std::move(made.value().items);
            const usize last = items.size();
            if (auto saved = d.save(std::move(items), last, from, from, media, problems); !saved) {
                return saved;
            }
            selection.problems = std::move(problems);
            return {};
        },
        std::move(failed));
}

/// Reads the items again, because a different program can have changed them.
void StationLink::edit_rundown(RundownChange change, OnError failed) {
    edit(
        [this, change = std::move(change)](Station& station, StationSelection& selection) -> Result<void> {
            auto day = RundownDay::open(station, selection, now_());
            if (!day) {
                return day.error();
            }
            const RundownDay& d = day.value();
            auto items = d.items(d.from_ms, d.to_ms);
            if (!items) {
                return items.error();
            }
            const s64 now = now_();
            const s64 empty_start = now < d.to_ms ? std::max(d.from_ms, now) : d.from_ms;
            const s64 first_ms = items.value().empty() ? empty_start : items.value().front().starts_ms;
            const auto first = change(items.value());
            if (!first) {
                return first.error();
            }
            std::vector<RundownProblem> problems;
            if (auto saved = d.save(std::move(items).value(), first.value(), d.from_ms, first_ms, library(), problems);
                !saved) {
                return saved;
            }
            selection.problems = std::move(problems);
            return {};
        },
        std::move(failed));
}

/// A program without a library gives no function.
Library StationLink::library() const {
    Library media = library_ ? library_() : nullptr;
    return media ? media : std::make_shared<const std::vector<broadcast::MediaItem>>();
}

/// Compares the names of the entities.
bool StationLink::concerns(const db::Change& change) const {
    return change.module == broadcast::module &&
           (change.entity == "channel" || change.entity == "rundown" || change.entity == "as_run");
}

/// Shows the first channel when no channel is selected, or when a person removed the channel.
Result<StationView> StationLink::read(Station& station, StationSelection& selection, s64 now_ms) {
    StationView view;
    auto channels = station.plans->channels();
    if (!channels) {
        return channels.error();
    }
    view.channels = std::move(channels).value();
    if (view.channels.empty()) {
        selection = {};
        return view;
    }
    if (find_row(view.channels, selection.channel) == nullptr) {
        selection = {.channel = view.channels.front().id, .day = {}, .problems = {}};
    }
    auto day = RundownDay::open(station, selection, now_ms);
    if (!day) {
        return day.error();
    }
    view.plan = std::move(day.value().plan);
    view.zone_known = TimeZone::find(view.plan.channel.time_zone).ok();
    view.from_ms = day.value().from_ms;
    view.to_ms = day.value().to_ms;
    view.day = ChannelClock(view.plan.channel, view.plan.rules.rate).day(view.from_ms);
    auto rundown = station.log->rundown(selection.channel, view.from_ms, view.to_ms);
    if (!rundown) {
        return rundown.error();
    }
    view.rundown = std::move(rundown).value();
    auto as_run = station.log->as_run(selection.channel, view.from_ms, view.to_ms);
    if (!as_run) {
        return as_run.error();
    }
    view.as_run = std::move(as_run).value();
    view.problems = selection.problems;
    return view;
}

}  // namespace dc::broadcast_ui
