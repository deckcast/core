// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/quiz_store.hpp>

#include "quiz_test_util.hpp"
#include "venue_db_test.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace {

using namespace dc::venue;
using dc::ErrorCode;
using dc::s64;
using dc::venue::test::at;
using dc::venue::test::open_store;
using dc::venue::test::quiz_question;

/// Runs a test on one back end with a round of three questions and two phones. Vox has the host, and Floor has the
/// guest page.
class QuizDb : public dc::venue::test::VenueTest {
protected:
    /// Opens the stores and adds the round.
    void SetUp() override {
        VenueTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        nights_ = open_store<NightStore>(config_, "vox");
        guests_ = open_store<GuestStore>(config_, "floor");
        host_ = open_store<QuizStore>(config_, "vox");
        phones_ = open_store<QuizStore>(config_, "floor");
        ASSERT_TRUE(nights_ && guests_ && host_ && phones_);
        night_ = nights_->add_night(dc::venue::test::sample_night()).value_or(0);
        const std::vector<QuizQuestion> questions{quiz_question("A"), quiz_question("B"), quiz_question("C")};
        auto round = host_->add_round({0, night_, 0, "Friday mix"}, questions);
        ASSERT_TRUE(round.ok()) << round.error().message;
        round_ = round.value();
        maya_ = guests_->visit(night_, "maya").value().id;
        jon_ = guests_->visit(night_, "jon").value().id;
        ASSERT_TRUE(guests_->set_name(night_, maya_, "Maya").ok());
    }

    /// Reads the plan.
    QuizPlan plan() {
        auto found = phones_->plan(night_);
        EXPECT_TRUE(found.ok()) << (found.ok() ? "" : found.error().message);
        return found.ok() ? found.value() : QuizPlan{};
    }

    /// Gives the ID of a question of the round.
    QuizQuestionId id(dc::usize index) { return plan().questions.at(index).id; }

    /// Gives the texts of the questions in their order.
    std::string texts() {
        std::string all;
        for (const QuizQuestion& q : plan().questions) {
            all += q.text;
        }
        return all;
    }

    std::unique_ptr<NightStore> nights_;
    std::unique_ptr<GuestStore> guests_;
    std::unique_ptr<QuizStore> host_;
    std::unique_ptr<QuizStore> phones_;
    NightId night_{0};
    QuizRoundId round_{0};
    PhoneId maya_{0};
    PhoneId jon_{0};
};

/// Checks that all the values of a round and of a question come back.
TEST_P(QuizDb, KeepsTheQuestions) {
    QuizQuestion q = quiz_question("Größe? 🎤");
    q.kind = QuizKind::written;
    q.choices = {"Yes", "No"};
    q.right = 0;
    q.clip = {};
    q.night = night_;
    q.round = round_;
    q.state = QuizState::shown;  // The store must not use it.
    ASSERT_TRUE(host_->add_question(q).ok());
    const QuizPlan found = plan();
    ASSERT_EQ(found.rounds.size(), 1U);
    EXPECT_EQ(found.rounds[0].title, "Friday mix");
    EXPECT_TRUE(found.rounds[0].faster_more);
    ASSERT_EQ(found.questions.size(), 4U);
    EXPECT_EQ(found.questions[3].text, q.text);
    EXPECT_EQ(found.questions[3].choices, q.choices);
    EXPECT_EQ(found.questions[3].right, 0);
    EXPECT_EQ(found.questions[3].state, QuizState::ready);
    EXPECT_EQ(found.questions[0].clip.from_ms, 1000);
    EXPECT_EQ(found.questions[0].clip.artist, "Artist");
    EXPECT_EQ(found.questions[0].answer_ms, 10'000);
    EXPECT_TRUE(host_->plan(night_ + 100).value().rounds.empty());
}

/// Checks that a wrong question is refused, also in a new round, which then does not exist.
TEST_P(QuizDb, RefusesAWrongQuestion) {
    std::vector<QuizQuestion> wrong(5, quiz_question("Q"));
    wrong[0].text.clear();
    wrong[1].choices = {"One"};
    wrong[2].choices = {"1", "2", "3", "4", "5"};
    wrong[3].right = 4;
    wrong[4].choices[2].assign(201, 'x');
    for (QuizQuestion& q : wrong) {
        q.night = night_;
        q.round = round_;
        EXPECT_EQ(host_->add_question(q).error().code, ErrorCode::invalid_argument);
        EXPECT_FALSE(host_->add_round({0, night_, 0, "Bad"}, std::vector{quiz_question("ok"), q}).ok());
    }
    EXPECT_EQ(plan().rounds.size(), 1U);
    EXPECT_EQ(texts(), "ABC");
    QuizQuestion lost = quiz_question("Q");
    lost.night = night_;
    lost.round = round_ + 100;
    EXPECT_EQ(host_->add_question(lost).error().code, ErrorCode::not_found);
    EXPECT_EQ(host_->add_round({0, night_ + 100, 0, "x"}, {}).error().code, ErrorCode::not_found);
}

/// Checks that a question changes only while nobody saw it.
TEST_P(QuizDb, ChangesAQuestion) {
    QuizQuestion question = plan().questions.at(1);
    question.text = "New";
    question.choices = {"X", "Y"};
    question.right = 0;
    question.answer_ms = 20'000;
    ASSERT_TRUE(host_->set_question(question).ok());
    const QuizQuestion stored = plan().questions.at(1);
    EXPECT_EQ(texts(), "ANewC");
    EXPECT_EQ(stored.choices, question.choices);
    EXPECT_EQ(stored.right, 0);
    EXPECT_EQ(stored.answer_ms, 20'000);
    question.right = 2;
    EXPECT_EQ(host_->set_question(question).error().code, ErrorCode::invalid_argument);
    question.right = 1;
    ASSERT_TRUE(host_->ask(night_, question.id, at(1)).ok());
    EXPECT_EQ(host_->set_question(question).error().code, ErrorCode::conflict);
    question.id = 999;
    EXPECT_EQ(host_->set_question(question).error().code, ErrorCode::not_found);
}

/// Checks the way of a question, with one question at a time.
TEST_P(QuizDb, AsksOneQuestionAtATime) {
    const QuizQuestionId a = id(0);
    const QuizQuestionId b = id(1);
    ASSERT_TRUE(host_->ask(night_, a, at(1)).ok());
    EXPECT_EQ(phones_->ask(night_, b, at(1)).error().code, ErrorCode::conflict);
    EXPECT_EQ(plan().asked()->closes_ms, at(1) + 10'000);
    ASSERT_TRUE(host_->add_time(night_, a, 5000, at(1)).ok());
    EXPECT_EQ(plan().asked()->closes_ms, at(1) + 15'000);
    EXPECT_EQ(host_->add_time(night_, a, 5000, at(1) + 15'000).error().code, ErrorCode::conflict);
    EXPECT_EQ(host_->add_time(night_, a, 0, at(1)).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(host_->remove_question(night_, a).error().code, ErrorCode::conflict);
    EXPECT_EQ(host_->ask_again(night_, a).error().code, ErrorCode::conflict);
    ASSERT_TRUE(host_->show_answer(night_, a, at(1) + 4000).ok());
    EXPECT_EQ(plan().question(a)->closes_ms, at(1) + 4000);
    EXPECT_EQ(host_->show_answer(night_, a, at(2)).error().code, ErrorCode::conflict);
    EXPECT_EQ(host_->ask(night_, a, at(2)).error().code, ErrorCode::conflict);
    EXPECT_EQ(host_->skip(night_, a).error().code, ErrorCode::conflict);
    ASSERT_TRUE(host_->ask(night_, b, at(2)).ok());
    ASSERT_TRUE(host_->skip(night_, b).ok());
    EXPECT_EQ(plan().next_in(round_)->text, "C");
    EXPECT_EQ(host_->ask(night_, b + 100, at(3)).error().code, ErrorCode::not_found);
    // Each thread uses only its own store, so the ID is read before.
    const QuizQuestionId c = id(2);
    for (int turn = 0; turn < 5; ++turn) {
        EXPECT_EQ(
            dc::db::test::count_winners(*host_, *phones_, [&](QuizStore& s) { return s.ask(night_, c, at(4)).ok(); }),
            1);
        ASSERT_TRUE(host_->skip(night_, c).ok());
        ASSERT_TRUE(host_->ask_again(night_, c).ok());
    }
}

/// Checks that only the first answer in the time counts.
TEST_P(QuizDb, TheFirstAnswerCounts) {
    const QuizQuestionId a = id(0);
    const auto answer = [&](PhoneId phone, s64 choice, s64 at_ms) {
        return phones_->answer(night_, {a, phone, choice, at_ms}).value();
    };
    EXPECT_EQ(answer(maya_, 1, at(1)), QuizAnswered::closed);
    ASSERT_TRUE(host_->ask(night_, a, at(1)).ok());
    EXPECT_EQ(answer(maya_, 1, at(1) - 1), QuizAnswered::closed);
    EXPECT_EQ(answer(maya_, 1, at(1) + 5000), QuizAnswered::counted);
    EXPECT_EQ(answer(maya_, 0, at(1) + 6000), QuizAnswered::already);
    EXPECT_EQ(answer(jon_, 0, at(1) + 10'000), QuizAnswered::closed);
    EXPECT_EQ(answer(jon_, 0, at(1) + 9999), QuizAnswered::counted);
    EXPECT_EQ(phones_->answer(night_, {a, jon_, 4, at(1)}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(phones_->answer(night_ + 1, {a, jon_, 1, at(1)}).error().code, ErrorCode::not_found);
    EXPECT_EQ(host_->answer_of(a, maya_).value()->choice, 1);
    EXPECT_FALSE(host_->answer_of(id(1), maya_).value().has_value());
    EXPECT_EQ(host_->answers(night_).value().size(), 2U);

    EXPECT_TRUE(host_->table(night_, plan()).value().places.empty());
    ASSERT_TRUE(host_->show_answer(night_, a, at(2)).ok());
    EXPECT_EQ(answer(jon_, 1, at(1) + 100), QuizAnswered::closed) << "The guest can see the right answer.";
    const QuizTable table = host_->table(night_, plan()).value();
    ASSERT_EQ(table.places.size(), 2U);
    EXPECT_EQ(table.places[0].name, "Maya");
    EXPECT_EQ(table.places[0].points, 750);
    ASSERT_TRUE(guests_->set_blocked(night_, maya_, true, at(3)).ok());
    EXPECT_EQ(host_->table(night_, plan()).value().places.size(), 1U);
}

/// Checks that two answers of a phone at the same time give one row.
TEST_P(QuizDb, TwoAnswersAtTheSameTime) {
    for (dc::usize i = 0; i < 3; ++i) {
        ASSERT_TRUE(host_->ask(night_, id(i), at(1)).ok());
        const QuizQuestionId question = id(i);
        EXPECT_EQ(dc::db::test::count_winners(*host_, *phones_,
                                              [&](QuizStore& s) {
                                                  const auto done = s.answer(night_, {question, maya_, 1, at(1)});
                                                  return done.ok() && done.value() == QuizAnswered::counted;
                                              }),
                  1);
        ASSERT_TRUE(host_->show_answer(night_, question, at(2)).ok());
    }
    EXPECT_EQ(host_->answers(night_).value().size(), 3U);
}

/// Checks the changes of the rounds, and that the answers go away with their question.
TEST_P(QuizDb, RemovesTheAnswersToo) {
    const auto second = host_->add_round({0, night_, 0, "Second"}, std::vector{quiz_question("D")});
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(texts(), "ABCD");
    ASSERT_TRUE(host_->set_round({second.value(), night_, 0, "Final", false, true}).ok());
    EXPECT_EQ(plan().rounds[1].title, "Final");
    EXPECT_FALSE(plan().rounds[1].faster_more);
    EXPECT_TRUE(plan().rounds[1].from_zero);
    EXPECT_EQ(host_->set_round({second.value() + 100, night_, 0, "x"}).error().code, ErrorCode::not_found);

    const auto play = [&](dc::usize index) {
        const QuizQuestionId question = id(index);
        EXPECT_TRUE(host_->ask(night_, question, at(1)).ok());
        EXPECT_EQ(phones_->answer(night_, {question, maya_, 1, at(1)}).value(), QuizAnswered::counted);
        EXPECT_TRUE(host_->show_answer(night_, question, at(2)).ok());
    };
    play(0);
    ASSERT_TRUE(host_->ask_again(night_, id(0)).ok());
    EXPECT_TRUE(host_->answers(night_).value().empty());
    EXPECT_EQ(plan().questions[0].state, QuizState::ready);
    play(0);
    play(1);
    play(3);
    ASSERT_TRUE(host_->remove_question(night_, id(0)).ok());
    EXPECT_EQ(host_->answers(night_).value().size(), 2U);
    ASSERT_TRUE(host_->remove_round(night_, round_).ok());
    EXPECT_EQ(host_->remove_round(night_, round_).error().code, ErrorCode::not_found);
    EXPECT_EQ(texts(), "D");
    EXPECT_EQ(host_->answers(night_).value().size(), 1U);
    ASSERT_TRUE(guests_->forget(night_).ok());
    EXPECT_TRUE(host_->answers(night_).value().empty());
    ASSERT_TRUE(nights_->remove_night(night_).ok());
    EXPECT_EQ(texts(), "");
}

INSTANTIATE_TEST_SUITE_P(AllBackends, QuizDb, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
