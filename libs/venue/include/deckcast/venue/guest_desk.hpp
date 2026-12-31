// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rules of the guest page: what a guest can do on a phone, and when. The parts of the page are song requests with
/// votes, the sign-up of singers, messages to the screens, and the quiz. The web page and the staff page use the same
/// rules.
///
/// All times are in milliseconds since 1970-01-01 00:00 UTC. The rules do not read a clock.

#include <deckcast/base/result.hpp>
#include <deckcast/base/settings.hpp>
#include <deckcast/base/settings_map.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/base/word_filter.hpp>
#include <deckcast/library/song_requests.hpp>
#include <deckcast/venue/guest_store.hpp>
#include <deckcast/venue/quiz_store.hpp>
#include <deckcast/venue/singer_store.hpp>
#include <deckcast/venue/song_pool.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::venue {

/// The answer to a guest. The web page has one text for each.
enum class GuestAnswer : u8 {
    done,             ///< The request, the song, the vote or the message is in the list.
    voted,            ///< The song was in the list, and has the vote of the guest now.
    already,          ///< The guest has the song in the list, voted for it, or answered the question.
    closed,           ///< This part of the page is not open now.
    blocked,          ///< The staff blocked the phone.
    name_needed,      ///< The guest must give a name first.
    bad_name,         ///< The name is empty or too long, or has a blocked word or a link.
    bad_text,         ///< The message is empty or too long.
    not_in_list,      ///< The song is not in the songs for guests, or the request is not there now.
    too_many,         ///< The guest must wait.
    played_recently,  ///< The song played a short time ago.
    declined,         ///< The DJ declined the song a short time ago.
};

/// The answer to a guest, with its data.
struct GuestReply {
    GuestAnswer answer{GuestAnswer::done};  ///< The answer.
    s64 id{0};                              ///< The new row, or the request with the vote. Or 0.
    s64 wait_ms{0};                         ///< When the guest can try again, or 0 when the time is not known.
};

/// When a part of the page is open.
struct GuestHours {
    bool on{true};     ///< The switch of the staff.
    s64 opens_ms{0};   ///< The first time, or 0 for no limit. The program sets it from the plan of the night.
    s64 closes_ms{0};  ///< The end, or 0 for no limit.

    /// Tells if the part is open.
    [[nodiscard]] bool open_at(s64 now_ms) const noexcept {
        return on && now_ms >= opens_ms && (closes_ms == 0 || now_ms < closes_ms);
    }
};

/// The rules for all the parts.
struct GuestRules {
    bool ask_name{true};                     ///< A guest gives a name before the first request, song or message.
    bool filter_words{true};                 ///< Uses the word filter on names and messages.
    std::vector<std::string> blocked_words;  ///< The words of the filter. They are not in the settings map.

    /// Connects the switches to the settings of a program. The prefix is, for example, "guests".
    void bind(SettingsMap& map, std::string_view prefix);
};

/// One part of the guest page. The base class does the tests that are the same for each action of a guest: the hours,
/// the block and the name. A subclass gives its actions. A new part is a new subclass.
class GuestPart {
public:
    GuestPart(const GuestPart&) = delete;
    GuestPart& operator=(const GuestPart&) = delete;

    /// Destroys the object of the subclass.
    virtual ~GuestPart() = default;

    /// Gives the name of the part in the addresses and the settings, for example "songs".
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;

    /// Gives the hours. The program changes them when the staff uses the switch, or when the plan changes.
    [[nodiscard]] GuestHours& hours() noexcept { return hours_; }

    /// Tells if a guest can use the part now: done, closed, blocked or name_needed.
    [[nodiscard]] GuestAnswer admits(const GuestPhone& phone, s64 now_ms) const noexcept;

protected:
    /// Takes the rules of the page, which must live longer than the part.
    explicit GuestPart(const GuestRules& rules) noexcept : rules_(rules) {}

private:
    const GuestRules& rules_;
    GuestHours hours_;
};

/// The requests to the DJ, with votes.
class GuestSongs final : public GuestPart {
public:
    /// Takes the rules, the list of the requests and the songs for guests. All must live longer than the part.
    GuestSongs(const GuestRules& rules, library::RequestStore& requests, const SongPool& pool) noexcept
        : GuestPart(rules), requests_(requests), pool_(&pool) {}

    /// Gives "songs".
    [[nodiscard]] std::string_view name() const noexcept override { return "songs"; }

    /// Requests a song of the pool. A song that is in the list gets a vote.
    [[nodiscard]] Result<GuestReply> ask(const GuestPhone& phone, s64 track, s64 now_ms);

    /// Votes for a request. A vote needs no name.
    [[nodiscard]] Result<GuestReply> vote(const GuestPhone& phone, library::RequestId request, s64 now_ms);

    /// Changes the songs for guests.
    void set_pool(const SongPool& pool) noexcept { pool_ = &pool; }

    library::RequestLimits limits;  ///< The limits of each guest.

private:
    library::RequestStore& requests_;
    const SongPool* pool_;
};

/// Where a guest is in the list of the singers.
struct GuestTurn {
    SongId song{0};      ///< The ID of the song.
    s64 place{0};        ///< The place in the turns, from 1.
    s64 wait_ms{0};      ///< The time until the turn, approximately.
    std::string title;   ///< The song.
    bool in_time{true};  ///< False when the turn is after the last time for singers.
};

/// The sign-up of singers.
class GuestSinging final : public GuestPart {
public:
    /// Takes the rules, the stores and the songs that a guest can sing. All must live longer than the part.
    GuestSinging(const GuestRules& rules, GuestStore& guests, SingerStore& singers, const SongPool& pool) noexcept
        : GuestPart(rules), guests_(guests), singers_(singers), pool_(&pool) {}

    /// Gives "singing".
    [[nodiscard]] std::string_view name() const noexcept override { return "singing"; }

    /// Adds a song of the pool to the songs of the guest. The first song also adds the guest to the singers.
    [[nodiscard]] Result<GuestReply> sign_up(const GuestPhone& phone, s64 track, s64 now_ms);

    /// Removes a song of the guest that waits. A song of a different singer gives not_in_list.
    [[nodiscard]] Result<GuestReply> withdraw(const GuestPhone& phone, SongId song);

    /// Gives the turns of the guest in a list, the first one first.
    [[nodiscard]] static std::vector<GuestTurn> turns_of(const SingerList& list, SingerId singer, s64 now_ms);

    /// Changes the songs that a guest can sing.
    void set_pool(const SongPool& pool) noexcept { pool_ = &pool; }

    s64 most_waiting{2};  ///< The number of songs that one guest can have in the list at one time.

private:
    GuestStore& guests_;
    SingerStore& singers_;
    const SongPool* pool_;
};

/// The limits for the messages of one guest.
struct GuestMessageLimits {
    s64 messages{3};         ///< The number of messages in the time below. 0 for no limit.
    s64 window_ms{600'000};  ///< The time.
};

/// The messages to the screens. Each message waits for the staff.
class GuestMessages final : public GuestPart {
public:
    /// Takes the rules, the store and the filter. All must live longer than the part.
    GuestMessages(const GuestRules& rules, GuestStore& guests, const text::WordFilter& filter) noexcept
        : GuestPart(rules), guests_(guests), filter_(filter) {}

    /// Gives "messages".
    [[nodiscard]] std::string_view name() const noexcept override { return "messages"; }

    /// Sends a message. The answer is the same for a text with a blocked word, so that a guest does not try the words
    /// one after the other.
    [[nodiscard]] Result<GuestReply> send(const GuestPhone& phone, std::string_view text, s64 now_ms);

    GuestMessageLimits limits;  ///< The limits of each guest.

private:
    GuestStore& guests_;
    const text::WordFilter& filter_;
};

/// The answers to the questions of the quiz.
class GuestQuiz final : public GuestPart {
public:
    /// Takes the rules and the store. The two must live longer than the part.
    GuestQuiz(const GuestRules& rules, QuizStore& quiz) noexcept : GuestPart(rules), quiz_(quiz) {}

    /// Gives "quiz".
    [[nodiscard]] std::string_view name() const noexcept override { return "quiz"; }

    /// Answers a question. The first answer of a phone counts, and a second one gives GuestAnswer::already.
    [[nodiscard]] Result<GuestReply> answer(const GuestPhone& phone, QuizQuestionId question, s64 choice, s64 now_ms);

private:
    QuizStore& quiz_;
};

class GuestDesk;

/// All that the staff can change on the guest page. A program saves it, and applies it to the page.
struct GuestSettings {
    GuestRules rules;              ///< The rules for all the parts.
    bool songs_on{true};           ///< The switch of the song requests.
    bool singing_on{true};         ///< The switch of the sign-up of singers.
    bool messages_on{true};        ///< The switch of the messages.
    bool quiz_on{true};            ///< The switch of the quiz. The phones show it only while a quiz runs.
    library::RequestLimits songs;  ///< The limits of the song requests.
    s64 most_waiting{2};           ///< The number of songs that one guest can have in the list of singers.
    GuestMessageLimits messages;   ///< The limits of the messages.

    /// Connects the settings to the settings of a program. The blocked words are a list, so they are not in the map.
    void bind(SettingsMap& map, std::string_view prefix);

    /// Reads all the settings, with the blocked words. A missing or a wrong value gives the default.
    [[nodiscard]] static GuestSettings read(const Settings& from, std::string_view prefix);

    /// Writes all the settings, with the blocked words as one text with one word on each line.
    void write(Settings& to, std::string_view prefix) const;

    /// Uses the settings for a page. The opening hours from the plan of the night do not change.
    void apply(GuestDesk& desk) const;
};

/// Gives the words as a text with one word on each line.
[[nodiscard]] std::string lines_of(const std::vector<std::string>& words);

/// Reads the lines of a text, without the empty ones and without the space around a word.
[[nodiscard]] std::vector<std::string> words_of(std::string_view text);

/// Blocks a phone. Its messages go away from the screens, and its requests go away from the list. Its singer stays,
/// because the host decides about the singers.
[[nodiscard]] Result<void> block_phone(GuestStore& guests, library::RequestStore& requests, NightId night,
                                       PhoneId phone, s64 now_ms);

/// The guest page of one night: the phones, and all the parts with the same rules. The stores and the pools must live
/// longer than this object. For one thread at a time, as the stores are.
class GuestDesk {
public:
    /// What the page uses.
    struct Sources {
        GuestStore& guests;               ///< The phones and the messages.
        library::RequestStore& requests;  ///< The requests to the DJ.
        SingerStore& singers;             ///< The singers.
        QuizStore& quiz;                  ///< The quiz.
        const SongPool& songs;            ///< The songs that a guest can request.
        const SongPool& songs_to_sing;    ///< The songs that a guest can sing.
    };

    /// Makes the page of a night.
    GuestDesk(NightId night, const Sources& sources, GuestRules rules = {});

    GuestDesk(const GuestDesk&) = delete;
    GuestDesk& operator=(const GuestDesk&) = delete;

    /// Finds the phone with a key. Gives no value for a phone that did nothing yet.
    [[nodiscard]] Result<std::optional<GuestPhone>> find(std::string_view key) { return guests_.find(night_, key); }

    /// Gives the phone with a key, and adds it at its first visit.
    [[nodiscard]] Result<GuestPhone> visit(std::string_view key) { return guests_.visit(night_, key); }

    /// Changes the name of a phone.
    [[nodiscard]] Result<GuestReply> set_name(const GuestPhone& phone, std::string_view name);

    /// Blocks a phone, as block_phone() does.
    [[nodiscard]] Result<void> block(PhoneId phone, s64 now_ms) {
        return block_phone(guests_, requests_, night_, phone, now_ms);
    }

    /// Changes the rules.
    void set_rules(GuestRules rules);

    /// Gives the night, or 0 for no night.
    [[nodiscard]] NightId night() const noexcept { return night_; }

    /// Changes the night. A phone is then new, because the names and the blocks are for one night. With the night 0,
    /// all the parts are closed.
    void set_night(NightId night) noexcept { night_ = night; }

    /// Gives the rules.
    [[nodiscard]] const GuestRules& rules() const noexcept { return rules_; }

    /// Gives all the parts, in the order of the page.
    [[nodiscard]] std::vector<GuestPart*> parts() noexcept { return {&songs, &singing, &messages, &quiz}; }

private:
    NightId night_;
    GuestStore& guests_;
    library::RequestStore& requests_;
    GuestRules rules_;
    text::WordFilter filter_;

public:
    GuestSongs songs;        ///< The requests and the votes.
    GuestSinging singing;    ///< The sign-up of singers.
    GuestMessages messages;  ///< The messages to the screens.
    GuestQuiz quiz;          ///< The answers of the quiz.
};

}  // namespace dc::venue
