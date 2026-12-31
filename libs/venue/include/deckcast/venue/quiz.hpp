// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The quiz of a night: the rounds, the questions, the answers of the guests and the points. The types hold data only,
/// and the functions do not read a clock or a database. Thus the phones, the screens and the page of the host show the
/// same points.
///
/// All times are in milliseconds since 1970-01-01 00:00 UTC.

#include <deckcast/base/types.hpp>
#include <deckcast/venue/guest_store.hpp>
#include <deckcast/venue/night.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::venue {

using QuizRoundId = s64;     ///< The ID of a round.
using QuizQuestionId = s64;  ///< The ID of a question.

/// The most answers that a guest can select from.
inline constexpr usize max_choices = 4;

/// The points of a right answer. An answer at the end of the time gets half of them, when a round gives more points for
/// a fast answer.
inline constexpr s64 full_points = 1000;

/// What a question asks. The numbers are in the database: do not change them.
enum class QuizKind : u8 {
    written = 0,  ///< The host wrote the question. It can have no song.
    title = 1,    ///< The name of the song.
    artist = 2,   ///< The artist of the song.
    year = 3,     ///< The year of the song.
    lyric = 4,    ///< The next line of the lyrics.
    film = 5,     ///< The film that used the song.
};

/// The state of a question. The numbers are in the database: do not change them.
enum class QuizState : u8 {
    ready = 0,    ///< Nobody saw it.
    asked = 1,    ///< The guests see it, or see it soon. The right answer is a secret.
    shown = 2,    ///< The guests see the right answer. The points count.
    skipped = 3,  ///< The host left it out. It gives no points.
};

/// What a guest sees of a question at a time.
enum class QuizPhase : u8 {
    waiting,    ///< Nothing.
    get_ready,  ///< The question starts soon. The guest does not see it.
    open,       ///< The question and its answers. The guest can answer.
    time_up,    ///< The time is over, and the right answer is still a secret.
    shown,      ///< The right answer.
};

/// The part of a song that plays with a question.
struct QuizClip {
    s64 track{0};        ///< The track in the library, or 0 for a question with no song.
    std::string title;   ///< The title.
    std::string artist;  ///< The artist.
    s64 from_ms{0};      ///< Where the part starts in the song.
    s64 to_ms{0};        ///< Where the part ends in the song.
};

/// One question.
struct QuizQuestion {
    QuizQuestionId id{0};               ///< The ID.
    NightId night{0};                   ///< The night.
    QuizRoundId round{0};               ///< The round.
    s64 position{0};                    ///< The place in the round.
    QuizKind kind{QuizKind::written};   ///< What it asks.
    std::string text;                   ///< The question.
    std::vector<std::string> choices;   ///< Two to four answers, in the order of the screens.
    s64 right{0};                       ///< The index of the right answer.
    QuizClip clip;                      ///< The part of the song.
    s64 answer_ms{15'000};              ///< The time to answer.
    QuizState state{QuizState::ready};  ///< The state.
    s64 opens_ms{0};                    ///< When the guests see the question, or 0.
    s64 closes_ms{0};                   ///< When the time is over, or 0. The host can give more time.

    /// Gives what a guest sees.
    [[nodiscard]] QuizPhase phase(s64 now_ms) const noexcept;
};

/// A part of the quiz with some questions.
struct QuizRound {
    QuizRoundId id{0};       ///< The ID.
    NightId night{0};        ///< The night.
    s64 position{0};         ///< The place in the night.
    std::string title;       ///< The name, for example "Friday mix".
    bool faster_more{true};  ///< A faster answer gets more points.
    bool from_zero{false};   ///< All the players start at zero with this round.
};

/// The answer of a guest to a question.
struct QuizAnswer {
    QuizQuestionId question{0};  ///< The question.
    PhoneId phone{0};            ///< The phone.
    s64 choice{0};               ///< The index of the answer.
    s64 at_ms{0};                ///< When the server got it.
};

/// A phone that answered one time or more.
struct QuizPlayer {
    PhoneId phone{0};     ///< The phone.
    std::string name;     ///< The name of the guest, or empty.
    bool blocked{false};  ///< The staff blocked the phone. It is not in the table of the points.
};

/// All the rounds and questions of a night.
struct QuizPlan {
    std::vector<QuizRound> rounds;        ///< The rounds in their order.
    std::vector<QuizQuestion> questions;  ///< The questions in the order of the rounds and of their places.

    /// Finds a round, or gives nullptr.
    [[nodiscard]] const QuizRound* round(QuizRoundId id) const noexcept;

    /// Finds a question, or gives nullptr.
    [[nodiscard]] const QuizQuestion* question(QuizQuestionId id) const noexcept;

    /// Gives the questions of a round.
    [[nodiscard]] std::span<const QuizQuestion> questions_of(QuizRoundId round) const noexcept;

    /// Gives the question that waits for its answers, or nullptr. A night has no more than one.
    [[nodiscard]] const QuizQuestion* asked() const noexcept;

    /// Gives the question for the phones and the screens: the one that was asked last. A question whose answer shows
    /// goes away after quiz_stays_ms. Gives nullptr when there is no quiz now.
    [[nodiscard]] const QuizQuestion* on_screen(s64 now_ms) const noexcept;

    /// Gives the first question of a round that is ready, or nullptr at the end of the round.
    [[nodiscard]] const QuizQuestion* next_in(QuizRoundId round) const noexcept;
};

/// How long the last answer of a quiz stays on the phones and the screens.
inline constexpr s64 quiz_stays_ms = 600'000;

/// The place of a player.
struct QuizPlace {
    PhoneId phone{0};  ///< The phone.
    std::string name;  ///< The name of the guest.
    s64 place{0};      ///< The place, from 1. Players with the same points have the same place.
    s64 points{0};     ///< The points.
    s64 right{0};      ///< The number of right answers.
    s64 gained{0};     ///< The points of the last question.
    s64 moved{0};      ///< The places that the last question moved the player up, or a negative number for down.
};

/// The table of the points.
struct QuizTable {
    s64 questions{0};               ///< The number of questions that count.
    std::vector<QuizPlace> places;  ///< The players, the best one first.

    /// Finds a phone, or gives nullptr.
    [[nodiscard]] const QuizPlace* of(PhoneId phone) const noexcept;
};

/// Gives the points of an answer.
[[nodiscard]] s64 points_of(const QuizRound& round, const QuizQuestion& question, const QuizAnswer& answer) noexcept;

/// Calculates the table. Only questions whose right answer shows count, so that the table does not tell the right
/// answer too early. The players of a blocked phone are left out.
[[nodiscard]] QuizTable quiz_table(const QuizPlan& plan, std::span<const QuizAnswer> answers,
                                   std::span<const QuizPlayer> players);

/// Counts the answers of a question for each choice.
[[nodiscard]] std::vector<s64> count_choices(const QuizQuestion& question, std::span<const QuizAnswer> answers);

}  // namespace dc::venue
