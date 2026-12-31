// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/quiz_picture.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace dc::venue_ui;
using dc::s64;
using dc::venue::QuizPlace;
using dc::venue::QuizState;
using dc::venue::QuizTable;

/// Gives a table with players, the best one first.
QuizTable table(const std::vector<std::pair<std::string, s64>>& players) {
    QuizTable out;
    for (const auto& [name, points] : players) {
        QuizPlace place;
        place.name = name;
        place.points = points;
        place.place = out.places.empty() || out.places.back().points != points ? static_cast<s64>(out.places.size()) + 1
                                                                               : out.places.back().place;
        out.places.push_back(place);
    }
    return out;
}

/// Checks the sentences for one winner and for a tie.
TEST(QuizPicture, TellsTheWinner) {
    EXPECT_EQ(winner_text(table({{"Priya", 1820}, {"Ben", 900}})), "Priya wins with 1,820 points");
    EXPECT_EQ(winner_text(table({{"Priya", 900}, {"", 900}, {"Ben", 1}})), "Priya and Guest win with 900 points");
    EXPECT_EQ(winner_text(table({{"A", 5}, {"B", 5}, {"C", 5}})), "3 players win with 5 points");
    EXPECT_EQ(winner_text(table({{"A", 0}})), "Thank you for your answers");
    EXPECT_EQ(winner_text({}), "Thank you for your answers");
}

/// Checks the commas.
TEST(QuizPicture, WritesThePoints) {
    EXPECT_EQ(points_text(0), "0");
    EXPECT_EQ(points_text(999), "999");
    EXPECT_EQ(points_text(1000), "1,000");
    EXPECT_EQ(points_text(123'456), "123,456");
    EXPECT_EQ(points_text(1'234'567), "1,234,567");
}

/// Checks what the screens show at each time of a question.
TEST(QuizPicture, FollowsTheTime) {
    QuizView view;
    view.night = 1;
    view.plan.rounds = {{1, 1, 1, ""}};
    for (s64 id = 1; id <= 2; ++id) {
        dc::venue::QuizQuestion q;
        q.id = id;
        q.night = 1;
        q.round = 1;
        q.text = "Q" + std::to_string(id);
        q.choices = {"A", "B"};
        view.plan.questions.push_back(q);
    }
    EXPECT_FALSE(quiz_picture(view, 0).has_value());
    auto& first = view.plan.questions[0];
    first.state = QuizState::asked;
    first.opens_ms = 10'000;
    first.closes_ms = 25'000;
    view.counts = {3, 4};
    const auto asked = quiz_picture(view, 8000);
    ASSERT_TRUE(asked.has_value());
    EXPECT_EQ(asked->question.title, "Question 1 of 2");
    EXPECT_DOUBLE_EQ(asked->time(8000).opens_in, 2.0);
    EXPECT_DOUBLE_EQ(asked->time(20'000).left, 5.0);
    EXPECT_DOUBLE_EQ(asked->time(20'000).full, 15.0);
    EXPECT_TRUE(asked->question.counts.empty()) << "The numbers tell the answer to the guests who wait.";
    EXPECT_TRUE(quiz_picture(view, 25'000 + quiz_lost_ms - 1).has_value());
    EXPECT_FALSE(quiz_picture(view, 25'000 + quiz_lost_ms).has_value());

    first.state = QuizState::shown;
    EXPECT_EQ(quiz_picture(view, 26'000)->question.right, 0U);
    EXPECT_TRUE(quiz_picture(view, 25'000 + quiz_answer_ms - 1).has_value());
    EXPECT_FALSE(quiz_picture(view, 25'000 + quiz_answer_ms).has_value()) << "The quiz has a pause.";

    view.plan.questions.pop_back();
    EXPECT_EQ(quiz_picture(view, 25'000 + quiz_last_answer_ms)->question.title, "The round is over");
    EXPECT_FALSE(quiz_picture(view, 25'000 + quiz_last_answer_ms + quiz_winner_ms).has_value());
}

}  // namespace
