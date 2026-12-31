// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The quiz of a night in the shared database. The program of the host writes the questions, and the program with the
/// guest page writes the answers. These can be two programs.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/quiz.hpp>
#include <deckcast/venue/venue_store.hpp>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace dc::venue {

/// What happened to an answer.
enum class QuizAnswered : u8 {
    counted,  ///< The answer is in the database.
    already,  ///< The phone answered this question before. The first answer counts.
    closed,   ///< The question is not open.
};

/// The rounds, the questions and the answers of the quizzes in one database.
///
/// Each change records one change of the entity "quiz" with the ID of the night. For one thread at a time.
class QuizStore : public OpenVenueStore<QuizStore> {
public:
    /// Reads the rounds and the questions of a night. A night with no quiz gives an empty plan.
    [[nodiscard]] Result<QuizPlan> plan(NightId night);

    /// Adds a round after the other ones, with its questions in their order, and gives its ID.
    [[nodiscard]] Result<QuizRoundId> add_round(const QuizRound& round, std::span<const QuizQuestion> questions);

    /// Changes the title and the points of a round.
    [[nodiscard]] Result<void> set_round(const QuizRound& round);

    /// Removes a round with its questions and answers.
    [[nodiscard]] Result<void> remove_round(NightId night, QuizRoundId round);

    /// Adds a question at the end of its round, and gives its ID.
    [[nodiscard]] Result<QuizQuestionId> add_question(const QuizQuestion& question);

    /// Changes the text, the answers, the song and the time of a question. Gives ErrorCode::conflict for a question
    /// that the guests saw, because their answers have only the index of the choice.
    [[nodiscard]] Result<void> set_question(const QuizQuestion& question);

    /// Removes a question with its answers. Gives ErrorCode::conflict for a question that is asked now.
    [[nodiscard]] Result<void> remove_question(NightId night, QuizQuestionId question);

    /// Asks a question that is ready. The guests see it at a time, which is usually some seconds later, so that all the
    /// phones show it together. Gives ErrorCode::conflict when a different question is asked now.
    [[nodiscard]] Result<void> ask(NightId night, QuizQuestionId question, s64 opens_ms);

    /// Gives more time for the question. Gives ErrorCode::conflict when the time is over.
    [[nodiscard]] Result<void> add_time(NightId night, QuizQuestionId question, s64 by_ms, s64 now_ms);

    /// Shows the right answer of a question that is asked now. Answers are not possible after this.
    [[nodiscard]] Result<void> show_answer(NightId night, QuizQuestionId question, s64 now_ms);

    /// Leaves out a question that is ready or asked now.
    [[nodiscard]] Result<void> skip(NightId night, QuizQuestionId question);

    /// Makes a question ready again and removes its answers, for example after a fault of the sound.
    [[nodiscard]] Result<void> ask_again(NightId night, QuizQuestionId question);

    /// Writes the answer of a phone to the question. The first answer of a phone counts.
    [[nodiscard]] Result<QuizAnswered> answer(NightId night, const QuizAnswer& answer);

    /// Gives the answer of one phone to a question, or no value.
    [[nodiscard]] Result<std::optional<QuizAnswer>> answer_of(QuizQuestionId question, PhoneId phone);

    /// Gives all the answers of a night.
    [[nodiscard]] Result<std::vector<QuizAnswer>> answers(NightId night);

    /// Gives the phones that answered one time or more in a night.
    [[nodiscard]] Result<std::vector<QuizPlayer>> players(NightId night);

    /// Reads all that is necessary and calculates the table of the points.
    [[nodiscard]] Result<QuizTable> table(NightId night, const QuizPlan& plan);

private:
    friend class OpenVenueStore<QuizStore>;

    /// Takes the open connection and its change log. Use open().
    explicit QuizStore(Opened opened);

    /// Runs the statements that change a question, after a lock of the night and a test of the question. The function
    /// gives an error to refuse the change.
    template <class Change>
    [[nodiscard]] Result<void> change_question(NightId night, QuizQuestionId question, Change change);

    /// Reads one question of a night.
    [[nodiscard]] Result<QuizQuestion> read_question(NightId night, QuizQuestionId question);

    /// Writes a question at a place, without a lock of its own.
    [[nodiscard]] Result<QuizQuestionId> insert_question(const QuizQuestion& question, s64 position);

    /// Writes the state and the times of a question.
    [[nodiscard]] Result<void> write_state(const QuizQuestion& question);

    /// Gives the next free place in a table for the rows with an owner.
    [[nodiscard]] Result<s64> next_position(std::string_view sql, s64 owner);
};

}  // namespace dc::venue
