// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/quiz_link.hpp>

#include <utility>

namespace dc::venue_ui {

namespace {

using venue::NightId;
using venue::QuizQuestion;

/// The time after which the quiz is read again without a change.
constexpr s64 refresh_ms = 600'000;
/// The times between two looks for changes: while a question is open, and at other times.
constexpr s64 open_look_ms = 500;
constexpr s64 quiet_look_ms = 1000;
/// The shortest time between two tries of a step, so that a lost connection does not make a busy loop.
constexpr s64 step_gap_ms = 200;

/// Gives a step of the quiz as the result of an edit.
template <class Value>
Result<void> without_value(const Result<Value>& result) {
    return result ? Result<void>{} : result.error();
}

}  // namespace

/// Keeps the clock for the steps.
QuizLink::QuizLink(std::unique_ptr<venue::QuizStore> store, venue::VenuePlayer* player, app::Post post,
                   std::function<s64()> now, venue::QuizTimes times)
    : Base(std::make_unique<QuizStage>(std::move(store), player, times), std::move(post), now, refresh_ms),
      clock_(std::move(now)) {
    on_view([this](const QuizView& view) {
        due_ms_ = view.due_ms;
        const QuizQuestion* asked = view.plan.asked();
        closes_ms_ = asked != nullptr ? asked->closes_ms : 0;
    });
}

/// Waits here, because the work uses the virtual functions.
QuizLink::~QuizLink() {
    stop_worker();
}

/// A step that waits for the worker thread gives a new view with the next time.
void QuizLink::tick() {
    if (busy()) {
        return;
    }
    const s64 now = clock_();
    const s64 passed = now - looked_ms_;
    if (due_ms_ && now >= *due_ms_ && (passed < 0 || passed >= step_gap_ms)) {
        looked_ms_ = now;
        edit([clock = clock_](QuizStage& stage, NightId&) { return without_value(stage.host.update(clock())); });
    } else if (passed < 0 || passed >= (now < closes_ms_ ? open_look_ms : quiet_look_ms)) {
        looked_ms_ = now;
        poll();
    }
}

/// The host object keeps the night of its question.
void QuizLink::show(NightId night) {
    edit([night](QuizStage& stage, NightId& shown) -> Result<void> {
        const auto& question = stage.host.question();
        const bool other = question && question->night != night;
        shown = night;
        return other ? stage.host.stop() : Result<void>{};
    });
}

/// Ends a pause, because a click on Start must start.
void QuizLink::start(venue::QuizRoundId round) {
    edit([round, clock = clock_](QuizStage& stage, NightId& night) {
        stage.host.set_paused(false);
        return stage.host.ask_next(night, round, clock());
    });
}

/// Ends a pause, because the round goes on after the question.
void QuizLink::ask(venue::QuizQuestionId question) {
    edit([question, clock = clock_](QuizStage& stage, NightId& night) {
        stage.host.set_paused(false);
        return stage.host.ask(night, question, clock());
    });
}

/// Finds the question again on the worker thread, because the view can be old.
template <class Host, class Store>
void QuizLink::act(Host host, Store store) {
    edit([host, store](QuizStage& stage, NightId& night) -> Result<void> {
        if (stage.host.question()) {
            return host(stage.host);
        }
        const auto plan = stage.store->plan(night);
        if (!plan) {
            return plan.error();
        }
        const QuizQuestion* asked = plan.value().asked();
        return asked != nullptr ? store(*stage.store, *asked) : fail(ErrorCode::conflict, "No question is asked now.");
    });
}

/// The time comes from the worker thread.
void QuizLink::show_answer() {
    act([clock = clock_](venue::QuizHost& host) { return host.show_answer(clock()); },
        [clock = clock_](venue::QuizStore& store, const QuizQuestion& q) {
            return store.show_answer(q.night, q.id, clock());
        });
}

/// The same as show_answer().
void QuizLink::skip() {
    act([clock = clock_](venue::QuizHost& host) { return host.skip(clock()); },
        [](venue::QuizStore& store, const QuizQuestion& q) { return store.skip(q.night, q.id); });
}

/// Only the program that asks the questions knows the new end, so the store has no part here.
void QuizLink::add_time(s64 by_ms) {
    edit([by_ms, clock = clock_](QuizStage& stage, NightId&) { return stage.host.add_time(by_ms, clock()); });
}

/// update() during the pause gives the song the time for its fade.
void QuizLink::set_paused(bool paused) {
    edit([paused, clock = clock_](QuizStage& stage, NightId&) -> Result<void> {
        auto done = stage.host.paused() ? without_value(stage.host.update(clock())) : Result<void>{};
        stage.host.set_paused(paused);
        return done;
    });
}

/// The question that is asked now gives no points.
void QuizLink::stop() {
    edit([](QuizStage& stage, NightId&) {
        stage.host.set_paused(false);
        return stage.host.stop();
    });
}

/// Compares the names of the entities.
bool QuizLink::concerns(const db::Change& change) const {
    return change.module == venue::module && (change.entity == "quiz" || change.entity == "guests");
}

/// The answers of all the questions are necessary, because each one gives points.
Result<QuizView> QuizLink::read(QuizStage& stage, NightId& night, s64 now_ms) {
    QuizView view;
    view.night = night;
    view.hosting = stage.host.question().has_value();
    view.paused = stage.host.paused();
    view.due_ms = stage.host.due_ms();
    if (night == 0) {
        return view;
    }
    auto plan = stage.store->plan(night);
    if (!plan) {
        return plan.error();
    }
    const auto answers = stage.store->answers(night);
    if (!answers) {
        return answers.error();
    }
    const auto players = stage.store->players(night);
    if (!players) {
        return players.error();
    }
    view.plan = std::move(plan).value();
    view.table = venue::quiz_table(view.plan, answers.value(), players.value());
    if (const QuizQuestion* question = view.on_screen(now_ms)) {
        view.counts = venue::count_choices(*question, answers.value());
    }
    return view;
}

}  // namespace dc::venue_ui
