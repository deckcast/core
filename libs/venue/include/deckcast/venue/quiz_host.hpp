// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Runs the quiz for the host: the steps between the questions in the database and the player of the program.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/quiz_store.hpp>
#include <deckcast/venue/venue_player.hpp>

#include <optional>

namespace dc::venue {

/// The times of a quiz.
struct QuizTimes {
    s64 first_ms{8000};  ///< From the click of the host to the first question. A phone that shows a different part of
                         ///< the page looks for a quiz only every 5 seconds.
    s64 ready_ms{3000};  ///< From a question to the next one. The phones use it to show the question together.
    s64 show_ms{8000};   ///< How long the right answer shows before the next question.
    s64 fade_ms{1500};   ///< The fade of the song before the next question.
};

/// What a call of QuizHost::update() did.
enum class QuizStep : u8 {
    none,      ///< Nothing.
    opened,    ///< The guests see the question, and its song plays.
    shown,     ///< The right answer shows.
    asked,     ///< The next question starts soon.
    finished,  ///< The round has no more questions.
};

/// Asks the questions of a round one after the other. One program does it. The store and the player must live longer
/// than this object.
class QuizHost {
public:
    /// Takes the database and the player of the program. With no player, the questions have no sound.
    QuizHost(QuizStore& store, VenuePlayer* player, QuizTimes times = {}) noexcept
        : store_(store), player_(player), times_(times) {}

    /// Prepares the song of a question and asks it. When a step fails, the question is ready as before. Gives
    /// ErrorCode::conflict while a question is asked, and when the player plays a song of a different part.
    [[nodiscard]] Result<void> ask(NightId night, QuizQuestionId question, s64 now_ms);

    /// Asks the first question of a round that is ready. Gives ErrorCode::not_found when there is none.
    [[nodiscard]] Result<void> ask_next(NightId night, QuizRoundId round, s64 now_ms);

    /// Call this function regularly, for example 10 times each second. It starts the song, shows the right answer at
    /// the end of the time, and asks the next question. A question whose song does not start is skipped, and the error
    /// of the player comes back.
    [[nodiscard]] Result<QuizStep> update(s64 now_ms);

    /// Gives the time of the next step of update(), or nothing when no step comes. A program with a slow database uses
    /// it to call update() only when it has work.
    [[nodiscard]] std::optional<s64> due_ms() const noexcept;

    /// Shows the right answer now.
    [[nodiscard]] Result<void> show_answer(s64 now_ms);

    /// Gives more time for the question.
    [[nodiscard]] Result<void> add_time(s64 by_ms, s64 now_ms);

    /// Leaves out the question that is asked now. The next one starts as after an answer, but immediately.
    [[nodiscard]] Result<void> skip(s64 now_ms);

    /// Stops after the question that is asked now, or goes on with the next one. The song goes on too.
    void set_paused(bool paused) noexcept {
        paused_ = paused;
        fades_ = false;
    }

    /// Tells if the quiz stops after the question.
    [[nodiscard]] bool paused() const noexcept { return paused_; }

    /// Ends the quiz of this object and fades its song. A question that is asked now is skipped.
    [[nodiscard]] Result<void> stop();

    /// Gives the question that is asked or that shows its answer, or nothing.
    [[nodiscard]] const std::optional<QuizQuestion>& question() const noexcept { return question_; }

private:
    /// Gives an error when no question is asked.
    [[nodiscard]] Result<void> need_asked() const;
    /// Loads the song of a question. Does nothing with no song.
    [[nodiscard]] Result<void> load(const QuizQuestion& question);
    /// Stops the song of the quiz, and no other song.
    void stop_song(s64 fade_ms);
    /// Asks the next question, or ends the round.
    [[nodiscard]] Result<QuizStep> go_on(s64 now_ms);

    QuizStore& store_;
    VenuePlayer* player_;
    QuizTimes times_;
    std::optional<QuizQuestion> question_;
    s64 next_ms_{0};        ///< When the next question comes. It has a meaning only after the answer.
    bool opened_{false};    ///< The guests see the question.
    bool has_song_{false};  ///< The song in the player is of the quiz.
    bool fades_{false};     ///< The song of the last question fades. A song that plays now is still of the quiz.
    bool paused_{false};
};

}  // namespace dc::venue
