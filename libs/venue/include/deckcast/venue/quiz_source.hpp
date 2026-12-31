// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes the questions of a quiz from the songs of the venue: which song, which part of it, and the wrong answers.

#include <deckcast/base/types.hpp>
#include <deckcast/venue/quiz.hpp>
#include <deckcast/venue/song_pool.hpp>

#include <functional>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace dc::venue {

/// Two lines of the lyrics that follow each other. The guests complete the first one.
struct LyricPair {
    std::string line;  ///< The line that the guests see.
    std::string next;  ///< The line that is the answer.
    s64 from_ms{0};    ///< Where the part for the question starts.
    s64 to_ms{0};      ///< Where the answer starts. The sound must stop here.
};

/// A song with the values that a question needs. An empty value gives no question of that kind.
struct QuizSong : PoolSong {
    s64 year{0};        ///< The year, or 0 when it is not known.
    std::string genre;  ///< The style. The wrong answers come from the same style.
    std::string film;   ///< The film that used the song.
    LyricPair lyric;    ///< The lyrics for a question.
};

/// The songs of a quiz, which do not change. The order is the style and then the year, so that songs that are similar
/// are near each other.
class QuizSongs {
public:
    /// Makes the index. Songs with no track or no title are left out.
    explicit QuizSongs(std::vector<QuizSong> songs);

    /// Gives the songs in the order of the index.
    [[nodiscard]] const std::vector<QuizSong>& songs() const noexcept { return songs_; }

    /// Calls a function for the songs around a song, the most similar first, until it gives false. The song itself is
    /// left out.
    /// @param index  The place of the song in songs().
    void visit_similar(usize index, const std::function<bool(const QuizSong&)>& visit) const;

private:
    std::vector<QuizSong> songs_;
    std::vector<std::string> genres_;  ///< The style of each song in lower case.
};

/// Makes one kind of question. The base class selects the wrong answers and mixes them with the right one. A subclass
/// tells what the answer is.
class QuestionSource {
public:
    QuestionSource(const QuestionSource&) = delete;
    QuestionSource& operator=(const QuestionSource&) = delete;

    /// Destroys the object of the subclass.
    virtual ~QuestionSource() = default;

    /// Gives the source for a kind, or nullptr for QuizKind::written. The object always exists.
    [[nodiscard]] static const QuestionSource* of(QuizKind kind) noexcept;

    /// Gives the kind.
    [[nodiscard]] QuizKind kind() const noexcept { return kind_; }

    /// Makes a question about a song. Gives no value when the song does not have the data, or when there are not enough
    /// wrong answers.
    /// @param index      The place of the song in the songs.
    /// @param answer_ms  The time to answer.
    [[nodiscard]] std::optional<QuizQuestion> make(const QuizSongs& songs, usize index, s64 answer_ms,
                                                   std::mt19937& random) const;

protected:
    /// Takes the kind.
    explicit QuestionSource(QuizKind kind) noexcept : kind_(kind) {}

    /// Gives the question.
    [[nodiscard]] virtual std::string text(const QuizSong& song) const = 0;

    /// Gives the answer for a song, or an empty text when the song does not have the data.
    [[nodiscard]] virtual std::string answer(const QuizSong& song) const = 0;

    /// Gives all the answers, with the right one between them. The base class takes the answers of similar songs. An
    /// empty list tells that there are not enough.
    [[nodiscard]] virtual std::vector<std::string> choices(const QuizSongs& songs, usize index,
                                                           std::mt19937& random) const;

    /// Gives the part of the song. The base class starts at PoolSong::start_ms, or after a third of the song.
    [[nodiscard]] virtual QuizClip clip(const QuizSong& song, s64 answer_ms) const;

private:
    QuizKind kind_;
};

/// What a round needs.
struct RoundOptions {
    std::vector<QuizKind> kinds{QuizKind::title, QuizKind::artist, QuizKind::year};  ///< The kinds, in turn.
    usize questions{10};                                                             ///< The number of questions.
    s64 answer_ms{15'000};                                                           ///< The time to answer.
    std::function<bool(const QuizSong&)> permits;  ///< Refuses a song, for example one that played a short time ago.
                                                   ///< Empty permits all the songs.
};

/// Makes the questions of a round from songs at random. Each song has no more than one question. A small list of songs
/// can give fewer questions than the options ask for. The same seed gives the same questions on the same platform.
[[nodiscard]] std::vector<QuizQuestion> make_questions(const QuizSongs& songs, const RoundOptions& options, u32 seed);

}  // namespace dc::venue
