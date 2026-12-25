// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/night_link.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue_ui {

namespace {

/// How far ahead the choices go: 60 days.
constexpr s64 ahead_ms = 60LL * 86'400'000;

/// The time after which the view is read again without a change, because nights end and new nights come near.
constexpr s64 refresh_ms = 600'000;

}  // namespace

/// Keeps the store for the worker thread.
NightLink::NightLink(std::unique_ptr<venue::NightStore> store, app::Post post, std::function<s64()> now)
    : Base(std::move(store), std::move(post), std::move(now), refresh_ms) {}

/// Waits here, because the work uses the virtual functions.
NightLink::~NightLink() {
    stop_worker();
}

/// Changes the night on the screen only when the edit is correct.
void NightLink::edit(Edit change) {
    Base::edit([change = std::move(change)](venue::NightStore& store, venue::NightId& shown) -> Result<void> {
        auto night = change(store, shown);
        if (!night) {
            return night.error();
        }
        shown = night.value();
        return {};
    });
}

/// Makes a planned night in the same work.
void NightLink::show(const NightChoice& choice) {
    edit([choice](venue::NightStore& store, venue::NightId) -> Result<venue::NightId> {
        return choice.night != 0 ? Result<venue::NightId>{choice.night} : store.make_night(choice.series, choice.day);
    });
}

/// Compares the names of the entities.
bool NightLink::concerns(const db::Change& change) const {
    return change.module == venue::module && (change.entity == "night" || change.entity == "series");
}

/// Shows the present or the next night when no night is selected, or when a person removed the night.
Result<NightView> NightLink::read(venue::NightStore& store, venue::NightId& shown, s64 now) {
    auto nights = store.nights(now, now + ahead_ms);
    if (!nights) {
        return nights.error();
    }
    auto planned = store.planned_nights(now, now + ahead_ms);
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

    if (shown != 0) {
        auto plan = store.plan(shown);
        if (plan) {
            view.plan = std::move(plan).value();
            return view;
        }
        if (plan.error().code != ErrorCode::not_found) {
            return plan.error();
        }
        shown = 0;
    }
    if (!nights.value().empty()) {
        auto plan = store.plan(nights.value().front().id);
        if (!plan) {
            return plan.error();
        }
        view.plan = std::move(plan).value();
        shown = view.plan.night.id;
    }
    return view;
}

}  // namespace dc::venue_ui
