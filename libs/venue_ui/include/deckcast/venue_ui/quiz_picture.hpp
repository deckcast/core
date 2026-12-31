// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The picture of the quiz for the screens of the room. It comes only from the database and the clock, so the screens
/// of Floor and of Vox show the same question.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/question.hpp>
#include <deckcast/venue_ui/quiz_link.hpp>

#include <optional>
#include <string>

namespace dc::venue_ui {

/// How long the right answer stays on the screens when no question follows, for example in a pause.
inline constexpr s64 quiz_answer_ms = 20'000;
/// How long the last answer of a round stays before the winner shows.
inline constexpr s64 quiz_last_answer_ms = 8000;
/// How long the winner of a round shows.
inline constexpr s64 quiz_winner_ms = 30'000;
/// How long a question stays after its end when no program shows the answer, for example after a program stopped.
inline constexpr s64 quiz_lost_ms = 60'000;

/// A question for the screens, or the winner of a round, which has no answers and no time.
struct QuizPicture {
    ui::Question question;  ///< The texts.
    s64 opens_ms{0};        ///< When the question opens, or 0.
    s64 closes_ms{0};       ///< When the time to answer is over, or 0.

    /// Gives the time for the view.
    [[nodiscard]] ui::QuestionTime time(s64 now_ms) const noexcept;

    /// Compares all members.
    [[nodiscard]] bool operator==(const QuizPicture&) const = default;
};

/// Gives the picture at a time, or no value when the screens show their usual pictures.
[[nodiscard]] std::optional<QuizPicture> quiz_picture(const QuizView& view, s64 now_ms);

/// Gives the place of a question in its round, for example "Question 3 of 10".
[[nodiscard]] std::string question_title(const venue::QuizPlan& plan, const venue::QuizQuestion& question);

/// Gives one sentence with the winner, for example "Priya wins with 1,820 points".
[[nodiscard]] std::string winner_text(const venue::QuizTable& table);

/// Gives the name of a player, or "Guest" for a phone with no name.
[[nodiscard]] std::string player_name(const venue::QuizPlace& player);

/// Gives a number with a comma between the thousands, for example "1,820".
[[nodiscard]] std::string points_text(s64 points);

}  // namespace dc::venue_ui
