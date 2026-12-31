// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link of a window to the quiz of a night. It also runs the steps of the quiz (venue::QuizHost) on its worker
/// thread, when the host starts a round in this program.

#include <deckcast/app/page.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/store_link.hpp>
#include <deckcast/venue/quiz_host.hpp>
#include <deckcast/venue/quiz_store.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace dc::venue_ui {

/// All that the screens and the page of the host show.
struct QuizView {
    venue::NightId night{0};    ///< The night, or 0 for no night.
    venue::QuizPlan plan;       ///< The rounds and the questions.
    venue::QuizTable table;     ///< The points.
    std::vector<s64> counts;    ///< The answers for each choice of the question on the screens.
    bool hosting{false};        ///< This program asks the questions.
    bool paused{false};         ///< The quiz stops after the present question.
    std::optional<s64> due_ms;  ///< When this program must do the next step, or nothing.

    /// Gives the question on the phones and the screens, or nullptr.
    [[nodiscard]] const venue::QuizQuestion* on_screen(s64 now_ms) const noexcept { return plan.on_screen(now_ms); }
};

/// The store of the quiz and the object that runs it. Only the worker thread uses them.
struct QuizStage {
    /// Takes the store. The player can be nullptr. Then the questions have no sound.
    QuizStage(std::unique_ptr<venue::QuizStore> quiz, venue::VenuePlayer* player, venue::QuizTimes times)
        : store(std::move(quiz)), host(*store, player, times) {}

    std::unique_ptr<venue::QuizStore> store;  ///< The questions and the answers.
    venue::QuizHost host;                     ///< The steps of a round.
};

/// Reads the quiz of one night, and does the actions of the host in the order of the calls.
class QuizLink final : public db::StoreLink<QuizStage, venue::NightId, QuizView> {
    using Base = db::StoreLink<QuizStage, venue::NightId, QuizView>;

public:
    /// Uses a store that no other part of the program uses. now gives the present time in milliseconds since 1970 on
    /// any thread. The worker thread uses the player, which must live longer.
    QuizLink(std::unique_ptr<venue::QuizStore> store, venue::VenuePlayer* player, app::Post post,
             std::function<s64()> now, venue::QuizTimes times = {});
    /// Waits for the worker thread. A question that is asked now stays open in the database.
    ~QuizLink();

    /// Does the next step of the quiz when its time came. Between the steps, it looks for changes two times in a second
    /// while a question is open, and each second at other times. Call it often, for example 10 times in a second.
    void tick();

    /// Shows the quiz of a night. 0 shows none. A quiz that this program runs in a different night ends.
    void show(venue::NightId night);
    /// Asks the first question of a round that is ready, then the next ones.
    void start(venue::QuizRoundId round);
    /// Asks a question, then goes on with the first one of its round that is ready.
    void ask(venue::QuizQuestionId question);
    /// Shows the right answer now. This also works for a question of a program that stopped.
    void show_answer();
    /// Leaves out the question that is asked now. This also works for a question of a program that stopped.
    void skip();
    /// Gives more time for the question.
    void add_time(s64 by_ms);
    /// Stops after the present question, or goes on.
    void set_paused(bool paused);
    /// Ends the quiz of this program.
    void stop();

protected:
    /// Gives the connection of the store.
    [[nodiscard]] db::Connection& connection_of(QuizStage& stage) override { return stage.store->connection(); }
    /// Gives true for a change of the quiz or of the phones, which have the names of the players.
    [[nodiscard]] bool concerns(const db::Change& change) const override;
    /// Reads the plan, the answers and the players.
    [[nodiscard]] Result<QuizView> read(QuizStage& stage, venue::NightId& night, s64 now_ms) override;

private:
    /// Does an action of the host object while this program runs the quiz, or else a change of the store.
    template <class Host, class Store>
    void act(Host host, Store store);

    std::function<s64()> clock_;
    std::optional<s64> due_ms_;  ///< The next step of the last view.
    s64 closes_ms_{0};           ///< The end of the question of the last view.
    s64 looked_ms_{0};           ///< The time of the last step or look.
};

}  // namespace dc::venue_ui
