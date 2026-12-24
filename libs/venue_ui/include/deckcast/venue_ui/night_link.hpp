// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link of the screens to the shared database. It reads and writes on a worker thread, so that a slow network does
/// not stop the window.

#include <deckcast/app/page.hpp>
#include <deckcast/base/background_worker.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/venue/night_store.hpp>

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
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

/// All that a screen of a night shows.
struct NightView {
    venue::NightPlan plan;             ///< The plan. The ID of the night is 0 when there is no night.
    std::vector<NightChoice> choices;  ///< The nights that are not over, in the order of their start.
};

/// Reads the plan of one night, looks for changes of other programs, and does the changes of this program in the
/// order of the calls.
///
/// Call all the functions on the UI thread. The link also calls its functions there.
class NightLink final : private BackgroundWorker {
public:
    /// A change of the store. It runs on the worker thread, thus it must not use the window. It gets the ID of the
    /// night on the screen, and can give the ID of a different night to show.
    using Edit = std::function<Result<venue::NightId>(venue::NightStore&, venue::NightId)>;

    /// Uses a store that no other part of the program uses. now gives the present time in milliseconds since 1970.
    NightLink(std::unique_ptr<venue::NightStore> store, app::Post post, std::function<s64()> now);
    /// Waits for the worker thread.
    ~NightLink();

    /// Adds a function that gets each new view. The first view is that of the present or the next night.
    void on_view(std::function<void(const NightView&)> fn) { on_view_.push_back(std::move(fn)); }
    /// Sets the function that gets the error of an edit.
    void on_error(std::function<void(const Error&)> fn) { on_error_ = std::move(fn); }
    /// Sets the function that gets the state of the connection: a text when it is lost, and an empty text when it is
    /// back.
    void on_connection(std::function<void(const std::string&)> fn) { on_connection_ = std::move(fn); }

    /// Looks for changes. Call it each second. It does nothing while the worker thread has work.
    void poll();
    /// Does a change, then reads the view again.
    void edit(Edit change);
    /// Shows a night. A planned night is made first.
    void show(const NightChoice& choice);

    /// Tells if the worker thread has work.
    [[nodiscard]] bool busy() const noexcept { return busy_; }

    using BackgroundWorker::wait_for_worker;

private:
    /// The result of one piece of work.
    struct Outcome {
        std::optional<NightView> view;    ///< The new view, when it changed.
        std::optional<Error> edit_error;  ///< The error of the edit.
        std::optional<Error> read_error;  ///< The error of the read.
    };

    /// Starts the first edit of the queue.
    void start_next();
    /// Starts one piece of work. An empty edit only looks for changes.
    void start(Edit change);
    /// Gives the result to the functions, then starts the next edit.
    void finish(const Outcome& outcome);

    // These functions run on the worker thread. Only they use store_, reader_, shown_, read_ms_ and stale_.

    /// Does an edit, looks for changes, and reads the view when something changed.
    [[nodiscard]] Outcome work(const Edit& change);
    /// Tells if the view must be read again.
    [[nodiscard]] Result<bool> find_changes();
    /// Reads the choices and the plan.
    [[nodiscard]] Result<NightView> read();

    app::Post post_;
    std::function<s64()> now_;
    std::vector<std::function<void(const NightView&)>> on_view_;
    std::function<void(const Error&)> on_error_;
    std::function<void(const std::string&)> on_connection_;
    std::deque<Edit> queue_;
    bool busy_{false};
    bool lost_{false};
    std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};  ///< Tells a posted function that the link exists.

    std::unique_ptr<venue::NightStore> store_;
    std::optional<db::ChangeReader> reader_;
    venue::NightId shown_{0};
    s64 read_ms_{0};    ///< The time of the last read.
    bool stale_{true};  ///< The view must be read again.
};

}  // namespace dc::venue_ui
