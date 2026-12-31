// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/quiz.hpp>

#include "quiz_test_util.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace dc::venue;
using dc::s64;

/// Gives a plan with two rounds of two questions. The questions 1 to 4 open at 10, 20, 30 and 40 seconds, and all show
/// their answers.
QuizPlan sample_plan() {
    QuizPlan plan;
    plan.rounds = {{1, 1, 1, "First", true, false}, {2, 1, 2, "Second", false, false}};
    for (s64 i = 1; i <= 4; ++i) {
        QuizQuestion q = dc::venue::test::quiz_question("Question " + std::to_string(i));
        q.id = i;
        q.round = i <= 2 ? 1 : 2;
        q.state = QuizState::shown;
        q.opens_ms = i * 10'000;
        q.closes_ms = q.opens_ms + 10'000;
        plan.questions.push_back(q);
    }
    return plan;
}

/// Gives the table as a text, for example "Ann 1:1000 Bob 2:0".
std::string text_of(const QuizTable& table) {
    std::string text;
    for (const QuizPlace& p : table.places) {
        text += (text.empty() ? "" : " ") + p.name + " " + std::to_string(p.place) + ":" + std::to_string(p.points);
    }
    return text;
}

const std::vector<QuizPlayer> players{{1, "Ann", false}, {2, "Bob", false}, {3, "Cy", false}, {4, "Dev", true}};

/// Checks what a guest sees at each time.
TEST(Quiz, ThePhasesFollowTheTime) {
    QuizQuestion q = dc::venue::test::quiz_question("Q");
    EXPECT_EQ(q.phase(0), QuizPhase::waiting);
    q.state = QuizState::asked;
    q.opens_ms = 100;
    q.closes_ms = 200;
    EXPECT_EQ(q.phase(99), QuizPhase::get_ready);
    EXPECT_EQ(q.phase(100), QuizPhase::open);
    EXPECT_EQ(q.phase(199), QuizPhase::open);
    EXPECT_EQ(q.phase(200), QuizPhase::time_up);
    q.state = QuizState::shown;
    EXPECT_EQ(q.phase(150), QuizPhase::shown);
    q.state = QuizState::skipped;
    EXPECT_EQ(q.phase(150), QuizPhase::waiting);
}

/// Checks the points for a fast answer, a slow one, one in the extra time, and a wrong one.
TEST(Quiz, AFasterAnswerGetsMore) {
    const QuizPlan plan = sample_plan();
    const auto points = [&](s64 choice, s64 at_ms) {
        return points_of(plan.rounds[0], plan.questions[0], {1, 1, choice, at_ms});
    };
    EXPECT_EQ(points(1, 10'000), 1000);
    EXPECT_EQ(points(1, 15'000), 750);
    EXPECT_EQ(points(1, 20'000), 500);
    EXPECT_EQ(points(1, 25'000), 500);
    EXPECT_EQ(points(1, 9'000), 1000);
    EXPECT_EQ(points(0, 10'000), 0);
    EXPECT_EQ(points_of(plan.rounds[1], plan.questions[2], {3, 1, 1, 39'000}), 1000);
}

/// Checks the order, equal places, the last points and the moves. A blocked phone and an unknown phone are left out.
TEST(Quiz, TheTable) {
    QuizPlan plan = sample_plan();
    const std::vector<QuizAnswer> answers{{1, 1, 1, 10'000}, {1, 2, 1, 15'000}, {1, 3, 0, 12'000}, {1, 4, 1, 10'000},
                                          {2, 2, 1, 20'000}, {2, 3, 1, 20'000}, {2, 9, 1, 20'000}};
    plan.questions[1].state = QuizState::asked;
    EXPECT_EQ(text_of(quiz_table(plan, answers, players)), "Ann 1:1000 Bob 2:750 Cy 3:0")
        << "The table must not tell the answer of a question that is open.";
    plan.questions[1].state = QuizState::shown;
    const QuizTable table = quiz_table(plan, answers, players);
    EXPECT_EQ(text_of(table), "Bob 1:1750 Ann 2:1000 Cy 2:1000");
    EXPECT_EQ(table.questions, 4);
    ASSERT_NE(table.of(2), nullptr);
    EXPECT_EQ(table.of(2)->right, 2);
    EXPECT_EQ(table.of(4), nullptr);
    // The last question is the fourth one, which has no answers.
    EXPECT_EQ(table.of(2)->gained, 0);
    plan.questions[2].state = plan.questions[3].state = QuizState::skipped;
    const QuizTable two = quiz_table(plan, answers, players);
    EXPECT_EQ(two.questions, 2);
    EXPECT_EQ(two.of(2)->gained, 1000);
    EXPECT_EQ(two.of(2)->moved, 1);
    EXPECT_EQ(two.of(1)->moved, -1);
    EXPECT_EQ(two.of(3)->moved, 1);
}

/// Checks that a round that starts at zero counts only from its first answer that shows.
TEST(Quiz, StartsAtZero) {
    QuizPlan plan = sample_plan();
    plan.rounds[1].from_zero = true;
    const std::vector<QuizAnswer> answers{{1, 1, 1, 10'000}, {3, 2, 1, 39'000}};
    EXPECT_EQ(text_of(quiz_table(plan, answers, players)), "Bob 1:1000");
    plan.questions[2].state = QuizState::asked;
    plan.questions[3].state = QuizState::ready;
    EXPECT_EQ(text_of(quiz_table(plan, answers, players)), "Ann 1:1000");
    EXPECT_TRUE(quiz_table({}, answers, players).places.empty());
}

/// Checks which question the phones show, and which one is next.
TEST(Quiz, TheQuestionOnTheScreen) {
    QuizPlan plan = sample_plan();
    EXPECT_EQ(plan.on_screen(60'000)->id, 4);
    EXPECT_EQ(plan.on_screen(50'000 + quiz_stays_ms), nullptr);
    EXPECT_EQ(plan.next_in(2), nullptr);
    plan.questions[2].state = QuizState::ready;
    plan.questions[0].state = QuizState::asked;
    EXPECT_EQ(plan.on_screen(60'000)->id, 1);
    EXPECT_EQ(plan.asked()->id, 1);
    EXPECT_EQ(plan.next_in(2)->id, 3);
    EXPECT_EQ(plan.questions_of(2).size(), 2U);
    EXPECT_TRUE(plan.questions_of(9).empty());
    EXPECT_EQ(plan.round(9), nullptr);
    EXPECT_EQ(QuizPlan{}.on_screen(0), nullptr);
}

/// Checks the count of each choice.
TEST(Quiz, CountsTheChoices) {
    const QuizPlan plan = sample_plan();
    const std::vector<QuizAnswer> answers{{1, 1, 1, 0}, {1, 2, 1, 0}, {1, 3, 3, 0}, {2, 1, 0, 0}, {1, 4, 9, 0}};
    EXPECT_EQ(count_choices(plan.questions[0], answers), (std::vector<s64>{0, 2, 0, 1}));
}

}  // namespace
