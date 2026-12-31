// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/quiz_host.hpp>

#include "fake_player.hpp"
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
using dc::venue::test::FakePlayer;
using dc::venue::test::open_store;
using dc::venue::test::quiz_question;

/// Runs a round of three questions in a SQLite file, with a clock that the test controls.
class QuizHostTest : public ::testing::Test {
protected:
    /// Adds the round.
    void SetUp() override {
        ASSERT_TRUE(store_);
        night_ = open_store<NightStore>(file_.config(), "vox")->add_night(dc::venue::test::sample_night()).value();
        const std::vector<QuizQuestion> questions{quiz_question("A"), quiz_question("B"), quiz_question("C")};
        round_ = store_->add_round({0, night_, 0, "Round"}, questions).value();
    }

    /// Moves the clock on in steps of 100 ms, and gives a letter for each step of the host that is not "none".
    std::string run(s64 ms) {
        std::string steps;
        for (const s64 end = now_ + ms; now_ < end;) {
            now_ += 100;
            player_.run(100);
            const auto step = host_.update(now_);
            EXPECT_TRUE(step.ok()) << (step.ok() ? "" : step.error().message);
            constexpr const char* letters = "-osaf";
            if (step.ok() && step.value() != QuizStep::none) {
                steps += letters[static_cast<int>(step.value())];
            }
        }
        return steps;
    }

    /// Gives the state of a question.
    QuizState state(dc::usize index) { return store_->plan(night_).value().questions.at(index).state; }

    dc::db::test::TempDatabase file_{"venue_quiz_host"};
    std::unique_ptr<QuizStore> store_ = open_store<QuizStore>(file_.config(), "vox");
    FakePlayer player_{"vox"};
    QuizHost host_{*store_, &player_};
    NightId night_{0};
    QuizRoundId round_{0};
    s64 now_{at(1)};
};

/// Checks a complete round with no action of the host after the start.
TEST_F(QuizHostTest, RunsARound) {
    EXPECT_EQ(run(1000), "");
    ASSERT_TRUE(host_.ask_next(night_, round_, now_).ok());
    EXPECT_EQ(player_.position().state, PlayerState::ready);
    EXPECT_EQ(run(7900), "") << "The phones need time to find the quiz.";
    EXPECT_EQ(run(100), "o");
    EXPECT_EQ(player_.position().state, PlayerState::playing);
    EXPECT_EQ(run(10'000), "s");
    EXPECT_EQ(state(0), QuizState::shown);
    EXPECT_EQ(run(8000), "a");
    EXPECT_EQ(run(3000), "o") << "The phones know the quiz now.";
    EXPECT_EQ(run(10'000 + 8000 + 3000 + 10'000 + 8000), "saosf");
    EXPECT_FALSE(host_.question().has_value());
    EXPECT_EQ(player_.position().state, PlayerState::empty);
    EXPECT_EQ(run(5000), "");
    EXPECT_EQ(host_.ask_next(night_, round_, now_).error().code, ErrorCode::not_found);
}

/// Checks that a program that calls update() only at due_ms() does the same steps. The clock of the player stands still
/// in the round, so that each fade is late.
TEST_F(QuizHostTest, TellsTheNextStep) {
    EXPECT_FALSE(host_.due_ms().has_value());
    ASSERT_TRUE(host_.ask_next(night_, round_, now_).ok());
    const s64 start = now_;
    std::vector<s64> times;
    std::string steps;
    while (const auto due = host_.due_ms()) {
        ASSERT_GE(*due, now_);
        now_ = *due;
        times.push_back(now_ - start);
        steps += "-osaf"[static_cast<int>(host_.update(now_).value())];
        ASSERT_LT(times.size(), 20U);
    }
    // The dash is the end of the song.
    EXPECT_EQ(steps, "os-aos-aos-f");
    times.resize(5);
    EXPECT_EQ(times, (std::vector<s64>{8000, 18'000, 24'500, 26'000, 29'000}));
    player_.run(2000);
    ASSERT_TRUE(store_->ask_again(night_, store_->plan(night_).value().questions[0].id).ok());
    ASSERT_TRUE(host_.ask_next(night_, round_, now_).ok());
    ASSERT_TRUE(host_.show_answer(now_).ok());
    host_.set_paused(true);
    EXPECT_FALSE(host_.due_ms().has_value());
}

/// Checks the buttons of the host.
TEST_F(QuizHostTest, TheButtons) {
    EXPECT_EQ(host_.show_answer(now_).error().code, ErrorCode::conflict);
    EXPECT_EQ(host_.add_time(5000, now_).error().code, ErrorCode::conflict);
    EXPECT_EQ(host_.skip(now_).error().code, ErrorCode::conflict);
    ASSERT_TRUE(host_.ask_next(night_, round_, now_).ok());
    EXPECT_EQ(host_.ask_next(night_, round_, now_).error().code, ErrorCode::conflict);
    EXPECT_EQ(run(9000), "o");
    ASSERT_TRUE(host_.add_time(5000, now_).ok());
    EXPECT_EQ(run(13'900), "");
    EXPECT_EQ(run(100), "s");

    host_.set_paused(true);
    EXPECT_TRUE(host_.paused());
    EXPECT_EQ(run(60'000), "");
    host_.set_paused(false);
    EXPECT_EQ(run(2000), "a");
    ASSERT_TRUE(host_.skip(now_).ok());
    EXPECT_EQ(state(1), QuizState::skipped);
    EXPECT_EQ(run(100), "a");
    EXPECT_EQ(run(3000), "o");
    ASSERT_TRUE(host_.show_answer(now_).ok());
    EXPECT_EQ(state(2), QuizState::shown);
    EXPECT_EQ(run(8000), "f");
}

/// Checks that a file that does not open leaves the question, and that a player that does not start skips it.
TEST_F(QuizHostTest, AFaultOfTheSound) {
    std::vector<QuizQuestion> bad{quiz_question("broken"), quiz_question("stuck")};
    bad[0].clip.title = "broken";
    bad[1].clip.title = "stuck";
    ASSERT_TRUE(store_->add_round({0, night_, 0, "Bad"}, bad).ok());
    const QuizPlan plan = store_->plan(night_).value();
    EXPECT_EQ(host_.ask(night_, plan.questions[3].id, now_).error().code, ErrorCode::io);
    EXPECT_EQ(state(3), QuizState::ready);
    EXPECT_FALSE(host_.question().has_value());
    ASSERT_TRUE(host_.ask(night_, plan.questions[4].id, now_).ok());
    now_ += 8000;
    EXPECT_EQ(host_.update(now_).error().code, ErrorCode::io);
    EXPECT_EQ(state(4), QuizState::skipped);
    EXPECT_EQ(host_.ask(night_, 999, now_).error().code, ErrorCode::not_found);
}

/// Checks that the quiz does not stop the song of a singer.
TEST_F(QuizHostTest, ASongOfASingerStays) {
    ASSERT_TRUE(player_.load({}).ok());
    ASSERT_TRUE(player_.play().ok());
    EXPECT_EQ(host_.ask_next(night_, round_, now_).error().code, ErrorCode::conflict);
    EXPECT_EQ(state(0), QuizState::ready);
    ASSERT_TRUE(host_.stop().ok());
    EXPECT_EQ(player_.position().state, PlayerState::playing);
}

/// Checks a quiz with no sound, the end by the host, and a different program that ends the question.
TEST_F(QuizHostTest, WithNoPlayer) {
    QuizHost quiet(*store_, nullptr);
    ASSERT_TRUE(quiet.ask_next(night_, round_, now_).ok());
    EXPECT_EQ(quiet.update(now_ + 8000).value(), QuizStep::opened);
    ASSERT_TRUE(quiet.stop().ok());
    EXPECT_EQ(state(0), QuizState::skipped);

    ASSERT_TRUE(quiet.ask_next(night_, round_, now_).ok());
    ASSERT_TRUE(store_->skip(night_, quiet.question()->id).ok());
    EXPECT_EQ(quiet.show_answer(now_).error().code, ErrorCode::conflict);
    EXPECT_EQ(quiet.update(now_ + 8000).value(), QuizStep::asked);
}

}  // namespace
