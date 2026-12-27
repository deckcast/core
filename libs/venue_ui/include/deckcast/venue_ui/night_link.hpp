// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link of the screens to the shared database. It reads and writes on a worker thread, so that a slow network does
/// not stop the window.

#include <deckcast/app/page.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/store_link.hpp>
#include <deckcast/venue/night_store.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dc::venue_ui {

/// A night that a person can select: a night in the store, or a planned night of a series.
struct NightChoice {
    venue::NightId night{0};    ///< The night, or 0 when it is not made yet.
    venue::SeriesId series{0};  ///< The series of a night that is not made yet.
    s64 day{0};                 ///< The local date of a night that is not made yet.
    std::string title;          ///< The title.
    s64 starts_ms{0};           ///< The start.
};

/// How long before its start a night is ready: one hour. A planned night of a series is made at this time.
inline constexpr s64 night_ready_ms = 3'600'000;

/// All that a screen of a night shows.
struct NightView {
    venue::NightPlan plan;             ///< The plan. The ID of the night is 0 when there is no night.
    std::vector<NightChoice> choices;  ///< The nights that are not over, in the order of their start.
    venue::Night next;                 ///< The present or the next night in the store. The ID is 0 when there is none.

    /// Gives the night that guests can use at a time, or nullptr. It starts one hour before the doors open, so that the
    /// staff can try the guest page. It does not depend on the night that the screen shows.
    [[nodiscard]] const venue::Night* tonight(s64 now_ms) const noexcept;
};

/// Reads the plan of one night, looks for changes of other programs, and does the changes of this program in the
/// order of the calls. The first view is that of the present or the next night.
class NightLink final : public db::StoreLink<venue::NightStore, venue::NightId, NightView> {
    using Base = db::StoreLink<venue::NightStore, venue::NightId, NightView>;

public:
    /// A change of the store. It runs on the worker thread, thus it must not use the window. It gets the ID of the
    /// night on the screen, and can give the ID of a different night to show.
    using Edit = std::function<Result<venue::NightId>(venue::NightStore&, venue::NightId)>;

    /// Uses a store that no other part of the program uses. now gives the present time in milliseconds since 1970.
    NightLink(std::unique_ptr<venue::NightStore> store, app::Post post, std::function<s64()> now);
    /// Waits for the worker thread.
    ~NightLink();

    /// Does a change, then reads the view again.
    void edit(Edit change);
    /// Shows a night. A planned night is made first.
    void show(const NightChoice& choice);

protected:
    /// Gives the connection of the store.
    [[nodiscard]] db::Connection& connection_of(venue::NightStore& store) override { return store.connection(); }
    /// Gives true for a night and a series.
    [[nodiscard]] bool concerns(const db::Change& change) const override;
    /// Reads the choices and the plan.
    [[nodiscard]] Result<NightView> read(venue::NightStore& store, venue::NightId& shown, s64 now_ms) override;
};

}  // namespace dc::venue_ui
