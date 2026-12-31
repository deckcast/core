// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/quiz_picture.hpp>

#include <algorithm>

namespace dc::venue_ui {

using venue::QuizPhase;
using venue::QuizPlace;
using venue::QuizQuestion;

/// A picture with no end has no bar.
ui::QuestionTime QuizPicture::time(s64 now_ms) const noexcept {
    const auto seconds = [](s64 ms) { return static_cast<f64>(ms) / 1000.0; };
    return {seconds(opens_ms - now_ms), seconds(closes_ms - now_ms), seconds(closes_ms - opens_ms)};
}

/// Follows the state of the question. The screens go back to their usual pictures when nobody runs the quiz.
std::optional<QuizPicture> quiz_picture(const QuizView& view, s64 now_ms) {
    const QuizQuestion* question = view.on_screen(now_ms);
    if (question == nullptr) {
        return std::nullopt;
    }
    QuizPicture picture;
    picture.question = {question_title(view.plan, *question), question->text, question->choices, std::nullopt, {}};
    const s64 passed = now_ms - question->closes_ms;
    if (question->state == venue::QuizState::asked) {
        picture.opens_ms = question->opens_ms;
        picture.closes_ms = question->closes_ms;
        return passed < quiz_lost_ms ? std::optional(picture) : std::nullopt;
    }
    const bool last = view.plan.next_in(question->round) == nullptr;
    if (passed < (last ? quiz_last_answer_ms : quiz_answer_ms)) {
        picture.question.right = static_cast<usize>(question->right);
        picture.question.counts = view.counts;
        return picture;
    }
    if (last && passed < quiz_last_answer_ms + quiz_winner_ms) {
        const venue::QuizRound* round = view.plan.round(question->round);
        const std::string name = round != nullptr && !round->title.empty() ? round->title : "The round";
        picture.question = {name + " is over", winner_text(view.table), {}, std::nullopt, {}};
        return picture;
    }
    return std::nullopt;
}

/// Counts as the phones do.
std::string question_title(const venue::QuizPlan& plan, const QuizQuestion& question) {
    const auto round = plan.questions_of(question.round);
    const auto place = std::ranges::find(round, question.id, &QuizQuestion::id) - round.begin() + 1;
    return "Question " + std::to_string(place) + " of " + std::to_string(round.size());
}

/// Players with the same points have the same place.
std::string winner_text(const venue::QuizTable& table) {
    const auto& places = table.places;
    if (places.empty() || places.front().points == 0) {
        return "Thank you for your answers";
    }
    const std::string points = " with " + points_text(places.front().points) + " points";
    switch (std::ranges::count(places, 1, &QuizPlace::place)) {
        case 1: return player_name(places[0]) + " wins" + points;
        case 2: return player_name(places[0]) + " and " + player_name(places[1]) + " win" + points;
        default: return std::to_string(std::ranges::count(places, 1, &QuizPlace::place)) + " players win" + points;
    }
}

/// Does not show the ID of the phone, which tells nothing.
std::string player_name(const QuizPlace& player) {
    return player.name.empty() ? "Guest" : player.name;
}

/// The points are never negative.
std::string points_text(s64 points) {
    std::string text = std::to_string(points);
    for (auto place = static_cast<ssize>(text.size()) - 3; place > 0; place -= 3) {
        text.insert(static_cast<usize>(place), 1, ',');
    }
    return text;
}

}  // namespace dc::venue_ui
