// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_link.hpp>

#include <algorithm>

namespace dc::venue_ui {

namespace {

/// How far ahead the choices go: 60 days.
constexpr s64 ahead_ms = 60LL * 86'400'000;

/// The time after which the view is read again without a change, because nights end and new nights come near.
constexpr s64 refresh_ms = 600'000;

}  // namespace

/// Keeps the store for the worker thread.
NightLink::NightLink(std::unique_ptr<venue::NightStore> store, app::Post post, std::function<s64()> now)
    : post_(std::move(post)), now_(std::move(now)), store_(std::move(store)) {}

/// Waits here, because the work uses the members.
NightLink::~NightLink() {
    stop_worker();
}

/// Drops a poll when there is work, because each piece of work also looks for changes.
void NightLink::poll() {
    if (!busy_) {
        start({});
    }
}

/// Keeps the order of the edits.
void NightLink::edit(Edit change) {
    queue_.push_back(std::move(change));
    if (!busy_) {
        start_next();
    }
}

/// Makes a planned night in the same work.
void NightLink::show(const NightChoice& choice) {
    edit([choice](venue::NightStore& store, venue::NightId) -> Result<venue::NightId> {
        return choice.night != 0 ? Result<venue::NightId>{choice.night} : store.make_night(choice.series, choice.day);
    });
}

/// Takes the edit from the queue first, because start() can finish immediately in a test.
void NightLink::start_next() {
    if (queue_.empty()) {
        return;
    }
    Edit next = std::move(queue_.front());
    queue_.pop_front();
    start(std::move(next));
}

/// Posts the result to the UI thread. The link can be destroyed before the window runs the function.
void NightLink::start(Edit change) {
    busy_ = true;
    run_worker([this, change = std::move(change), alive = std::weak_ptr<bool>(alive_)] {
        auto outcome = std::make_shared<Outcome>(work(change));
        post_([this, alive, outcome] {
            if (!alive.expired()) {
                finish(*outcome);
            }
        });
    });
}

/// Tells a lost connection one time, and not at each poll.
void NightLink::finish(const Outcome& outcome) {
    busy_ = false;
    if (outcome.read_error.has_value() != lost_) {
        lost_ = outcome.read_error.has_value();
        if (on_connection_) {
            on_connection_(lost_ ? outcome.read_error->message : std::string());
        }
    }
    if (outcome.view) {
        for (const auto& fn : on_view_) {
            fn(*outcome.view);
        }
    }
    if (outcome.edit_error && on_error_) {
        on_error_(*outcome.edit_error);
    }
    if (!busy_) {
        start_next();
    }
}

/// Reads the view after an edit that failed too, because a different program was possibly first.
NightLink::Outcome NightLink::work(const Edit& change) {
    Outcome outcome;
    if (change) {
        auto night = change(*store_, shown_);
        if (night) {
            shown_ = night.value();
        } else {
            outcome.edit_error = night.error();
        }
        stale_ = true;
    }
    if (auto changed = find_changes(); !changed) {
        outcome.read_error = changed.error();
        return outcome;
    } else if (!changed.value()) {
        return outcome;
    }
    auto view = read();
    if (view) {
        outcome.view = std::move(view).value();
        stale_ = false;
        read_ms_ = now_();
    } else {
        outcome.read_error = view.error();
    }
    return outcome;
}

/// Finds the end of the change log before the first read, so that no change is lost between the two.
Result<bool> NightLink::find_changes() {
    if (!reader_) {
        auto last = db::latest_change_id(store_->connection());
        if (!last) {
            return last.error();
        }
        reader_.emplace(last.value());
        return true;
    }
    auto batch = reader_->poll(store_->connection());
    if (!batch) {
        return batch.error();
    }
    stale_ = stale_ || batch.value().reload || now_() - read_ms_ >= refresh_ms ||
             std::ranges::any_of(batch.value().changes, [](const db::Change& c) {
                 return c.module == venue::module && (c.entity == "night" || c.entity == "series");
             });
    return stale_;
}

/// Shows the present or the next night when no night is selected, or when a person removed the night.
Result<NightView> NightLink::read() {
    const s64 now = now_();
    auto nights = store_->nights(now, now + ahead_ms);
    if (!nights) {
        return nights.error();
    }
    auto planned = store_->planned_nights(now, now + ahead_ms);
    if (!planned) {
        return planned.error();
    }
    NightView view;
    for (const venue::Night& n : nights.value()) {
        view.choices.push_back({n.id, 0, 0, n.title, n.starts_ms});
    }
    for (const venue::PlannedNight& p : planned.value()) {
        view.choices.push_back({0, p.series, p.day, p.night.title, p.night.starts_ms});
    }
    std::ranges::stable_sort(view.choices, {}, &NightChoice::starts_ms);

    if (shown_ != 0) {
        auto plan = store_->plan(shown_);
        if (plan) {
            view.plan = std::move(plan).value();
            return view;
        }
        if (plan.error().code != ErrorCode::not_found) {
            return plan.error();
        }
        shown_ = 0;
    }
    if (!nights.value().empty()) {
        auto plan = store_->plan(nights.value().front().id);
        if (!plan) {
            return plan.error();
        }
        view.plan = std::move(plan).value();
        shown_ = view.plan.night.id;
    }
    return view;
}

}  // namespace dc::venue_ui
