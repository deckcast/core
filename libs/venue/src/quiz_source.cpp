// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/quiz_source.hpp>

#include "checks.hpp"

#include <deckcast/base/text.hpp>

#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace dc::venue {

namespace {

/// The number of different wrong answers from which the source selects at random. More of them are less similar.
constexpr usize wrong_candidates = 12;

/// The most songs that the search for wrong answers reads, so that a library with one artist does not take long.
constexpr usize most_visited = 2000;

/// The distance of two songs of a different style, in years. It is more than each difference of two years.
constexpr s64 other_genre = 100'000;

/// The distance of a song with no year, in years.
constexpr s64 no_year = 50;

/// Gives a random number below a limit, which must be more than 0.
usize below(std::mt19937& random, usize limit) {
    return static_cast<usize>(random()) % limit;
}

/// Gives a text as the guests compare it: with no difference of case and no space at the ends.
std::string compared(std::string_view text) {
    return text::ascii_lower(text::trim(text));
}

/// Asks for the title.
class TitleQuestion final : public QuestionSource {
public:
    /// Names the kind.
    TitleQuestion() noexcept : QuestionSource(QuizKind::title) {}

private:
    /// The song plays, so the text is short.
    std::string text(const QuizSong& /*song*/) const override { return "Name this song"; }
    /// Gives the title.
    std::string answer(const QuizSong& song) const override { return song.title; }
};

/// Asks for the artist.
class ArtistQuestion final : public QuestionSource {
public:
    /// Names the kind.
    ArtistQuestion() noexcept : QuestionSource(QuizKind::artist) {}

private:
    /// The song plays, so the text is short.
    std::string text(const QuizSong& /*song*/) const override { return "Who sings this?"; }
    /// Gives the artist.
    std::string answer(const QuizSong& song) const override { return song.artist; }
};

/// Asks for the film.
class FilmQuestion final : public QuestionSource {
public:
    /// Names the kind.
    FilmQuestion() noexcept : QuestionSource(QuizKind::film) {}

private:
    /// The song plays, so the text is short.
    std::string text(const QuizSong& /*song*/) const override { return "Which film used this song?"; }
    /// Gives the film.
    std::string answer(const QuizSong& song) const override { return song.film; }
};

/// Asks for the next line of the lyrics.
class LyricQuestion final : public QuestionSource {
public:
    /// Names the kind.
    LyricQuestion() noexcept : QuestionSource(QuizKind::lyric) {}

private:
    /// Shows the line before the answer.
    std::string text(const QuizSong& song) const override { return "Finish the lyric: " + song.lyric.line; }
    /// Gives the next line, but only when there is a line before it.
    std::string answer(const QuizSong& song) const override {
        return song.lyric.line.empty() ? std::string() : song.lyric.next;
    }
    /// The part stops before the answer.
    QuizClip clip(const QuizSong& song, s64 /*answer_ms*/) const override {
        return {song.track, song.title, song.artist, song.lyric.from_ms, song.lyric.to_ms};
    }
};

/// Asks for the year.
class YearQuestion final : public QuestionSource {
public:
    /// Names the kind.
    YearQuestion() noexcept : QuestionSource(QuizKind::year) {}

private:
    /// The song plays, so the text is short.
    std::string text(const QuizSong& /*song*/) const override { return "What year is this from?"; }
    /// Gives the year.
    std::string answer(const QuizSong& song) const override {
        return song.year > 0 ? std::to_string(song.year) : std::string();
    }
    /// Gives four years with the same distance in rising order. No year is after the newest song of the list, because
    /// a guest knows that such a year is wrong.
    std::vector<std::string> choices(const QuizSongs& songs, usize index, std::mt19937& random) const override {
        const s64 year = songs.songs()[index].year;
        s64 newest = year;
        songs.visit_similar(index, [&, left = most_visited](const QuizSong& song) mutable {
            newest = std::max(newest, song.year);
            return --left > 0;
        });
        const s64 step = 2 + static_cast<s64>(below(random, 4));
        s64 later = static_cast<s64>(below(random, max_choices));
        later = std::min(later, (newest - year) / step);
        std::vector<std::string> years;
        for (s64 i = static_cast<s64>(max_choices) - 1; i >= 0; --i) {
            years.push_back(std::to_string(year + (later - i) * step));
        }
        return years;
    }
};

}  // namespace

/// Sorts pairs of the key and an index, so that the sort does not move the texts of the songs.
QuizSongs::QuizSongs(std::vector<QuizSong> songs) {
    std::erase_if(songs, [](const QuizSong& song) { return song.track == 0 || song.title.empty(); });
    std::vector<std::tuple<std::string, s64, usize>> order;
    order.reserve(songs.size());
    for (usize i = 0; i < songs.size(); ++i) {
        order.emplace_back(compared(songs[i].genre), songs[i].year, i);
    }
    std::ranges::sort(order);
    songs_.reserve(songs.size());
    genres_.reserve(songs.size());
    for (auto& [genre, year, index] : order) {
        genres_.push_back(std::move(genre));
        songs_.push_back(std::move(songs[index]));
    }
}

/// Goes up and down from the song at the same time, and takes the side that is nearer.
void QuizSongs::visit_similar(usize index, const std::function<bool(const QuizSong&)>& visit) const {
    const auto distance = [&](usize other) {
        const s64 a = songs_[index].year;
        const s64 b = songs_[other].year;
        return (genres_[index] == genres_[other] ? 0 : other_genre) + (a > 0 && b > 0 ? std::abs(a - b) : no_year);
    };
    usize down = index;  // The number of songs that are left below.
    usize up = index + 1;
    while (down > 0 || up < songs_.size()) {
        const bool take_up = up < songs_.size() && (down == 0 || distance(up) <= distance(down - 1));
        if (!visit(songs_[take_up ? up++ : --down])) {
            return;
        }
    }
}

/// The objects have no state, so one of each is sufficient.
const QuestionSource* QuestionSource::of(QuizKind kind) noexcept {
    static const TitleQuestion title;
    static const ArtistQuestion artist;
    static const YearQuestion year;
    static const LyricQuestion lyric;
    static const FilmQuestion film;
    switch (kind) {
        case QuizKind::title: return &title;
        case QuizKind::artist: return &artist;
        case QuizKind::year: return &year;
        case QuizKind::lyric: return &lyric;
        case QuizKind::film: return &film;
        case QuizKind::written: break;
    }
    return nullptr;
}

/// A text that is too long for the database gives no question.
std::optional<QuizQuestion> QuestionSource::make(const QuizSongs& songs, usize index, s64 answer_ms,
                                                 std::mt19937& random) const {
    const QuizSong& song = songs.songs()[index];
    const std::string right = answer(song);
    if (right.empty()) {
        return std::nullopt;
    }
    QuizQuestion question;
    question.kind = kind_;
    question.text = text(song);
    question.choices = choices(songs, index, random);
    question.clip = clip(song, answer_ms);
    question.answer_ms = answer_ms;
    const auto found = std::ranges::find(question.choices, right);
    if (found == question.choices.end() ||
        std::ranges::any_of(question.choices, [](const auto& c) { return !detail::check_text({c}).ok(); }) ||
        !detail::check_text({question.text, question.clip.title, question.clip.artist})) {
        return std::nullopt;
    }
    question.right = found - question.choices.begin();
    return question;
}

/// Two songs can have the same artist or the same title, so the search compares the texts.
std::vector<std::string> QuestionSource::choices(const QuizSongs& songs, usize index, std::mt19937& random) const {
    const std::string right = answer(songs.songs()[index]);
    std::unordered_set<std::string> seen{compared(right)};
    std::vector<std::string> wrong;
    songs.visit_similar(index, [&, left = most_visited](const QuizSong& song) mutable {
        std::string other = answer(song);
        if (!other.empty() && detail::check_text({other}).ok() && seen.insert(compared(other)).second) {
            wrong.push_back(std::move(other));
        }
        return --left > 0 && wrong.size() < wrong_candidates;
    });
    if (wrong.size() < max_choices - 1) {
        return {};
    }
    std::ranges::shuffle(wrong, random);
    wrong.resize(max_choices - 1);
    wrong.insert(wrong.begin() + static_cast<std::ptrdiff_t>(below(random, max_choices)), right);
    return wrong;
}

/// The part stays in a song with a known length.
QuizClip QuestionSource::clip(const QuizSong& song, s64 answer_ms) const {
    s64 from = song.start_ms > 0 ? song.start_ms : song.length_ms / 3;
    if (song.length_ms > 0) {
        from = std::clamp<s64>(song.length_ms - answer_ms, 0, from);
    }
    return {song.track, song.title, song.artist, from, from + answer_ms};
}

/// Takes the songs in a random order. When a song has no data for the kind whose turn it is, it gets the next kind.
std::vector<QuizQuestion> make_questions(const QuizSongs& songs, const RoundOptions& options, u32 seed) {
    std::mt19937 random(seed);
    std::vector<u32> order(songs.songs().size());
    std::iota(order.begin(), order.end(), 0U);
    std::vector<QuizQuestion> made;
    for (usize i = 0; i < order.size() && made.size() < options.questions; ++i) {
        // One step of a shuffle for each song, because a round needs few songs of a large list.
        std::swap(order[i], order[i + below(random, order.size() - i)]);
        if (options.permits && !options.permits(songs.songs()[order[i]])) {
            continue;
        }
        for (usize k = 0; k < options.kinds.size(); ++k) {
            const QuestionSource* source = QuestionSource::of(options.kinds[(made.size() + k) % options.kinds.size()]);
            auto question = source != nullptr ? source->make(songs, order[i], options.answer_ms, random) : std::nullopt;
            if (question) {
                made.push_back(*std::move(question));
                break;
            }
        }
    }
    return made;
}

}  // namespace dc::venue
