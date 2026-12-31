// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/quiz_page.hpp>

#include "../../venue/tests/quiz_test_util.hpp"
#include "db_test_util.hpp"
#include "quiz_page_window.hpp"
#include "test_util.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace dc::venue_ui;
using dc::venue::QuizState;
using dc::venue_ui::test::QuizPageWindow;
using dc::venue_ui::test::written;
namespace ui = dc::ui;

constexpr const char* questions = "Questions of the round";

/// The page of Vox with an empty quiz.
class QuizPageTest : public testing::Test {
protected:
    /// Gives the configuration of the database file.
    dc::db::Config config() {
        dc::db::Config result;
        result.file = file_.path();
        return result;
    }

    /// Gives the questions in the database.
    std::vector<dc::venue::QuizQuestion> stored() { return window.store->plan(window.night).value().questions; }

private:
    dc::db::test::TempDatabase file_{"quiz_page"};

protected:
    QuizPageWindow window{config(), ui::test::floor_dark()};
};

/// Checks that the host can make a round and its questions with the page only.
TEST_F(QuizPageTest, WritesARound) {
    EXPECT_FALSE(window.click("Add a question"));
    EXPECT_FALSE(window.click("Start the round"));
    ASSERT_TRUE(window.click("New round"));
    window.type("Name", "Bands");
    ASSERT_TRUE(window.click("Save"));
    ASSERT_TRUE(window.click("New round"));
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(window.find<ui::Dropdown>("Round")->selected(), 1U) << "The page selects the new round.";
    EXPECT_EQ(window.page.view().plan.rounds.at(1).title, "Round 2");

    ASSERT_TRUE(window.click("Add a question"));
    window.type("Question", "Who sings it?");
    window.type("Right answer", "Ana");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_TRUE(stored().empty()) << "A question needs a wrong answer.";
    window.type("Wrong answer 1", "Ana");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_TRUE(stored().empty()) << "Two answers are the same.";
    window.type("Wrong answer 1", std::string(100, 'x'));
    ASSERT_TRUE(window.click("Save"));
    EXPECT_TRUE(stored().empty()) << "The answer is too long.";
    window.type("Wrong answer 1", "Ben");
    window.type("Wrong answer 3", "Cleo");
    ASSERT_TRUE(window.click("Save"));
    ASSERT_EQ(stored().size(), 1U);
    EXPECT_EQ(stored()[0].choices.size(), 3U);
    EXPECT_EQ(stored()[0].choices.at(static_cast<dc::usize>(stored()[0].right)), "Ana");

    window.select(questions, 0);
    ASSERT_TRUE(window.click("Change"));
    EXPECT_EQ(window.find<ui::TextField>("Right answer")->text(), "Ana");
    window.type("Question", "Who is it?");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(window.cell(questions, 0, 1), "Who is it?");
    EXPECT_EQ(window.cell(questions, 0, 2), "Ana");
    window.select(questions, 0);
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_TRUE(stored().empty());
    ASSERT_TRUE(window.click("Change the round"));
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_EQ(window.page.view().plan.rounds.size(), 1U);
}

/// Checks a round from the start to the winner, with two players.
TEST_F(QuizPageTest, RunsARound) {
    window.add_round({written("One?", {"A", "B"}, 10'000), written("Two?", {"C", "D"}, 10'000)});
    EXPECT_FALSE(window.page.picture().has_value());
    ASSERT_TRUE(window.click("Start the round"));
    window.run(1000);
    ASSERT_TRUE(window.page.picture().has_value());
    EXPECT_GT(window.page.picture()->time(window.now).opens_in, 0);
    EXPECT_FALSE(window.click("Show the answer now")) << "Nobody saw the question.";
    window.run(8000);
    EXPECT_EQ(window.cell(questions, 0, 4), "On the screens");
    window.answer("Ana", 0);
    window.answer("Ben", 1);
    window.run(1000);
    EXPECT_NE(window.find<ui::Label>("2 players answered."), nullptr);
    EXPECT_EQ(window.cell("Answers of the guests", 0, 1), "Right");
    EXPECT_FALSE(window.page.picture()->question.right.has_value()) << "The screens keep the answer a secret.";
    EXPECT_EQ(window.cell("Players", 0, 0), "no row") << "The table does not tell the answer too early.";
    ASSERT_TRUE(window.click("Show the answer now"));
    ASSERT_TRUE(window.page.picture()->question.right.has_value());
    EXPECT_EQ(window.page.picture()->question.counts, (std::vector<dc::s64>{1, 1}));
    EXPECT_EQ(window.cell("Players", 0, 1), "Ana");
    EXPECT_EQ(window.cell("Players", 0, 2), "1 of 1");

    window.run(8000 + 3000 + 100);
    EXPECT_EQ(window.page.picture()->question.text, "Two?") << "The next question comes with no click.";
    window.answer("Ana", 0);
    window.run(10'100);
    EXPECT_TRUE(window.page.picture()->question.right.has_value());
    window.run(quiz_last_answer_ms);
    EXPECT_EQ(window.page.picture()->question.title, "Friday mix is over");
    EXPECT_EQ(window.page.picture()->question.text.substr(0, 9), "Ana wins ");
    EXPECT_FALSE(window.page.view().hosting);
    window.run(quiz_winner_ms);
    EXPECT_FALSE(window.page.picture().has_value());
    EXPECT_FALSE(window.click("Start the round")) << "The round has no more questions.";
}

/// Checks the buttons during a question.
TEST_F(QuizPageTest, TheButtonsOfTheHost) {
    window.add_round({written("One?", {"A", "B"}), written("Two?", {"C", "D"}), written("Three?", {"E", "F"})});
    window.select(questions, 1);
    ASSERT_TRUE(window.click("Ask it now"));
    window.run(8100);
    const auto closes = window.page.picture()->closes_ms;
    ASSERT_TRUE(window.click("Add 5 s"));
    EXPECT_EQ(window.page.picture()->closes_ms, closes + 5000);
    ASSERT_TRUE(window.click("Pause the quiz"));
    window.run(30'000);
    EXPECT_EQ(stored()[1].state, QuizState::shown);
    EXPECT_EQ(stored()[0].state, QuizState::ready) << "The quiz waits.";
    ASSERT_TRUE(window.click("Go on with the quiz"));
    window.run(5000);
    EXPECT_EQ(window.page.picture()->question.text, "One?");
    ASSERT_TRUE(window.click("Skip"));
    window.run(300);
    EXPECT_EQ(stored()[0].state, QuizState::skipped);
    EXPECT_EQ(window.page.picture()->question.text, "Three?");
    ASSERT_TRUE(window.click("End the quiz"));
    EXPECT_EQ(stored()[2].state, QuizState::skipped);
    EXPECT_FALSE(window.page.view().hosting);
    window.select(questions, 0);
    ASSERT_TRUE(window.click("Make it ready again"));
    EXPECT_EQ(stored()[0].state, QuizState::ready);
}

/// Checks that the host can end a question of a program that stopped, and that the screens do not keep it for all time.
TEST_F(QuizPageTest, EndsALostQuestion) {
    window.add_round({written("One?", {"A", "B"}, 10'000)});
    ASSERT_TRUE(window.store->ask(window.night, stored()[0].id, window.now).ok());
    window.run(1000);
    EXPECT_FALSE(window.page.view().hosting);
    EXPECT_FALSE(window.click("Add 5 s"));
    window.run(9000 + quiz_lost_ms);
    EXPECT_FALSE(window.page.picture().has_value());
    ASSERT_TRUE(window.click("Show the answer now"));
    EXPECT_EQ(stored()[0].state, QuizState::shown);
}

/// Checks that a block needs a second click.
TEST_F(QuizPageTest, RemovesAPlayer) {
    window.add_round({written("One?", {"A", "B"})});
    ASSERT_TRUE(window.click("Start the round"));
    window.run(8100);
    window.answer("Ana", 0);
    ASSERT_TRUE(window.click("Show the answer now"));
    window.select("Players", 0);
    ASSERT_TRUE(window.click("Remove the player"));
    EXPECT_TRUE(window.blocked.empty());
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_EQ(window.blocked.size(), 1U);
}

/// Checks that the page tells when the phones cannot play.
TEST_F(QuizPageTest, TellsThatThePhonesAreOff) {
    const char* text = "The quiz is off on the phones. Turn on “Play the quiz” on the page Guests.";
    EXPECT_EQ(window.find<ui::Label>(text), nullptr);
    window.phones_on = false;
    window.run(100);
    EXPECT_NE(window.find<ui::Label>(text), nullptr);
}

/// Checks that the page makes questions from songs, and that each song has one question only.
TEST(QuizPageMusic, MakesQuestions) {
    const dc::db::test::TempDatabase file("quiz_page_music");
    dc::db::Config config;
    config.file = file.path();
    const auto songs = std::make_shared<const dc::venue::QuizSongs>(dc::venue::test::quiz_songs(200));
    QuizPageWindow window(config, ui::test::floor_dark(), songs);
    ASSERT_TRUE(window.click("Make 10 questions"));
    ASSERT_TRUE(window.click("Make 10 questions"));
    const auto& plan = window.page.view().plan;
    ASSERT_EQ(plan.rounds.size(), 1U);
    ASSERT_EQ(plan.questions.size(), 20U);
    std::vector<dc::s64> tracks;
    for (const auto& question : plan.questions) {
        tracks.push_back(question.clip.track);
    }
    std::ranges::sort(tracks);
    EXPECT_EQ(std::ranges::adjacent_find(tracks), tracks.end());
    EXPECT_EQ(window.page.notice_text(), "");
}

}  // namespace
