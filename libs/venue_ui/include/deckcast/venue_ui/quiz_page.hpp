// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page of the host of a quiz: the rounds and their questions, the question on the screens now, and the players.
/// Floor and Vox show the same page.

#include <deckcast/app/page.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/venue/quiz_source.hpp>
#include <deckcast/venue_ui/quiz_link.hpp>
#include <deckcast/venue_ui/quiz_picture.hpp>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace dc::venue_ui {

namespace detail {
class IdTable;
}  // namespace detail

/// Gives the state of a question in one or two words, for example "On the screens".
[[nodiscard]] const char* quiz_state_text(const venue::QuizQuestion& question, s64 now_ms) noexcept;

/// The page of the host.
///
/// The program calls tick() often, for example 10 times in a second, because the page also runs the steps of the quiz.
/// It calls tick() also when a different page shows, and show_night() when the night changes.
class QuizPage final : public app::Page {
public:
    /// What the program gives to the page. A function that is empty hides its part of the page.
    struct Options {
        std::function<s64()> now;                                   ///< Gives the time in ms since 1970, on any thread.
        venue::VenuePlayer* player{nullptr};                        ///< Plays the songs of the questions, or nullptr.
        venue::QuizTimes times{};                                   ///< The times between the questions.
        std::function<bool()> phones_on;                            ///< Tells if the phones can play the quiz.
        std::function<void(venue::NightId, venue::PhoneId)> block;  ///< Blocks the phone of a player.
        /// Gives the songs for the questions. The songs do not change after this call.
        std::function<std::shared_ptr<const venue::QuizSongs>()> songs;
    };

    /// Builds the page in a column. No other part of the program can use the store.
    QuizPage(ui::Root& root, ui::Stack& column, app::Post post, std::unique_ptr<venue::QuizStore> store,
             Options options);

    /// Does the next step of the quiz, and moves the count-down.
    void tick();
    /// Shows the quiz of a night. 0 is for no night.
    void show_night(venue::NightId night) { link_.show(night); }

    /// Gives the last view.
    [[nodiscard]] const QuizView& view() const noexcept { return view_; }
    /// Gives the picture for the screens of the room, or no value when they show their usual pictures.
    [[nodiscard]] const std::optional<QuizPicture>& picture() const noexcept { return picture_; }
    /// Gives the link, for the tests.
    [[nodiscard]] QuizLink& link() noexcept { return link_; }

private:
    /// Builds the panel with the questions of a round.
    void build_round(ui::Stack& column);
    /// Builds the panel that makes questions from songs.
    void build_music(ui::Stack& column);
    /// Builds the panel with the question on the screens and the buttons of the host.
    void build_now(ui::Stack& column);
    /// Builds the panel with the points.
    void build_players(ui::Stack& column);

    /// Uses a new view, and keeps the selections.
    void show_view(const QuizView& view);
    /// Shows the rounds in the list, and selects a different one when the present one is gone.
    void show_rounds();
    /// Shows the questions of the selected round.
    void show_questions();
    /// Shows the players.
    void show_players();
    /// Shows the question on the screens, the answers and the state of the buttons.
    void show_now();
    /// Turns the buttons for the selected question on or off.
    void question_selected();

    /// Starts the round, shows the answer, or asks the next question.
    void main_action();
    /// Opens the dialog of a round. A round with no ID is a new one.
    void edit_round(venue::QuizRound round);
    /// Opens the dialog of a question. A question with no ID is a new one.
    void edit_question(venue::QuizQuestion question);
    /// Asks before a question goes away, because the points of its answers go away too.
    void ask_remove_question();
    /// Adds questions from songs to the round.
    void add_from_music();
    /// Asks before a block, because the player cannot come back.
    void ask_block();

    /// Gives the selected round, or nullptr.
    [[nodiscard]] const venue::QuizRound* round() const noexcept { return view_.plan.round(round_); }
    /// Gives the selected question, or nullptr.
    [[nodiscard]] const venue::QuizQuestion* selected() const;

    Options options_;
    QuizView view_;
    std::optional<QuizPicture> picture_;
    venue::QuizRoundId round_{0};         ///< The selected round.
    std::optional<usize> rounds_before_;  ///< The number of rounds before the host added one, until it shows.
    std::vector<std::string> titles_;     ///< The texts in the list of the rounds.
    std::string shown_state_;             ///< The states of the questions on the page.
    std::mt19937 random_{std::random_device{}()};

    std::array<bool, 5> kinds_{true, true, true, false, false};  ///< The kinds from songs, after QuizKind::written.
    s64 music_answer_ms_{15'000};                                ///< The time to answer a question from a song.

    ui::Dropdown* rounds_{nullptr};
    ui::Button* change_round_{nullptr};
    detail::IdTable* questions_{nullptr};
    ui::Label* length_{nullptr};
    ui::Button* add_{nullptr};
    ui::Button* new_round_{nullptr};
    ui::Button* change_{nullptr};
    ui::Button* remove_{nullptr};
    ui::Button* ask_{nullptr};
    ui::Button* music_{nullptr};

    ui::QuestionView* screen_{nullptr};
    ui::Label* answered_{nullptr};
    detail::IdTable* answers_{nullptr};
    ui::Button* main_{nullptr};
    ui::Button* more_time_{nullptr};
    ui::Button* skip_{nullptr};
    ui::Button* pause_{nullptr};
    ui::Button* end_{nullptr};
    ui::Label* phones_{nullptr};

    detail::IdTable* players_{nullptr};
    ui::Button* block_{nullptr};

    QuizLink link_;  ///< The last member, so that it stops first.
};

}  // namespace dc::venue_ui
