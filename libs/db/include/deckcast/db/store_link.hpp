// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link of a window to a store in a database. It reads and writes on a worker thread, so that a slow network does
/// not stop the window. The kits derive a link for their own stores and screens.

#include <deckcast/base/background_worker.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/connection.hpp>

#include <algorithm>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::db {

/// Reads a view of a store, looks for changes of other programs, and does the changes of this program in the order of
/// the calls.
///
/// Store is the store. Selection tells which rows the view has, for example the key of a channel. View is all that the
/// screens show. A derived class writes the three virtual functions, and calls stop_worker() in its destructor.
///
/// Call all the public functions on the UI thread. The link also calls its functions there.
template <class Store, class Selection, class View>
class StoreLink : private BackgroundWorker {
public:
    /// Runs a function on the UI thread later.
    using Post = std::function<void(std::function<void()>)>;
    /// A change of the store or of the selection. It runs on the worker thread, thus it must not use the window. When
    /// it gives an error, the selection does not change.
    using Edit = std::function<Result<void>(Store&, Selection&)>;
    /// Gets an error on the UI thread.
    using OnError = std::function<void(const Error&)>;

    /// Adds a function that gets each new view.
    void on_view(std::function<void(const View&)> fn) { on_view_.push_back(std::move(fn)); }
    /// Sets the function that gets the error of an edit that has no function of its own.
    void on_error(OnError fn) { on_error_ = std::move(fn); }
    /// Adds a function that gets the state of the connection: a text when it is lost, and an empty text when it is
    /// back.
    void on_connection(std::function<void(const std::string&)> fn) { on_connection_.push_back(std::move(fn)); }

    /// Looks for changes. Call it each second. It does nothing while the worker thread has work, because each piece of
    /// work also looks for changes.
    void poll() {
        if (!busy_) {
            start({});
        }
    }

    /// Does a change, then reads the view again. failed gets the error of this change.
    void edit(Edit change, OnError failed = {}) {
        queue_.push_back({std::move(change), std::move(failed)});
        if (!busy_) {
            start_next();
        }
    }

    /// Tells if the worker thread has work.
    [[nodiscard]] bool busy() const noexcept { return busy_; }

    using BackgroundWorker::wait_for_worker;

protected:
    /// Uses a store that no other part of the program uses. now gives the present time in milliseconds since 1970, and
    /// must be safe on any thread. The view is read again after refresh_ms without a change.
    StoreLink(std::unique_ptr<Store> store, Post post, std::function<s64()> now, s64 refresh_ms)
        : post_(std::move(post)), now_(std::move(now)), refresh_ms_(refresh_ms), store_(std::move(store)) {}
    /// Frees the link. The derived class stopped the worker thread before.
    ~StoreLink() = default;

    using BackgroundWorker::stop_worker;

    // The link calls these functions on the worker thread.

    /// Gives the connection that has the change log.
    [[nodiscard]] virtual Connection& connection_of(Store& store) = 0;
    /// Tells if a change of the log can change the view.
    [[nodiscard]] virtual bool concerns(const Change& change) const = 0;
    /// Reads the view. It can change a selection that is no longer correct.
    [[nodiscard]] virtual Result<View> read(Store& store, Selection& selection, s64 now_ms) = 0;

private:
    /// A change that waits.
    struct Waiting {
        Edit change;
        OnError failed;
    };
    /// The result of one piece of work.
    struct Outcome {
        std::optional<View> view;         ///< The new view, when it changed.
        std::optional<Error> edit_error;  ///< The error of the edit.
        std::optional<Error> read_error;  ///< The error of the read.
    };

    /// Starts the first edit of the queue. It takes the edit from the queue first, because start() can finish
    /// immediately in a test.
    void start_next() {
        if (!queue_.empty()) {
            Waiting next = std::move(queue_.front());
            queue_.pop_front();
            start(std::move(next));
        }
    }

    /// Starts one piece of work. An empty edit only looks for changes. The link can be destroyed before the window runs
    /// the posted function.
    void start(Waiting next) {
        busy_ = true;
        run_worker([this, next = std::move(next), alive = std::weak_ptr<bool>(alive_)] {
            auto outcome = std::make_shared<Outcome>(work(next.change));
            post_([this, alive, outcome, failed = next.failed] {
                if (!alive.expired()) {
                    finish(*outcome, failed);
                }
            });
        });
    }

    /// Gives the result to the functions, then starts the next edit. It tells a lost connection one time, and not at
    /// each poll.
    void finish(const Outcome& outcome, const OnError& failed) {
        busy_ = false;
        if (outcome.read_error.has_value() != lost_) {
            lost_ = outcome.read_error.has_value();
            for (const auto& fn : on_connection_) {
                fn(lost_ ? outcome.read_error->message : std::string());
            }
        }
        if (outcome.view) {
            for (const auto& fn : on_view_) {
                fn(*outcome.view);
            }
        }
        if (const OnError& tell = failed ? failed : on_error_; outcome.edit_error && tell) {
            tell(*outcome.edit_error);
        }
        if (!busy_) {
            start_next();
        }
    }

    // These functions run on the worker thread. Only they use the members below store_.

    /// Does an edit, looks for changes, and reads the view when something changed. It reads the view after an edit that
    /// failed too, because a different program was possibly first.
    [[nodiscard]] Outcome work(const Edit& change) {
        Outcome outcome;
        if (change) {
            Selection selection = selection_;
            if (auto done = change(*store_, selection); done) {
                selection_ = std::move(selection);
            } else {
                outcome.edit_error = done.error();
            }
            stale_ = true;
        }
        if (auto found = find_changes(); !found) {
            outcome.read_error = found.error();
            return outcome;
        }
        if (!stale_) {
            return outcome;
        }
        const s64 now = now_();
        if (auto view = read(*store_, selection_, now)) {
            outcome.view = std::move(view).value();
            stale_ = false;
            read_ms_ = now;
        } else {
            outcome.read_error = view.error();
        }
        return outcome;
    }

    /// Sets stale_ when the view must be read again. It finds the end of the change log before the first read, so that
    /// no change is lost between the two.
    [[nodiscard]] Result<void> find_changes() {
        Connection& connection = connection_of(*store_);
        if (!reader_) {
            auto last = latest_change_id(connection);
            if (!last) {
                return last.error();
            }
            reader_.emplace(last.value());
            return {};
        }
        auto batch = reader_->poll(connection);
        if (!batch) {
            return batch.error();
        }
        stale_ = stale_ || batch.value().reload || now_() - read_ms_ >= refresh_ms_ ||
                 std::ranges::any_of(batch.value().changes, [this](const Change& c) { return concerns(c); });
        return {};
    }

    Post post_;
    std::function<s64()> now_;
    s64 refresh_ms_;
    std::vector<std::function<void(const View&)>> on_view_;
    OnError on_error_;
    std::vector<std::function<void(const std::string&)>> on_connection_;
    std::deque<Waiting> queue_;
    bool busy_{false};
    bool lost_{false};
    std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};  ///< Tells a posted function that the link exists.

    std::unique_ptr<Store> store_;
    std::optional<ChangeReader> reader_;
    Selection selection_{};
    s64 read_ms_{0};    ///< The time of the last read.
    bool stale_{true};  ///< The view must be read again.
};

}  // namespace dc::db
